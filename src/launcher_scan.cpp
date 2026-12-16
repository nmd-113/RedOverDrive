#include "launcher_scan.h"

#include <windows.h>
#include <roapi.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

#include <array>
#include <fstream>

namespace at {
namespace {

using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValueType;

constexpr std::size_t maxScanEntries = 4096;
constexpr std::size_t maxManifestBytes = 512 * 1024;
constexpr std::size_t maxGames = 1000;

bool safeText(std::wstring_view value) {
    return std::ranges::none_of(value, [](wchar_t ch) { return ch < L' ' || ch == 0x7f; });
}

bool sameText(std::wstring_view first, std::wstring_view second) {
    if (first.empty() || second.empty()) return first.empty() && second.empty();
    return CompareStringOrdinal(first.data(), static_cast<int>(first.size()), second.data(), static_cast<int>(second.size()),
                                TRUE) == CSTR_EQUAL;
}

bool isLocalDrivePath(const fs::path& path) {
    const auto root = path.root_name().native();
    return path.is_absolute() && root.size() == 2 && root[1] == L':' &&
        ((root[0] >= L'a' && root[0] <= L'z') || (root[0] >= L'A' && root[0] <= L'Z'));
}

bool safeComponents(const fs::path& path) {
    return std::ranges::all_of(path.relative_path(), [](const fs::path& part) {
        const auto& text = part.native();
        return !text.empty() && text.back() != L' ' && text.back() != L'.' && safeText(text) &&
            text.find_first_of(L":\"<>|*?") == std::wstring::npos;
    });
}

std::optional<fs::path> installedExecutable(const fs::path& folder, const fs::path& exe) {
    if (!isLocalDrivePath(folder) || exe.empty() ||
        (!isLocalDrivePath(exe) && exe.has_root_path()) || !safeComponents(exe) ||
        !sameText(exe.extension().native(), L".exe")) return {};
    const auto installRoot = folder.has_relative_path() && !folder.has_filename() ? folder.parent_path() : folder;
    if (!safeComponents(installRoot)) return {};
    std::error_code error;
    const auto root = fs::canonical(installRoot, error);
    if (error || !isLocalDrivePath(root) || !fs::is_directory(root, error)) return {};
    auto resolved = fs::canonical(exe.is_absolute() ? exe : root / exe, error);
    if (error || !isLocalDrivePath(resolved) || !safeComponents(resolved) ||
        !sameText(resolved.extension().native(), L".exe") || !fs::is_regular_file(resolved, error)) return {};
    auto child = resolved.begin();
    for (const auto& component : root) {
        if (child == resolved.end() || child->native() != component.native()) return {};
        ++child;
    }
    if (child == resolved.end()) return {};
    return resolved;
}

bool addGame(std::vector<Game>& games, Game game) {
    if (std::ranges::any_of(games, [&](const Game& row) {
        return sameText(row.target, game.target) || (!game.storeId.empty() && row.storeId == game.storeId);
    })) return false;
    games.push_back(std::move(game));
    return true;
}

std::optional<winrt::hstring> readManifest(const fs::path& path) {
    std::error_code error;
    const auto size = fs::file_size(path, error);
    if (error || !size || size > maxManifestBytes) return {};
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) || input.peek() != EOF) return {};
    std::string_view utf8(bytes);
    if (utf8.starts_with("\xEF\xBB\xBF")) utf8.remove_prefix(3);
    if (utf8.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (!count) return {};
    std::wstring decoded(static_cast<std::size_t>(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), decoded.data(), count) != count ||
        decoded.find(L'\0') != decoded.npos) return {};
    return winrt::hstring(decoded);
}

bool epicGameCategory(const JsonObject& item) {
    if (item.HasKey(L"AppCategories")) {
        for (const auto& category : item.GetNamedArray(L"AppCategories"))
            if (category.ValueType() == JsonValueType::String && category.GetString() == L"games") return true;
        return false;
    }
    const std::wstring technicalType(item.GetNamedString(L"TechnicalType", L""));
    std::wstring_view categories(technicalType);
    while (!categories.empty()) {
        const auto separator = categories.find(L',');
        if (categories.substr(0, separator) == L"games") return true;
        if (separator == categories.npos) break;
        categories.remove_prefix(separator + 1);
    }
    return false;
}

std::optional<Game> epicInstalledGame(const JsonObject& item) {
    if (!item.HasKey(L"bIsIncompleteInstall") || item.GetNamedBoolean(L"bIsIncompleteInstall") ||
        !item.GetNamedBoolean(L"bIsApplication", false) || !item.GetNamedBoolean(L"bIsExecutable", false) ||
        (item.HasKey(L"bIsDLC") && item.GetNamedBoolean(L"bIsDLC")) || !epicGameCategory(item)) return {};
    std::wstring name(item.GetNamedString(L"DisplayName", L""));
    const fs::path folder(std::wstring(item.GetNamedString(L"InstallLocation", L"")));
    const fs::path exe(std::wstring(item.GetNamedString(L"LaunchExecutable", L"")));
    const std::wstring app(item.GetNamedString(L"AppName", L""));
    const auto stem = exe.stem().native();
    constexpr std::wstring_view unrealEditorFortnite = L"UnrealEditorFortnite";
    if (name.empty() || !safeText(name) || name.find_first_not_of(L' ') == name.npos || exe.has_root_path() ||
        sameText(app, L"Fortnite_Studio") || sameText(stem, L"UnrealEditor") || sameText(stem, L"UE4Editor") ||
        sameText(std::wstring_view(stem).substr(0, unrealEditorFortnite.size()), unrealEditorFortnite)) return {};
    const std::wstring id = std::wstring(item.GetNamedString(L"CatalogNamespace", L"")) + L":" +
        std::wstring(item.GetNamedString(L"CatalogItemId", L"")) + L":" + app;
    if (!validEpicId(id)) return {};
    const auto target = installedExecutable(folder, exe);
    if (!target) return {};
    Game game{std::move(name), target->native()};
    game.source = GameSource::epic;
    game.storeId = id;
    return game;
}

