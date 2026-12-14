#include "storage.h"
#include "app_identity.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>

namespace at {
namespace {

constexpr size_t maxDataBytes = 524288;

bool atomicBytes(const fs::path& file, const void* value, size_t size) {
    if (file.empty() || size > maxDataBytes) return false;
    std::error_code error;
    if (!file.parent_path().empty()) fs::create_directories(file.parent_path(), error);
    if (error) return false;
    const auto temp = fs::path(file.native() + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                               std::to_wstring(GetTickCount64()) + L".tmp");
    HANDLE handle = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    const auto bytes = static_cast<DWORD>(size);
    DWORD written{};
    const bool saved = WriteFile(handle, value, bytes, &written, nullptr) &&
                       written == bytes && FlushFileBuffers(handle);
    CloseHandle(handle);
    if (saved && MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

bool atomicWrite(const fs::path& file, std::wstring_view value) {
    return atomicBytes(file, value.data(), value.size() * sizeof(wchar_t));
}

bool missingFile(const fs::path& file) {
    if (file.empty()) return true;
    if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const auto error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

std::wstring readText(const fs::path& file) {
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input) return {};
    const auto size = static_cast<std::streamoff>(input.tellg());
    if (size <= static_cast<std::streamoff>(sizeof(wchar_t)) ||
        size > static_cast<std::streamoff>(maxDataBytes) || size % sizeof(wchar_t)) return {};
    std::wstring buffer(static_cast<size_t>(size) / sizeof(wchar_t), L'\0');
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof() ||
        buffer.front() != L'\uFEFF' || buffer.find(L'\0') != std::wstring::npos) return {};
    return buffer.substr(1);
}

fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR buffer{};
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &buffer))) return {};
    fs::path result(buffer);
    CoTaskMemFree(buffer);
    return result;
}

bool steamId(std::wstring_view value) {
    return !value.empty() && value.size() <= 10 && value.find_first_not_of(L"0123456789") == value.npos;
}

bool settingKey(std::wstring_view key) {
    return !key.empty() && key.size() <= 64 &&
        key.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789-") == key.npos;
}

bool cleanText(std::wstring_view value) {
    return value.find(L'\0') == value.npos;
}

bool validGameGraphics(const GameGraphicsProfile& graphics) {
    return !graphics.gpuModel.empty() && graphics.gpuModel.size() <= 512 && graphics.gpuName.size() <= 200 &&
        cleanText(graphics.gpuModel) && cleanText(graphics.gpuName) &&
        !graphics.values.empty() && graphics.values.size() <= 64 &&
        std::ranges::all_of(graphics.values, [](const auto& entry) { return settingKey(entry.first); });
}

bool validGame(const Game& game) {
    if (game.name.empty() || game.arguments.size() > 240 || !cleanText(game.name) ||
        !cleanText(game.note) || !cleanText(game.arguments) || !cleanText(game.target)) return false;
    if (game.steam) return steamId(game.target);
    const fs::path target(game.target);
    return target.is_absolute() && _wcsicmp(target.extension().c_str(), L".exe") == 0;
}

bool duplicateGame(const Game& game, const std::vector<Game>& games, size_t before) {
    return std::ranges::any_of(games.begin(), games.begin() + static_cast<std::ptrdiff_t>(before), [&](const Game& row) {
        return game.steam == row.steam && CompareStringOrdinal(game.target.c_str(), -1, row.target.c_str(), -1, TRUE) == CSTR_EQUAL;
    });
}

std::vector<std::string> vdfStrings(const fs::path& file) {
    std::error_code error;
    const auto size = fs::file_size(file, error);
    if (error || size > 2 * 1024 * 1024) return {};
    std::ifstream input(file, std::ios::binary);
    std::string source(static_cast<size_t>(size), '\0');
    if (!input.read(source.data(), static_cast<std::streamsize>(source.size()))) return {};
    std::vector<std::string> fields;
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] != '"') continue;
        std::string field;
        for (++i; i < source.size() && source[i] != '"'; ++i) {
            if (source[i] == '\\' && i + 1 < source.size() &&
                (source[i + 1] == '\\' || source[i + 1] == '"')) ++i;
            field += source[i];
        }
        fields.push_back(std::move(field));
    }
    return fields;
}

