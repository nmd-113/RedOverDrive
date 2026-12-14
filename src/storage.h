#pragma once

#include "model.h"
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
};

struct GameGraphicsProfile {
    std::wstring gpuModel, gpuName;
    std::map<std::wstring, int> values;
    bool operator==(const GameGraphicsProfile&) const = default;
};

struct Game {
    std::wstring name, target, note;
    std::int64_t lastLaunch{};
    bool steam{};
    std::wstring arguments;
    std::optional<GameGraphicsProfile> graphics;
};

fs::path dataFolder();
fs::path dataFolder(const fs::path& localAppData);

fs::path recoveryFile(const fs::path& folder, const std::wstring& deviceKey);
std::vector<fs::path> recoveryProfiles(const fs::path& verified);
Preferences readPreferences(const fs::path& file, bool* unreadable = nullptr);
bool writePreferences(const fs::path& file, const Preferences& prefs);
std::vector<Game> readLibrary(const fs::path& file, bool* unreadable = nullptr);
bool writeLibrary(const fs::path& file, const std::vector<Game>& games);
std::vector<Game> scanSteam();
std::optional<Profile> readProfile(const fs::path& file);
bool writeProfile(const fs::path& file, const Profile& profile);
bool writeMetrics(const fs::path& file, const std::deque<Metrics>& history);
std::wstring widen(const char* value);

} // namespace at