class RegistryKey {
public:
    RegistryKey() = default;
    RegistryKey(const RegistryKey&) = delete;
    RegistryKey& operator=(const RegistryKey&) = delete;
    ~RegistryKey() { if (handle) RegCloseKey(handle); }
    HKEY handle{};
};

std::optional<std::wstring> registryText(HKEY key, const wchar_t* name) {
    std::array<wchar_t, 4096> value{};
    DWORD length = sizeof(value);
    const auto result = RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                                     nullptr, value.data(), &length);
    if (result == ERROR_FILE_NOT_FOUND) return std::wstring{};
    if (result != ERROR_SUCCESS || length < sizeof(wchar_t) || length % sizeof(wchar_t)) return {};
    std::wstring text(value.data(), length / sizeof(wchar_t) - 1);
    return safeText(text) ? std::optional(std::move(text)) : std::nullopt;
}

} // namespace

std::vector<Game> scanEpicManifests(const fs::path& folder, bool& partial) {
    std::vector<Game> games;
    if (folder.empty()) return games;
    std::error_code error;
    fs::directory_iterator item(folder, error), end;
    if (error) {
        if (error != std::errc::no_such_file_or_directory) partial = true;
        return games;
    }
    if (item == end) return games;

    struct Apartment {
        HRESULT result{RoInitialize(RO_INIT_MULTITHREADED)};
        ~Apartment() { if (SUCCEEDED(result)) RoUninitialize(); }
    } apartment;
    if (FAILED(apartment.result)) {
        partial = true;
        return games;
    }
    std::size_t visited{};
    for (; !error && item != end; item.increment(error)) {
        if (++visited > maxScanEntries || games.size() == maxGames) { partial = true; break; }
        if (!sameText(item->path().extension().native(), L".item")) continue;
        const auto status = item->symlink_status(error);
        if (error) { partial = true; error.clear(); continue; }
        if (!fs::is_regular_file(status)) continue;
        try {
            JsonObject manifest{nullptr};
            const auto payload = readManifest(item->path());
            if (!payload || !JsonObject::TryParse(*payload, manifest)) {
                partial = true;
                continue;
            }
            if (auto game = epicInstalledGame(manifest)) addGame(games, std::move(*game));
        } catch (const winrt::hresult_error&) {
            partial = true;
        }
    }
    if (error) partial = true;
    std::ranges::sort(games, {}, &Game::name);
    return games;
}

std::optional<Game> gogInstalledGame(std::wstring name, const fs::path& folder,
                                     const fs::path& exe, std::wstring arguments) {
    if (name.empty() || !safeText(name) || name.find_first_not_of(L' ') == name.npos ||
        !safeText(arguments) || arguments.size() > 240) return {};
    const auto target = installedExecutable(folder, exe);
    if (!target) return {};
    Game game{std::move(name), target->native(), L"", 0, false, std::move(arguments)};
    game.source = GameSource::gog;
    return game;
}

std::vector<Game> scanGogGames(bool& partial) {
    std::vector<Game> games;
    for (const auto view : {KEY_WOW64_32KEY, KEY_WOW64_64KEY}) {
        RegistryKey library;
        const auto opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\GOG.com\\Games", 0,
                                          KEY_READ | view, &library.handle);
        if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) continue;
        if (opened != ERROR_SUCCESS) { partial = true; continue; }
        for (DWORD i = 0; i < maxScanEntries; ++i) {
            wchar_t id[256]{};
            DWORD length = static_cast<DWORD>(std::size(id));
            const auto result = RegEnumKeyExW(library.handle, i, id, &length, nullptr, nullptr, nullptr, nullptr);
            if (result == ERROR_NO_MORE_ITEMS) break;
            if (result != ERROR_SUCCESS) { partial = true; break; }
            if (length == 0 || length > 20 || std::wstring_view(id, length).find_first_not_of(L"0123456789") != std::wstring_view::npos)
                continue;
            RegistryKey product;
            if (RegOpenKeyExW(library.handle, id, 0, KEY_QUERY_VALUE | view, &product.handle) != ERROR_SUCCESS) {
                partial = true;
                continue;
            }
            const auto dependency = registryText(product.handle, L"dependsOn");
            if (!dependency) { partial = true; continue; }
            if (!dependency->empty() && *dependency != L"0") continue;
            auto name = registryText(product.handle, L"gameName");
            auto folder = registryText(product.handle, L"path");
            auto exe = registryText(product.handle, L"exe");
            auto args = registryText(product.handle, L"launchParam");
            if (!name || !folder || !exe || !args) { partial = true; continue; }
            if (auto game = gogInstalledGame(std::move(*name), *folder, *exe, std::move(*args))) {
                game->storeId.assign(id, length);
                addGame(games, std::move(*game));
            }
            if (games.size() == maxGames || i + 1 == maxScanEntries) { partial = true; break; }
        }
        if (games.size() == maxGames) break;
    }
    std::ranges::sort(games, {}, &Game::name);
    return games;
}

} // namespace at