std::wstring vdfValue(const std::vector<std::string>& fields, std::string_view key) {
    for (size_t i = 0; i + 1 < fields.size(); ++i)
        if (fields[i] == key) return widen(fields[i + 1].c_str());
    return {};
}

} // namespace

std::wstring widen(const char* value) {
    if (!value || !*value) return {};
    UINT codepage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    int size = MultiByteToWideChar(codepage, flags, value, -1, nullptr, 0);
    if (!size) {
        codepage = CP_ACP;
        flags = 0;
        size = MultiByteToWideChar(codepage, flags, value, -1, nullptr, 0);
    }
    if (size <= 1) return {};
    std::wstring result(size, L'\0');
    MultiByteToWideChar(codepage, flags, value, -1, result.data(), size);
    result.pop_back();
    return result;
}

fs::path dataFolder() {
    return dataFolder(knownFolder(FOLDERID_LocalAppData));
}

fs::path dataFolder(const fs::path& localAppData) {
    if (localAppData.empty()) return {};
    const auto current = localAppData / appName;
    // Reuse preferences, libraries and recovery files in place for earlier builds.
    for (const auto& candidate : {current, localAppData / L"RDNATuner", localAppData / L"AdrenalinTuner"}) {
        std::error_code error;
        const auto status = fs::status(candidate, error);
        if (fs::is_directory(status) ||
            (error && error != std::errc::no_such_file_or_directory && error != std::errc::not_a_directory))
            return candidate;
    }
    return current;
}

fs::path recoveryFile(const fs::path& folder, const std::wstring& deviceKey) {
    if (folder.empty() || deviceKey.empty()) return {};
    std::uint64_t hash = 14695981039346656037ull;
    for (wchar_t c : deviceKey) hash = (hash ^ static_cast<std::uint16_t>(c)) * 1099511628211ull;
    return folder / (L"recovery-" + std::to_wstring(hash) + L".atprofile");
}

std::vector<fs::path> recoveryProfiles(const fs::path& verified) {
    if (verified.empty()) return {};
    std::error_code error;
    const auto prefix = verified.filename().wstring() + L".pending-";
    std::vector<std::pair<fs::file_time_type, fs::path>> pending;
    std::vector<fs::path> result;
    if (readProfile(verified)) result.push_back(verified);
    fs::directory_iterator item(verified.parent_path(), error), end;
    for (; !error && item != end; item.increment(error)) {
        const auto name = item->path().filename().wstring();
        if (!name.starts_with(prefix) || !name.ends_with(L".atprofile")) continue;
        const auto stamp = item->last_write_time(error);
        if (!error && readProfile(item->path())) pending.emplace_back(stamp, item->path());
        error.clear();
    }
    std::ranges::sort(pending, std::greater{});
    for (size_t i = 0; i < std::min<size_t>(pending.size(), 12); ++i) result.push_back(pending[i].second);
    return result;
}

Preferences readPreferences(const fs::path& file, bool* unreadable) {
    if (unreadable) *unreadable = !missingFile(file);
    std::wistringstream in(readText(file));
    std::wstring header;
    Preferences prefs;
    if (!(in >> header >> prefs.intervalMs >> prefs.monitorHome >> prefs.maximize) ||
        (header != L"AT-PREFS-1" && header != L"AT-PREFS-2") ||
        (prefs.intervalMs != 1000 && prefs.intervalMs != 1500 && prefs.intervalMs != 3000 && prefs.intervalMs != 5000))
        return {};
    if (header == L"AT-PREFS-2") {
        int page{};
        if (!(in >> prefs.pauseInBackground >> prefs.scanSteamOnOpen >> page) ||
            page < 0 || page > static_cast<int>(StartPage::settings)) return {};
        prefs.startPage = static_cast<StartPage>(page);
    }
    in >> std::ws;
    if (!in.eof()) return {};
    if (unreadable) *unreadable = false;
    return prefs;
}

