#include "storage.h"
#include "app_identity.h"
#include "launcher_scan.h"

#include <windows.h>
#include <cfgmgr32.h>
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

bool absoluteExecutable(const std::wstring& text) {
    if (!cleanText(text)) return false;
    const fs::path path(text);
    return path.is_absolute() && _wcsicmp(path.extension().c_str(), L".exe") == 0;
}

bool validGame(const Game& game) {
    if (game.name.empty() || game.arguments.size() > 240 || !cleanText(game.name) ||
        !cleanText(game.note) || !cleanText(game.arguments) || !cleanText(game.target)) return false;
    if (game.source == GameSource::epic) {
        if (game.steam || !validEpicId(game.storeId) || !game.arguments.empty()) return false;
    } else if (game.source == GameSource::gog) {
        if (game.steam || game.storeId.empty() || game.storeId.size() > 20 ||
            game.storeId.find_first_not_of(L"0123456789") != game.storeId.npos) return false;
    } else if (game.source != GameSource::local || !game.storeId.empty()) return false;
    if (!game.trackedExecutable.empty() &&
        (!game.usesLauncher() || !absoluteExecutable(game.trackedExecutable))) return false;
    if (game.steam && game.restoreGraphicsOnExit && game.trackedExecutable.empty()) return false;
    if (game.steam) return game.source == GameSource::local && steamId(game.target);
    return absoluteExecutable(game.target);
}

bool sameGameTarget(const Game& left, const Game& right) {
    return left.steam == right.steam && CompareStringOrdinal(left.target.c_str(), -1, right.target.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool sameStoreGame(const Game& left, const Game& right) {
    return !left.storeId.empty() && left.source == right.source && left.storeId == right.storeId;
}

bool duplicateGame(const Game& game, const std::vector<Game>& games, size_t before) {
    return std::ranges::any_of(games.begin(), games.begin() + static_cast<std::ptrdiff_t>(before), [&](const Game& row) {
        return sameGameTarget(game, row) || sameStoreGame(game, row);
    });
}

std::optional<std::vector<std::string>> vdfStrings(const fs::path& file) {
    std::error_code error;
    const auto size = fs::file_size(file, error);
    if (error || !size || size > 2 * 1024 * 1024) return {};
    std::ifstream input(file, std::ios::binary);
    std::string source(static_cast<size_t>(size), '\0');
    if (!input.read(source.data(), static_cast<std::streamsize>(source.size()))) return {};
    std::vector<std::string> fields;
    size_t depth = 0;
    bool hasBlock = false;
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '/' && i + 1 < source.size() && source[i + 1] == '/') {
            i = source.find('\n', i + 2);
            if (i == source.npos) break;
            continue;
        }
        if (source[i] == '{') { ++depth; hasBlock = true; continue; }
        if (source[i] == '}') { if (!depth) return {}; --depth; continue; }
        if (source[i] != '"') continue;
        std::string field;
        for (++i; i < source.size() && source[i] != '"'; ++i) {
            if (source[i] == '\\' && i + 1 < source.size() &&
                (source[i + 1] == '\\' || source[i + 1] == '"')) ++i;
            field += source[i];
        }
        if (i == source.size()) return {};
        fields.push_back(std::move(field));
    }
    if (fields.empty() || !hasBlock || depth) return {};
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
        (header != L"AT-PREFS-1" && header != L"AT-PREFS-2" && header != L"AT-PREFS-3" && header != L"AT-PREFS-4") ||
        (prefs.intervalMs != 1000 && prefs.intervalMs != 1500 && prefs.intervalMs != 3000 && prefs.intervalMs != 5000))
        return {};
    if (header != L"AT-PREFS-1") {
        int page{};
        if (!(in >> prefs.pauseInBackground >> prefs.scanSteamOnOpen >> page) ||
            page < 0 || page > static_cast<int>(StartPage::settings)) return {};
        prefs.startPage = static_cast<StartPage>(page);
    }
    if (header == L"AT-PREFS-4" && !(in >> prefs.lightTheme)) return {};
    if (header == L"AT-PREFS-3" || header == L"AT-PREFS-4") {
        in >> std::ws;
        if (in.peek() != L'"' || !(in >> std::quoted(prefs.preferredGpu)) || prefs.preferredGpu.size() >= MAX_DEVICE_ID_LEN ||
            std::ranges::any_of(prefs.preferredGpu, [](wchar_t c) { return c < L' ' || c == L'\x7f'; })) return {};
    }
    in >> std::ws;
    if (!in.eof()) return {};
    if (unreadable) *unreadable = false;
    return prefs;
}

