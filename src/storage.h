#pragma once

#include "model.h"
#include "settings_backup.h"
#include <deque>
#include <filesystem>

namespace at {

namespace fs = std::filesystem;

enum class StartPage { home, metrics, tuning, gaming, settings };

struct Preferences {
    int intervalMs{1500};
    bool monitorHome{true};
    bool maximize{};
    bool pauseInBackground{};
    bool scanSteamOnOpen{true};
    StartPage startPage{};
    std::wstring preferredGpu;
    bool lightTheme{};
};

struct GameGraphicsProfile {
    std::wstring gpuModel, gpuName;
    std::map<std::wstring, int> values;
    bool operator==(const GameGraphicsProfile&) const = default;
};

enum class GameSource { local, epic, gog };

struct Game {
    std::wstring name, target, note;
    std::int64_t lastLaunch{};
    bool steam{};
    std::wstring arguments;
    std::optional<GameGraphicsProfile> graphics;
    bool restoreGraphicsOnExit{};
    GameSource source{};
    std::wstring storeId;
    std::wstring trackedExecutable;
    bool usesLauncher() const { return steam || source == GameSource::epic; }
    const std::wstring& restoreExecutable() const { return trackedExecutable.empty() ? target : trackedExecutable; }
    std::wstring_view sourceName() const {
        if (steam) return L"Steam";
        if (source == GameSource::epic) return L"Epic Games";
        if (source == GameSource::gog) return L"GOG";
        return L"Local executable";
    }
};

struct GameScanResult {
    std::vector<Game> games;
    std::wstring diagnostic;
    bool partial{};
};

struct GameScanChanges {
    size_t added{}, relocated{}, skippedAtCapacity{};
};

inline constexpr std::wstring_view steamCommonRedistributables = L"228980";

fs::path dataFolder();
fs::path dataFolder(const fs::path& localAppData);

fs::path recoveryFile(const fs::path& folder, const std::wstring& deviceKey);
std::vector<fs::path> recoveryProfiles(const fs::path& verified);
Preferences readPreferences(const fs::path& file, bool* unreadable = nullptr);
bool writePreferences(const fs::path& file, const Preferences& prefs);
std::vector<Game> readLibrary(const fs::path& file, bool* unreadable = nullptr);
bool writeLibrary(const fs::path& file, const std::vector<Game>& games);
bool validEpicId(std::wstring_view id);
GameScanResult scanSteam();
GameScanResult scanSteamLibraries(const fs::path& main);
GameScanResult scanInstalledGames();
GameScanChanges mergeDiscoveredGames(std::vector<Game>& library, std::vector<Game> discovered);
std::optional<Profile> readProfile(const fs::path& file);
bool writeProfile(const fs::path& file, const Profile& profile);
std::optional<SettingsBackup> readSettingsBackup(const fs::path& file);
bool writeSettingsBackup(const fs::path& file, const SettingsBackup& backup);
bool writeMetrics(const fs::path& file, const std::deque<Metrics>& history);
std::wstring widen(const char* value);

} // namespace at