bool writePreferences(const fs::path& file, const Preferences& prefs) {
    std::wostringstream out;
    out << L"\uFEFFAT-PREFS-2\n" << prefs.intervalMs << L' ' << prefs.monitorHome << L' ' << prefs.maximize << L' ' <<
        prefs.pauseInBackground << L' ' << prefs.scanSteamOnOpen << L' ' << static_cast<int>(prefs.startPage) << L'\n';
    return atomicWrite(file, out.str());
}

std::vector<Game> readLibrary(const fs::path& file, bool* unreadable) {
    if (unreadable) *unreadable = !missingFile(file);
    std::wistringstream in(readText(file));
    std::wstring header;
    size_t count{};
    if (!(in >> header >> count) ||
        (header != L"AT-GAMES-1" && header != L"AT-GAMES-2" && header != L"AT-GAMES-3") || count > 1000) return {};
    std::vector<Game> games;
    for (size_t i = 0; i < count; ++i) {
        Game game;
        if (!(in >> game.steam >> game.lastLaunch >> std::quoted(game.name) >>
              std::quoted(game.target) >> std::quoted(game.note))) return {};
        if (header != L"AT-GAMES-1" && !(in >> std::quoted(game.arguments))) return {};
        if (header == L"AT-GAMES-3") {
            bool hasGraphics{};
            if (!(in >> hasGraphics)) return {};
            if (hasGraphics) {
                GameGraphicsProfile graphics;
                size_t fields{};
                if (!(in >> std::quoted(graphics.gpuModel) >> std::quoted(graphics.gpuName) >> fields) ||
                    !fields || fields > 64) return {};
                for (size_t j = 0; j < fields; ++j) {
                    std::wstring key;
                    int value{};
                    if (!(in >> key >> value) || !graphics.values.emplace(std::move(key), value).second) return {};
                }
                if (!validGameGraphics(graphics)) return {};
                graphics.gpuModel = std::wstring(gpuModel(graphics.gpuModel));
                game.graphics = std::move(graphics);
            }
        }
        if (!validGame(game) || duplicateGame(game, games, games.size())) return {};
        games.push_back(std::move(game));
    }
    in >> std::ws;
    if (!in.eof()) return {};
    if (unreadable) *unreadable = false;
    return games;
}

bool writeLibrary(const fs::path& file, const std::vector<Game>& games) {
    if (games.size() > 1000) return false;
    const bool hasProfiles = std::ranges::any_of(games, [](const Game& game) { return game.graphics.has_value(); });
    std::wostringstream out;
    out << (hasProfiles ? L"\uFEFFAT-GAMES-3\n" : L"\uFEFFAT-GAMES-2\n") << games.size() << L'\n';
    for (size_t i = 0; i < games.size(); ++i) {
        const auto& game = games[i];
        if (!validGame(game) || duplicateGame(game, games, i)) return false;
        out << game.steam << L' ' << game.lastLaunch << L' ' << std::quoted(game.name) << L' '
            << std::quoted(game.target) << L' ' << std::quoted(game.note) << L' ' << std::quoted(game.arguments);
        if (hasProfiles) out << L' ' << game.graphics.has_value();
        if (game.graphics) {
            if (!validGameGraphics(*game.graphics)) return false;
            out << L' ' << std::quoted(game.graphics->gpuModel) << L' ' << std::quoted(game.graphics->gpuName)
                << L' ' << game.graphics->values.size();
            for (const auto& [key, value] : game.graphics->values) out << L' ' << key << L' ' << value;
        }
        out << L'\n';
    }
    return atomicWrite(file, out.str());
}