bool writePreferences(const fs::path& file, const Preferences& prefs) {
    std::wostringstream out;
    if (prefs.preferredGpu.size() >= MAX_DEVICE_ID_LEN ||
        std::ranges::any_of(prefs.preferredGpu, [](wchar_t c) { return c < L' ' || c == L'\x7f'; })) return false;
    out << (prefs.lightTheme ? L"\uFEFFAT-PREFS-4\n" : prefs.preferredGpu.empty() ? L"\uFEFFAT-PREFS-2\n" : L"\uFEFFAT-PREFS-3\n") << prefs.intervalMs <<
        L' ' << prefs.monitorHome << L' ' << prefs.maximize << L' ' << prefs.pauseInBackground << L' ' <<
        prefs.scanSteamOnOpen << L' ' << static_cast<int>(prefs.startPage);
    if (prefs.lightTheme) out << L' ' << prefs.lightTheme;
    out << L'\n';
    if (prefs.lightTheme || !prefs.preferredGpu.empty()) out << std::quoted(prefs.preferredGpu) << L'\n';
    return atomicWrite(file, out.str());
}

std::vector<Game> readLibrary(const fs::path& file, bool* unreadable) {
    if (unreadable) *unreadable = !missingFile(file);
    std::wistringstream in(readText(file));
    std::wstring header;
    size_t count{};
    if (!(in >> header >> count) || count > 1000 || header.size() != 10 ||
        !header.starts_with(L"AT-GAMES-") || header.back() < L'1' || header.back() > L'6') return {};
    const int version = header.back() - L'0';
    std::vector<Game> games;
    for (size_t i = 0; i < count; ++i) {
        Game game;
        if (!(in >> game.steam >> game.lastLaunch >> std::quoted(game.name) >>
              std::quoted(game.target) >> std::quoted(game.note))) return {};
        if (version >= 2 && !(in >> std::quoted(game.arguments))) return {};
        if (version >= 3) {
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
        if (version >= 4 && !(in >> game.restoreGraphicsOnExit)) return {};
        if (version >= 5) {
            int source{};
            if (!(in >> source >> std::quoted(game.storeId)) || source < 0 || source > static_cast<int>(GameSource::gog)) return {};
            game.source = static_cast<GameSource>(source);
        }
        if (version >= 6) {
            in >> std::ws;
            if (in.peek() != L'"' || !(in >> std::quoted(game.trackedExecutable))) return {};
        } else if (game.usesLauncher() && game.restoreGraphicsOnExit) return {};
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
    const bool hasTracking = std::ranges::any_of(games, [](const Game& game) {
        return game.usesLauncher() && (game.restoreGraphicsOnExit || !game.trackedExecutable.empty());
    });
    const bool hasSource = hasTracking || std::ranges::any_of(games, [](const Game& game) {
        return game.source != GameSource::local;
    });
    const bool hasExitRestore = hasSource || std::ranges::any_of(games, &Game::restoreGraphicsOnExit);
    const bool hasProfiles = hasExitRestore || std::ranges::any_of(games, [](const Game& game) { return game.graphics.has_value(); });
    std::wostringstream out;
    out << (hasTracking ? L"\uFEFFAT-GAMES-6\n" : hasSource ? L"\uFEFFAT-GAMES-5\n" : hasExitRestore ? L"\uFEFFAT-GAMES-4\n" :
        hasProfiles ? L"\uFEFFAT-GAMES-3\n" : L"\uFEFFAT-GAMES-2\n")
        << games.size() << L'\n';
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
        if (hasExitRestore) out << L' ' << game.restoreGraphicsOnExit;
        if (hasSource) out << L' ' << static_cast<int>(game.source) << L' ' << std::quoted(game.storeId);
        if (hasTracking) out << L' ' << std::quoted(game.trackedExecutable);
        out << L'\n';
    }
    return atomicWrite(file, out.str());
}

bool validEpicId(std::wstring_view id) {
    constexpr std::wstring_view characters = L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.";
    if (id.empty() || id.size() > 384 || id.front() == L':' || id.back() == L':' ||
        id.find(L"::") != id.npos || std::ranges::count(id, L':') != 2) return false;
    return std::ranges::all_of(id, [&](wchar_t c) { return c == L':' || characters.find(c) != characters.npos; });
}

GameScanResult scanSteam() {
    wchar_t path[32768]{};
    DWORD bytes = sizeof(path);
    const auto status = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath",
                                    RRF_RT_REG_SZ, nullptr, path, &bytes);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND)
        return {{}, L"Steam's installation could not be found."};
    if (status != ERROR_SUCCESS)
        return {{}, L"Steam's installation details could not be read.", true};
    return scanSteamLibraries(fs::path(path));
}