std::vector<Game> scanSteam() {
    wchar_t path[32768]{};
    DWORD bytes = sizeof(path);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath",
                     RRF_RT_REG_SZ, nullptr, path, &bytes) != ERROR_SUCCESS) return {};
    const fs::path main(path);
    std::vector<fs::path> libraries{main};
    const auto fields = vdfStrings(main / L"steamapps" / L"libraryfolders.vdf");
    for (size_t i = 0; i + 1 < fields.size() && libraries.size() < 64; ++i) {
        if (fields[i] != "path") continue;
        fs::path library(widen(fields[i + 1].c_str()));
        if (library.is_absolute() && std::ranges::find(libraries, library) == libraries.end())
            libraries.push_back(std::move(library));
    }
    std::vector<Game> games;
    for (const auto& library : libraries) {
        std::error_code error;
        const auto steamApps = library / L"steamapps";
        fs::directory_iterator item(steamApps, error), end;
        for (; !error && item != end && games.size() < 1000; item.increment(error)) {
            const auto filename = item->path().filename().wstring();
            if (!filename.starts_with(L"appmanifest_") || !filename.ends_with(L".acf")) continue;
            const auto manifest = vdfStrings(item->path());
            const auto id = vdfValue(manifest, "appid");
            auto name = vdfValue(manifest, "name");
            const fs::path install(vdfValue(manifest, "installdir"));
            if (steamId(id) && !name.empty() && !install.empty() && install == install.filename() &&
                install != L"." && install != L".." && filename == L"appmanifest_" + id + L".acf" &&
                fs::is_directory(steamApps / L"common" / install, error) &&
                std::ranges::none_of(games, [&](const Game& g) { return g.target == id; }))
                games.push_back({std::move(name), id, L"", 0, true});
            error.clear();
        }
    }
    std::ranges::sort(games, {}, &Game::name);
    return games;
}

std::optional<Profile> readProfile(const fs::path& file) {
    std::wistringstream in(readText(file));
    std::wstring header;
    Profile result;
    size_t fields{}, points{};
    if (!(in >> header >> std::quoted(result.gpu) >> fields >> points) || header != L"AT-PROFILE-1" ||
        result.gpu.empty() || result.gpu.size() > 512 || fields > 64 || points > 32) return std::nullopt;
    result.gpu = std::wstring(gpuModel(result.gpu));
    for (size_t i = 0; i < fields; ++i) {
        std::wstring key;
        int value{};
        if (!(in >> key >> value) || !settingKey(key) || !result.values.emplace(key, value).second) return std::nullopt;
    }
    for (size_t i = 0; i < points; ++i) {
        FanPoint point;
        if (!(in >> point.temperature >> point.speed)) return std::nullopt;
        result.curve.push_back(point);
    }
    in >> std::ws;
    if (!in.eof()) return std::nullopt;
    return result;
}

bool writeProfile(const fs::path& file, const Profile& profile) {
    if (profile.gpu.empty() || profile.gpu.size() > 512 || !cleanText(profile.gpu) ||
        profile.values.size() > 64 || profile.curve.size() > 32 ||
        !std::ranges::all_of(profile.values, [](const auto& entry) { return settingKey(entry.first); }))
        return false;
    std::wostringstream out;
    out << L"\uFEFFAT-PROFILE-1\n" << std::quoted(profile.gpu) << L' ' <<
        profile.values.size() << L' ' << profile.curve.size() << L'\n';
    for (const auto& [key, value] : profile.values) out << key << L' ' << value << L'\n';
    for (const auto& point : profile.curve) out << point.temperature << L' ' << point.speed << L'\n';
    return atomicWrite(file, out.str());
}

bool writeMetrics(const fs::path& file, const std::deque<Metrics>& history) {
    if (history.empty()) return false;
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << "elapsed_ms";
    for (const auto column : metricColumns) stream << ',' << column;
    stream << "\r\n" << std::setprecision(8);
    const auto first = history.front().timeMs;
    for (const auto& sample : history) {
        stream << (sample.timeMs >= first ? sample.timeMs - first : 0);
        for (auto value : sample.values) {
            stream << ',';
            if (value && std::isfinite(*value)) stream << *value;
        }
        stream << "\r\n";
    }
    const auto text = stream.str();
    return atomicBytes(file, text.data(), text.size());
}

} // namespace at