GameScanResult scanSteamLibraries(const fs::path& main) {
    if (!main.is_absolute()) return {{}, L"Steam's installation path is invalid.", true};
    std::vector<fs::path> libraries{main};
    bool partial = false;
    const auto config = main / L"steamapps" / L"libraryfolders.vdf";
    std::error_code configError;
    const bool configExists = fs::exists(config, configError);
    if (configError) partial = true;
    if (configExists) {
        const auto fields = vdfStrings(config);
        if (!fields || CompareStringOrdinal(widen(fields->front().c_str()).c_str(), -1, L"libraryfolders", -1, TRUE) != CSTR_EQUAL) {
            partial = true;
        } else {
            const auto addLibrary = [&](const std::string& value) {
                fs::path library(widen(value.c_str()));
                if (!library.is_absolute()) { partial = true; return; }
                if (std::ranges::find(libraries, library) != libraries.end()) return;
                if (libraries.size() == 64) { partial = true; return; }
                libraries.push_back(std::move(library));
            };
            const bool modern = std::ranges::find(*fields, "path") != fields->end();
            if (modern) {
                for (size_t i = 1; i < fields->size(); ++i) {
                    if ((*fields)[i] != "path") continue;
                    if (++i == fields->size()) { partial = true; break; }
                    addLibrary((*fields)[i]);
                }
            } else {
                // Older Steam builds stored numeric library keys directly beside their paths.
                for (size_t i = 1; i + 1 < fields->size(); i += 2) {
                    const auto& key = (*fields)[i];
                    if (!key.empty() && key.find_first_not_of("0123456789") == key.npos)
                        addLibrary((*fields)[i + 1]);
                }
                if (fields->size() % 2 == 0) partial = true;
            }
        }
    }
    std::vector<Game> games;
    bool scanned = false;
    for (const auto& library : libraries) {
        std::error_code error;
        const auto steamApps = library / L"steamapps";
        fs::directory_iterator item(steamApps, error), end;
        if (error) { partial = true; continue; }
        scanned = true;
        for (; !error && item != end && games.size() < 1000; item.increment(error)) {
            const auto filename = item->path().filename().wstring();
            if (!filename.starts_with(L"appmanifest_") || !filename.ends_with(L".acf")) continue;
            const auto manifest = vdfStrings(item->path());
            if (!manifest) { partial = true; continue; }
            const auto id = vdfValue(*manifest, "appid");
            auto name = vdfValue(*manifest, "name");
            const fs::path install(vdfValue(*manifest, "installdir"));
            if (steamId(id) && id != steamCommonRedistributables && !name.empty() && !install.empty() && install == install.filename() &&
                install != L"." && install != L".." && filename == L"appmanifest_" + id + L".acf" &&
                fs::is_directory(steamApps / L"common" / install, error) &&
                std::ranges::none_of(games, [&](const Game& g) { return g.target == id; }))
                games.push_back({std::move(name), id, L"", 0, true});
            if (error) { partial = true; error.clear(); }
        }
        if (error || item != end) partial = true;
    }
    std::ranges::sort(games, {}, &Game::name);
    if (!scanned) return {{}, L"No Steam library could be scanned.", true};
    return {std::move(games), partial ? L"Some Steam library entries could not be scanned." : L"", partial};
}

GameScanResult scanInstalledGames() {
    auto result = scanSteam();
    result.diagnostic.clear();
    const auto programData = knownFolder(FOLDERID_ProgramData);
    bool partial = programData.empty();
    auto epic = programData.empty() ? std::vector<Game>{} :
        scanEpicManifests(programData / L"Epic" / L"EpicGamesLauncher" / L"Data" / L"Manifests", partial);
    bool gogPartial = false;
    auto gog = scanGogGames(gogPartial);
    const auto epicChanges = mergeDiscoveredGames(result.games, std::move(epic));
    const auto gogChanges = mergeDiscoveredGames(result.games, std::move(gog));
    result.partial = result.partial || partial || gogPartial || epicChanges.skippedAtCapacity || gogChanges.skippedAtCapacity;
    if (result.partial) result.diagnostic = L"Some launcher entries could not be scanned or added.";
    std::ranges::sort(result.games, {}, &Game::name);
    return result;
}

GameScanChanges mergeDiscoveredGames(std::vector<Game>& library, std::vector<Game> discovered) {
    GameScanChanges changes;
    for (auto& game : discovered) {
        if (!validGame(game) || std::ranges::any_of(library, [&](const Game& row) { return sameGameTarget(game, row); })) continue;
        const auto existing = std::ranges::find_if(library, [&](const Game& row) { return sameStoreGame(game, row); });
        if (existing == library.end()) {
            if (library.size() >= 1000) { ++changes.skippedAtCapacity; continue; }
            library.push_back(std::move(game));
            ++changes.added;
        } else {
            std::error_code error;
            const auto prior = fs::status(existing->target, error);
            if (prior.type() == fs::file_type::not_found && fs::is_regular_file(game.target, error)) {
                if (CompareStringOrdinal(existing->trackedExecutable.c_str(), -1,
                    existing->target.c_str(), -1, TRUE) == CSTR_EQUAL) existing->trackedExecutable.clear();
                existing->target = std::move(game.target);
                existing->restoreGraphicsOnExit = false;
                ++changes.relocated;
            }
        }
    }
    return changes;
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

std::optional<SettingsBackup> readSettingsBackup(const fs::path& file) {
    return parseSettingsBackup(readText(file));
}

bool writeSettingsBackup(const fs::path& file, const SettingsBackup& backup) {
    const auto text = serializeSettingsBackup(backup);
    return !text.empty() && atomicWrite(file, L"\uFEFF" + text);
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
