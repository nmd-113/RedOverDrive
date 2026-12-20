#include "../src/storage.h"
#include "../src/auto_tuning.h"
#include "../src/adlx_lifecycle.h"
#include "../src/launcher_scan.h"
#include "../src/display_color.h"
#include "../src/settings_backup.h"
#include "../src/transaction.h"
#include "chill_range.h"

#include <windows.h>

#include <fstream>
#include <iomanip>
#include <iostream>
#include <thread>

namespace {

bool check(bool expression, const char* message) {
    if (!expression) std::cerr << message << '\n';
    return expression;
}

bool writeText(const at::fs::path& target, std::wstring_view text) {
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(text.data()), static_cast<std::streamsize>(text.size() * sizeof(wchar_t)));
    return out.good();
}

bool chillFrameLimitChecks() {
    using namespace at;
    Snapshot state;
    state.fields = {
        {L"chill", L"", L"", Group::graphics, {0, 1, 1}, 1},
        {L"chill-min", L"", L"", Group::graphics, {30, 300, 1}, 40},
        {L"chill-max", L"", L"", Group::graphics, {30, 300, 1}, 60},
        {L"frame-limit", L"", L"", Group::graphics, {0, 1, 1}, 1},
        {L"frame-limit-fps", L"", L"", Group::graphics, {30, 300, 1}, 40}
    };
    bool passed = check(chillFrameLimitWarning(state).find(L"minimum") != std::wstring::npos,
        "FRTC at Chill minimum was not diagnosed");
    state.fields[4].value = 50;
    passed &= check(chillFrameLimitWarning(state).find(L"maximum") != std::wstring::npos,
        "FRTC below Chill maximum was not diagnosed");
    state.fields[4].value = 60;
    passed &= check(chillFrameLimitWarning(state).empty(), "FRTC at Chill maximum produced a false warning");
    state.fields[4].value.reset();
    passed &= check(!chillFrameLimitWarning(state).empty(), "Unreadable active FRTC was not diagnosed");
    state.fields[3].value = 0;
    passed &= check(chillFrameLimitWarning(state).empty(), "Disabled FRTC produced a false warning");
    state.fields[3].value = 1;
    state.fields[0].value = 0;
    passed &= check(chillFrameLimitWarning(state).empty(), "Disabled Chill produced a false warning");
    return passed;
}

bool chillRangeRestoreChecks() {
    using namespace at;
    using at::hardware_test::chillRangeChanges;
    Snapshot current;
    current.gpu = L"adapter-a";
    current.fields = {
        {L"chill", L"", L"", Group::graphics, {0, 1, 1}, 1},
        {L"chill-min", L"", L"", Group::graphics, {30, 300, 1}, 100},
        {L"chill-max", L"", L"", Group::graphics, {30, 300, 1}, 120},
        {L"frame-limit", L"", L"", Group::graphics, {0, 1, 1}, std::nullopt},
        {L"core-voltage", L"", L"", Group::core, {900, 1200, 1}, 1100, false, true}
    };
    const auto changes = chillRangeChanges(current, L"adapter-a", 47, 59);
    bool passed = check(changes && changes->size() == 2 && (*changes)[0].key == L"chill-min" &&
        (*changes)[0].expected == 100 && (*changes)[0].value == 47 && (*changes)[1].key == L"chill-max" &&
        (*changes)[1].expected == 120 && (*changes)[1].value == 59,
        "Unrelated unreadable or read-only fields prevented restoring Chill");
    passed &= check(!chillRangeChanges(current, L"adapter-b", 47, 59), "Chill restore targeted a different GPU");
    passed &= check(!chillRangeChanges(current, L"adapter-a", 60, 40), "Chill restore accepted an inverted range");
    current.fields[1].value = 47;
    current.fields[2].value = 59;
    const auto unchanged = chillRangeChanges(current, L"adapter-a", 47, 59);
    passed &= check(unchanged && unchanged->empty(), "Already restored Chill generated a write");
    current.fields[1].value.reset();
    passed &= check(!chillRangeChanges(current, L"adapter-a", 47, 59), "Unreadable Chill minimum permitted an unsafe write");
    current.fields[1].value = 40;
    current.fields[1].readOnly = true;
    passed &= check(!chillRangeChanges(current, L"adapter-a", 47, 59), "Read-only Chill minimum permitted an unsafe write");
    current.fields[1].readOnly = false;
    current.fields[0].value = 0;
    passed &= check(!chillRangeChanges(current, L"adapter-a", 47, 59), "Inactive Chill permitted an unsafe restore");
    return passed;
}

bool terminationChecks() {
    using namespace at;
    bool passed = true;
    for (const auto result : {ADLX_OK, ADLX_ORPHAN_OBJECTS, ADLX_FAIL, ADLX_PENDING_OPERATION,
                             ADLX_TIMEOUT_OPERATION, ADLX_TERMINATED, ADLX_ALREADY_INITIALIZED}) {
        AdlxTerminationState session;
        int unloaded = 0, retained = 0;
        session.finish(result, [&] { ++unloaded; }, [&] { ++retained; });
        const bool ended = result == ADLX_OK || result == ADLX_ORPHAN_OBJECTS;
        passed &= check(unloaded == (ended ? 1 : 0) && retained == (ended ? 0 : 1) &&
            session.canOpen() == ended && (ended ? !session.failure() : session.failure() == result),
            "ADLX termination did not select the correct runtime lifetime");
        if (!ended) {
            session.finish(ADLX_OK, [&] { ++unloaded; }, [&] { ++retained; });
            passed &= check(!session.canOpen() && session.failure() == result && unloaded == 0 && retained == 1,
                "An uncertain ADLX session allowed a second termination or unload");
        } else {
            session.finish(ADLX_OK, [&] { ++unloaded; }, [&] { ++retained; });
            passed &= check(session.canOpen() && unloaded == 2 && !retained,
                "A cleanly terminated session could not be reopened and closed again");
        }
    }
    return passed;
}

bool autoTuningChecks() {
    using namespace at;
    using namespace std::chrono_literals;
    Snapshot factory;
    factory.gpu = L"adapter-a";
    factory.factory = true;
    factory.presetModeKnown = factory.tuningReadbackReady = true;
    factory.automaticMode = 0;
    factory.autoTuningSupport = {true, false, std::nullopt};
    factory.fields.push_back({L"core-voltage", L"GPU voltage", L"mV", Group::core, {900, 1200, 1}, 1150});
    factory.curve = {{30, 15}, {80, 100}};
    bool passed = check(canStartAutoTuning(factory, 0) && !canStartAutoTuning(factory, 1) &&
        !canStartAutoTuning(factory, 2) && !canStartAutoTuning(factory, 3), "Auto Tuning mode support was ignored");
    auto active = factory;
    active.currentPreset = 2;
    passed &= check(!canStartAutoTuning(active, 0), "Active driver preset could start Auto Tuning");
    active = factory;
    active.factory = std::nullopt;
    passed &= check(!canStartAutoTuning(active, 0), "Unknown factory state could start Auto Tuning");
    active = factory;
    active.autoTuningPending = true;
    passed &= check(!canStartAutoTuning(active, 0), "Pending run could start Auto Tuning again");
    active = factory;
    active.automaticMode = 1;
    active.fields.front().value = 1100;
    passed &= check(!canStartAutoTuning(active, 0) && !sameTuningState(factory, active),
        "Active Auto Tuning was accepted as the factory baseline");

    AutoTuningCompletion listener;
    passed &= check(!listener.waitFor(1ms) && !autoTuningModeVerified(factory, active, 0, std::nullopt),
        "Auto Tuning was verified before the callback");
    const AutoTuningFlags selected{true, false, false}, wrong{false, true, false}, mixed{true, true, false};
    std::jthread driver([&] { listener.record(selected); });
    const auto completion = listener.waitFor(500ms);
    listener.record(wrong);
    passed &= check(completion == selected && listener.waitFor(0ms) == selected &&
        autoTuningModeVerified(factory, active, 0, completion) && autoTuningReadbackAvailable(factory, active) &&
        !autoTuningModeVerified(factory, active, 0, mixed) && !autoTuningModeVerified(factory, factory, 0, completion),
        "Auto Tuning accepted an incorrect completion event or stale readback");
    active.gpu = L"adapter-b";
    passed &= check(!autoTuningModeVerified(factory, active, 0, completion),
        "Auto Tuning completion verified the wrong GPU");
    factory.devices = {{factory.gpu, L"same-model"}};
    active.devices = {{active.gpu, L"same-model"}};
    passed &= check(!differentTuningGpu(factory, active), "Different runtime keys alone identified two physical GPUs");
    factory.devices.front().recoveryKey = L"instance:physical-a";
    active.devices.front().recoveryKey = L"instance:physical-b";
    passed &= check(differentTuningGpu(factory, active), "A separately identified GPU would be locked by pending Auto Tuning");
    active.devices.front().recoveryKey = L"instance:physical-a";
    passed &= check(!differentTuningGpu(factory, active), "A changed GPU key released its own pending tuning lock");
    active = factory;
    active.fields.front().value.reset();
    passed &= check(!autoTuningReadbackAvailable(factory, active) && !sameTuningState(factory, active),
        "Missing voltage readback was accepted");
    // Simulate a delayed callback, missing getters, changing values, then two matching reads.
    auto tuned = factory;
    tuned.automaticMode = 1;
    tuned.factory = false;
    tuned.fields.front().value = 1100;
    auto unreadable = tuned;
    unreadable.fields.front().value.reset();
    auto changing = tuned;
    changing.fields.front().value = 1110;
    std::vector<Snapshot> observations{unreadable, changing, tuned, tuned};
    size_t reads = 0;
    passed &= check(pollAutoTuningReadback(factory, factory, 0, completion, [&] { return observations.at(reads++); }) &&
        reads == observations.size(), "Delayed completion was verified before two stable readable observations");
    reads = 0;
    passed &= check(!pollAutoTuningReadback(factory, unreadable, 0, completion, [&] { ++reads; return unreadable; }) &&
        reads == 8, "Missing getters were promoted or the readback retries were unbounded");
    reads = 0;
    passed &= check(!pollAutoTuningReadback(factory, tuned, 0, completion, [&] {
        return ++reads % 2 ? changing : tuned;
    }) && reads == 8, "Unstable Auto Tuning values were accepted");
    auto replaced = tuned;
    replaced.devices.front().recoveryKey = L"instance:replacement";
    reads = 0;
    passed &= check(!pollAutoTuningReadback(factory, tuned, 0, completion, [&] { ++reads; return replaced; }) &&
        reads == 1 && !canResetPendingAutoTuning(factory, replaced, 0, true),
        "Auto Tuning accepted or allowed reset on a GPU with a reused runtime key");
    passed &= check(!stableAutoTuningReadback(factory, tuned, tuned, 0, std::nullopt) &&
        !stableAutoTuningReadback(factory, tuned, tuned, 0, wrong) &&
        !canResetPendingAutoTuning(factory, tuned, 0, false) &&
        canResetPendingAutoTuning(factory, unreadable, 0, true) &&
        canResetPendingAutoTuning(factory, factory, 0, true),
        "Pending Auto Tuning verification or explicit factory recovery policy was incorrect");
    auto unknownFactory = tuned;
    unknownFactory.factory.reset();
    reads = 0;
    passed &= check(!pollAutoTuningReadback(factory, unknownFactory, 0, completion, [&] {
        ++reads; return unknownFactory;
    }) && reads == 8 && !canResetPendingAutoTuning(factory, unknownFactory, 0, true),
        "Unreadable factory status allowed verified Auto Tuning or reset");
    reads = 0;
    passed &= check(!pollFactoryReadback(factory, tuned, [&] { ++reads; return tuned; }) && reads == 8,
        "An active Auto Tuning mode resolved an unconfirmed factory reset");
    observations = {tuned, factory, factory};
    reads = 0;
    passed &= check(pollFactoryReadback(factory, tuned, [&] { return observations.at(reads++); }) &&
        reads == observations.size(), "Late factory recovery was not verified after two matching reads");
    reads = 0;
    passed &= check(!pollFactoryReadback(factory, factory, [&] { ++reads; return replaced; }) && reads == 1,
        "Factory reset readback accepted a replaced GPU");
    auto otherMode = tuned;
    otherMode.automaticMode = 2;
    passed &= check(!canResetPendingAutoTuning(factory, otherMode, 0, true), "A different Auto Tuning mode allowed pending reset");
    active = factory;
    active.curve.front().speed++;
    passed &= check(!sameTuningState(factory, active), "Different fan curve was accepted as restored");
    return passed;
}

bool profileChecks(const at::fs::path& dir) {
    const auto file = dir / L"sample.atprofile";
    const at::Profile example{L"PCI\\RX 7800 XT", {{L"core-voltage", -20}, {L"power-limit", 5}}, {{50, 25}, {65, 50}}};
    bool passed = check(at::writeProfile(file, example), "Could not write profile");
    passed &= check(at::readProfile(file) == example, "Profile did not round-trip");
    const at::Profile replacement{example.gpu, {{L"core-voltage", -30}}, {}};
    passed &= check(at::writeProfile(file, replacement) && at::readProfile(file) == replacement, "Profile replacement failed");
    const at::Profile invalidKey{example.gpu, {{L"core voltage", -30}}, {}};
    auto invalidGpu = replacement;
    invalidGpu.gpu += L'\0';
    passed &= check(!at::writeProfile(file, invalidKey) && !at::writeProfile(file, invalidGpu) &&
        at::readProfile(file) == replacement, "Malformed profile save replaced the last good profile");
    auto invalid = [&](std::wstring_view text) {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(text.data()), static_cast<std::streamsize>(text.size() * sizeof(wchar_t)));
        out.close();
        return !at::readProfile(file);
    };
    passed &= check(invalid(L"\uFEFFAT-PROFILE-1\nGPU 2 0\ncore 1\ncore 2\n"), "Duplicate key was accepted");
    passed &= check(invalid(L"\uFEFFAT-PROFILE-1\nGPU 1 32\ncore 1\n"), "Truncated curve was accepted");
    passed &= check(invalid(L"\uFEFFAT-PROFILE-1\nGPU 0 0\nextra\n"), "Trailing text was accepted");
    passed &= check(invalid(L"\uFEFFAT-PROFILE-1\nGPU 1 0\ncore 9999999999999999\n"), "Overflowing value was accepted");

    const auto localAppData = dir / L"local-app-data";
    const auto legacyData = localAppData / L"AdrenalinTuner";
    const auto rdnaData = localAppData / L"RDNATuner";
    const auto currentData = localAppData / L"RedOverDrive";
    passed &= check(at::dataFolder({}).empty() && at::dataFolder(localAppData) == currentData,
        "A fresh install did not choose the RedOverDrive data folder");
    at::fs::create_directories(legacyData);
    passed &= check(at::writePreferences(legacyData / L"preferences.atdata", {3000}) &&
        at::dataFolder(localAppData) == legacyData &&
        at::readPreferences(at::dataFolder(localAppData) / L"preferences.atdata").intervalMs == 3000 &&
        !at::fs::exists(currentData), "The renamed app did not reuse the previous preferences in place");
    passed &= check(writeText(currentData, L"file name collision") && at::dataFolder(localAppData) == legacyData,
        "A regular file blocked access to an existing data folder");
    at::fs::remove(currentData);
    at::fs::create_directories(rdnaData);
    passed &= check(at::dataFolder(localAppData) == rdnaData, "The newer legacy folder did not take precedence");
    at::fs::create_directories(currentData);
    passed &= check(at::dataFolder(localAppData) == currentData &&
        at::readPreferences(legacyData / L"preferences.atdata").intervalMs == 3000,
        "The RedOverDrive folder did not take precedence or the legacy file changed");
    at::fs::remove(legacyData / L"preferences.atdata");
    for (const auto& folder : {currentData, rdnaData, legacyData, localAppData})
        at::fs::remove(folder);

    const auto preferences = dir / L"prefs";
    passed &= check(at::writePreferences(preferences, {3000, false, true, true, false, at::StartPage::tuning}), "Could not save preferences");
    const auto read = at::readPreferences(preferences);
    passed &= check(read.intervalMs == 3000 && !read.monitorHome && read.maximize && read.pauseInBackground &&
        !read.scanSteamOnOpen && read.startPage == at::StartPage::tuning, "Preferences did not round-trip");
    bool unreadable = true;
    passed &= check(at::readPreferences(dir / L"missing", &unreadable).intervalMs == 1500 && !unreadable, "Missing preferences failed");
    passed &= check(writeText(preferences, L"\uFEFFAT-PREFS-1\n5000 1 0\n") &&
        at::readPreferences(preferences, &unreadable).intervalMs == 5000 && !unreadable, "v1 preferences failed to migrate");
    passed &= check(writeText(preferences, L"\uFEFFAT-PREFS-1\n5000 1 0 junk\n") &&
        at::readPreferences(preferences, &unreadable).intervalMs == 1500 && unreadable, "Corrupt preferences indistinguishable from missing");
    auto perGpu = read;
    perGpu.preferredGpu = L"PCI\\VEN_1002&DEV_747E\\PORT-B";
    passed &= check(at::writePreferences(preferences, perGpu) &&
        at::readPreferences(preferences, &unreadable).preferredGpu == perGpu.preferredGpu && !unreadable,
        "GPU preference did not round-trip its exact instance ID");
    passed &= check(writeText(preferences, L"\uFEFFAT-PREFS-3\n1500 1 0 0 1 0\nno-quotes\n") &&
        at::readPreferences(preferences, &unreadable).preferredGpu.empty() && unreadable,
        "Invalid GPU preference was accepted");
    passed &= check(writeText(preferences, L"\uFEFFAT-PREFS-2\n3000 0 1 1 0 2\n") &&
        !at::readPreferences(preferences, &unreadable).lightTheme && !unreadable,
        "v2 preferences did not default to dark theme");
    passed &= check(writeText(preferences, L"\uFEFFAT-PREFS-3\n3000 0 1 1 0 2\n\"GPU-B\"\n") &&
        !at::readPreferences(preferences, &unreadable).lightTheme && !unreadable,
        "v3 preferences did not default to dark theme");
    auto light = perGpu;
    light.lightTheme = true;
    passed &= check(at::writePreferences(preferences, light), "Could not save light theme");
    const auto lightRead = at::readPreferences(preferences, &unreadable);
    passed &= check(!unreadable && lightRead.lightTheme && lightRead.preferredGpu == light.preferredGpu &&
        lightRead.intervalMs == light.intervalMs && lightRead.monitorHome == light.monitorHome &&
        lightRead.maximize == light.maximize && lightRead.pauseInBackground == light.pauseInBackground &&
        lightRead.scanSteamOnOpen == light.scanSteamOnOpen && lightRead.startPage == light.startPage,
        "Light theme preferences did not round-trip");
    light.preferredGpu.clear();
    passed &= check(at::writePreferences(preferences, light) &&
        at::readPreferences(preferences, &unreadable).lightTheme && !unreadable,
        "Light theme without a GPU preference did not round-trip");
    auto dark = lightRead;
    dark.lightTheme = false;
    passed &= check(at::writePreferences(preferences, dark), "Could not save dark theme");
    const auto darkRead = at::readPreferences(preferences, &unreadable);
    passed &= check(!unreadable && !darkRead.lightTheme && darkRead.preferredGpu == perGpu.preferredGpu,
        "Switching back to dark theme lost the GPU preference");
    for (const auto* invalidTheme : {L"\uFEFFAT-PREFS-4\n1500 1 0 0 1 0 2\n\"GPU\"\n",
                                L"\uFEFFAT-PREFS-4\n1500 1 0 0 1 0\n\"GPU\"\n",
                                L"\uFEFFAT-PREFS-4\n1500 1 0 0 1 0 1\nGPU\n",
                                L"\uFEFFAT-PREFS-4\n1500 1 0 0 1 0 1\n\"GPU\" extra\n"}) {
        passed &= check(writeText(preferences, invalidTheme) &&
            !at::readPreferences(preferences, &unreadable).lightTheme && unreadable,
            "Invalid v4 theme preferences were accepted");
    }
    const auto games = dir / L"games";
    const std::vector<at::Game> library{{L"Game \"One\"", L"C:\\Games\\One.exe", L"Ține minte", 123, false, L"-width 1920"},
                                       {L"Steam Game", L"1234", L"", 0, true}};
    passed &= check(at::writeLibrary(games, library), "Could not save game library");
    const auto loaded = at::readLibrary(games);
    passed &= check(loaded.size() == 2 && loaded[0].note == library[0].note &&
                    loaded[0].name == library[0].name && loaded[0].arguments == library[0].arguments &&
                    loaded[1].steam && !loaded[0].graphics && !loaded[1].graphics, "V2 game library did not round-trip");
    auto withGraphics = library;
    withGraphics[0].graphics = at::GameGraphicsProfile{L"PCI\\RX 7800 XT", L"Radeon RX 7800 XT",
        {{L"anti-lag", 0}, {L"chill-max", 120}, {L"vsync", 1}}};
    withGraphics[1].graphics = at::GameGraphicsProfile{L"PCI\\RX 7800 XT", L"Radeon RX 7800 XT", {{L"anti-lag", 1}}};
    passed &= check(at::writeLibrary(games, withGraphics), "Could not write saved game graphics");
    const auto loadedGraphics = at::readLibrary(games, &unreadable);
    passed &= check(!unreadable && loadedGraphics.size() == 2 && loadedGraphics[0].graphics == withGraphics[0].graphics &&
        loadedGraphics[0].arguments == library[0].arguments && loadedGraphics[1].graphics == withGraphics[1].graphics,
        "V3 game graphics did not preserve GPU binding, disabled values or separate titles");
    auto withExitRestore = withGraphics;
    withExitRestore[0].restoreGraphicsOnExit = true;
    const bool savedExitRestore = at::writeLibrary(games, withExitRestore);
    const auto loadedExitRestore = at::readLibrary(games, &unreadable);
    passed &= check(savedExitRestore && !unreadable && loadedExitRestore.size() == 2 &&
        loadedExitRestore[0].restoreGraphicsOnExit && !loadedExitRestore[1].restoreGraphicsOnExit &&
        loadedExitRestore[0].graphics == withGraphics[0].graphics, "V4 opt-in restore did not round-trip");
    auto invalidGraphics = withGraphics;
    invalidGraphics[0].graphics->gpuModel.clear();
    passed &= check(!at::writeLibrary(games, invalidGraphics), "An unbound game graphics profile was written");
    const auto afterInvalid = at::readLibrary(games, &unreadable);
    passed &= check(!unreadable && afterInvalid.size() == 2 && afterInvalid[0].graphics == withGraphics[0].graphics,
        "Failed game graphics save overwrote the last good library");
    auto duplicateTarget = withGraphics;
    duplicateTarget.push_back(duplicateTarget[0]);
    duplicateTarget.back().target = L"c:\\games\\ONE.EXE";
    passed &= check(!at::writeLibrary(games, duplicateTarget) && at::readLibrary(games, &unreadable).size() == 2 &&
        !unreadable, "Duplicate game save replaced the last good library");
    passed &= check(writeText(games, L"\uFEFFAT-GAMES-3\n1\n1 0 \"Game\" \"1234\" \"\" \"\" 1 \"GPU\" \"Radeon\" 2 anti-lag 1 anti-lag 0\n") &&
        at::readLibrary(games, &unreadable).empty() && unreadable, "Duplicate game graphics field accepted");
    passed &= check(writeText(games, L"\uFEFFAT-GAMES-1\n1\n1 0 \"Old game\" \"1234\" \"Notes\"\n") &&
        at::readLibrary(games, &unreadable).size() == 1 && !unreadable, "v1 game library failed to migrate");
    passed &= check(writeText(games, L"\uFEFFAT-GAMES-1\n2\n1 0 \"One\" \"1234\" \"\"\n1 0 \"Two\" \"1234\" \"\"\n") &&
        at::readLibrary(games, &unreadable).empty() && unreadable, "Duplicate game accepted");

    const auto pending = dir / L"sample.atprofile.pending-1.atprofile";
    passed &= check(at::writeProfile(pending, replacement), "Could not write pending recovery");
    auto recovery = at::recoveryProfiles(file);
    passed &= check(recovery == std::vector{pending}, "Corrupt recovery masked a valid pending profile");
    passed &= check(at::writeProfile(file, example) && at::recoveryProfiles(file) == std::vector{file, pending},
        "Verified and pending recovery profiles were not both listed");
    const auto csv = dir / L"metrics.csv";
    at::Metrics first, second;
    first.timeMs = 100;
    first.values[at::usage] = 4.5;
    second.timeMs = 3250;
    passed &= check(at::writeMetrics(csv, {first, second}), "Could not export metrics");
    std::ifstream csvInput(csv, std::ios::binary);
    const std::string csvText((std::istreambuf_iterator<char>(csvInput)), {});
    passed &= check(csvText.starts_with("elapsed_ms,gpu_usage_pct,") && csvText.find("\r\n0,4.5,") != csvText.npos &&
        csvText.find("\r\n3150,,") != csvText.npos, "CSV did not preserve timing or missing values");
    return passed;
}

bool backupChecks(const at::fs::path& dir) {
    using namespace at;
    Snapshot current;
    current.gpu = L"gpu";
    current.display = L"screen";
    current.devices.push_back({L"gpu", L"model", L"GPU"});
    current.displays.push_back({L"screen", L"Monitor", L"gpu", L"exact \"identity\""});
    current.displays.front().desktopAttached = true;
    current.fields = {
        {L"anti-lag", L"Anti-lag", L"", Group::graphics, {0, 1, 1}, 0, true},
        {L"afmf", L"AFMF", L"", Group::graphics, {0, 1, 1}, 1, true},
        {L"freesync", L"FreeSync", L"", Group::display, {0, 1, 1}, 1, true}
    };
    current.fields[1].systemWide = true;
    const auto graphics = captureSettings(current, Group::graphics);
    const auto display = captureSettings(current, Group::display);
    bool passed = check(graphics && graphics->values == std::map<std::wstring, int>{{L"anti-lag", 0}},
        "Graphics backup omitted Off or included a system-wide value");
    if (!graphics || !display) return false;
    const auto file = dir / L"display.atsettings";
    passed &= check(writeSettingsBackup(file, *display) && readSettingsBackup(file) == display,
        "Display backup file did not round-trip");
    const SettingsBackup invalid;
    passed &= check(!writeSettingsBackup(file, invalid) && readSettingsBackup(file) == display,
        "Invalid backup replaced an existing display backup");
    const auto encoded = serializeSettingsBackup(*display);
    passed &= check(parseSettingsBackup(encoded) == display, "Display backup did not round-trip");
    passed &= check(!parseSettingsBackup(encoded + L"extra") &&
        !parseSettingsBackup(L"AT-SETTINGS-1\ngraphics \"model\" \"\" \"\" 2\nanti-lag 1\nanti-lag 0\n"),
        "Backup parser accepted trailing data or duplicate settings");
    current.fields.front().value = 1;
    const auto preview = previewSettingsRestore(current, Group::graphics, *graphics);
    passed &= check(preview.error.empty() && preview.draft == std::map<std::wstring, std::wstring>{{L"value/anti-lag", L"0"}},
        "Graphics restore did not stage the verified difference");
    Field chill{L"chill", L"Radeon Chill", L"", Group::graphics, {0, 1, 1}, 0, true};
    Field limit{L"chill-min", L"Chill minimum", L"FPS", Group::graphics, {30, 300, 1}};
    limit.dependency = {L"chill", 1};
    limit.readAfterParentChange = true;
    current.fields.push_back(chill);
    current.fields.push_back(limit);
    SettingsBackup grouped{Group::graphics, L"model", L"", L"", {{L"chill", 1}, {L"chill-min", 60}}};
    const auto firstPass = previewSettingsRestore(current, Group::graphics, grouped);
    passed &= check(firstPass.error.empty() && firstPass.deferred == 1 && firstPass.unavailable == 0 &&
        firstPass.draft == std::map<std::wstring, std::wstring>{{L"value/chill", L"1"}},
        "Hidden dependent backup value was not deferred until its parent is applied");
    current.fields[current.fields.size() - 2].value = 1;
    current.fields.back().value = 50;
    const auto secondPass = previewSettingsRestore(current, Group::graphics, grouped);
    passed &= check(secondPass.deferred == 0 && secondPass.unavailable == 0 &&
        secondPass.draft == std::map<std::wstring, std::wstring>{{L"value/chill-min", L"60"}},
        "A newly readable dependent backup value was not staged");
    auto other = current.displays.front();
    other.key = L"identical-screen";
    current.displays.push_back(other);
    passed &= check(!captureSettings(current, Group::display) &&
        !previewSettingsRestore(current, Group::display, *display).error.empty(), "Ambiguous monitor identity accepted");
    current.displays.erase(current.displays.begin());
    current.display = other.key;
    passed &= check(!previewSettingsRestore(current, Group::display, *display).error.empty(),
        "Display restore accepted another monitor with the same fingerprint");
    current.displays.front().identity = L"other monitor";
    passed &= check(!previewSettingsRestore(current, Group::display, *display).error.empty(),
        "Display restore accepted the wrong monitor");
    passed &= check(!previewSettingsRestore(current, Group::display, *graphics).error.empty(),
        "Display restore accepted a graphics backup");
    return passed;
}

bool transactionChecks() {
    bool passed = true;
    at::Display monitor;
    monitor.identity = L"test monitor";
    monitor.width = 2560;
    monitor.height = 1440;
    monitor.refresh = 144;
    passed &= check(!monitor.active() && !monitor.canConfigure(), "Native mode was mistaken for desktop attachment");
    monitor.desktopAttached = false;
    passed &= check(!monitor.canConfigure(), "An inactive display allowed writes");
    monitor.desktopAttached = true;
    passed &= check(monitor.canConfigure(), "An identified, attached display rejected configuration");
    monitor.key = L"display";
    monitor.gpu = L"owner";
    monitor.colorTarget = L"target-a";
    auto changed = monitor;
    passed &= check(at::sameVerifiedDisplayTarget(monitor, changed), "Verified display target was rejected");
    changed.gpu = L"other-owner";
    passed &= check(!at::sameVerifiedDisplayTarget(monitor, changed), "Display owner changed without rejecting the target");
    changed = monitor;
    changed.colorTarget = L"target-b";
    passed &= check(!at::sameVerifiedDisplayTarget(monitor, changed), "Windows display target changed without rejection");
    changed = monitor;
    changed.colorTarget.clear();
    passed &= check(!at::sameVerifiedDisplayTarget(monitor, changed), "Known Windows display target disappeared without rejection");
    auto legacyMonitor = monitor;
    legacyMonitor.colorTarget.clear();
    passed &= check(at::sameVerifiedDisplayTarget(legacyMonitor, changed), "Older driver without Windows target details was rejected");
    changed = monitor;
    changed.identity.clear();
    passed &= check(!at::sameVerifiedDisplayTarget(monitor, changed), "Incomplete monitor identity allowed a display write");
    changed = monitor;
    changed.desktopAttached = false;
    passed &= check(!at::sameVerifiedDisplayTarget(monitor, changed), "Inactive monitor allowed a display write");
    monitor.identity.clear();
    passed &= check(monitor.active() && !monitor.canConfigure(), "A display with no identity allowed writes");
    at::Field colorDepth{L"color-depth", L"Output color depth", L"bpc", at::Group::display, {6, 16, 2}};
    colorDepth.options = {L"8 bpc", L"12 bpc"};
    colorDepth.optionValues = {8, 12};
    passed &= check(colorDepth.optionValue(1) == 12 && colorDepth.optionIndex(8) == 0 &&
        colorDepth.accepts(12) && !colorDepth.accepts(10) && !colorDepth.accepts(1),
        "A sparse driver option was mistaken for a numeric range or UI index");
    at::Field contiguous{L"aa-mode", L"Anti-aliasing mode", L"", at::Group::graphics, {0, 2, 1}};
    contiguous.options = {L"Application", L"Enhance", L"Override"};
    passed &= check(contiguous.accepts(0) && contiguous.optionIndex(2) == 2 && contiguous.optionValue(1) == 1 &&
        !contiguous.accepts(-1) && !contiguous.accepts(3), "Legacy contiguous graphics choices did not keep their values");
    at::Field tessellationLevel{L"tessellation-level", L"Maximum tessellation level", L"", at::Group::graphics, {1, 64, 1}};
    tessellationLevel.options = {L"Off", L"2×", L"4×", L"6×", L"8×", L"16×", L"32×", L"64×"};
    tessellationLevel.optionValues = {1, 2, 4, 6, 8, 16, 32, 64};
    tessellationLevel.dependency = {L"tessellation-mode", 2};
    passed &= check(tessellationLevel.optionValue(0) == 1 && tessellationLevel.optionValue(5) == 16 &&
        !tessellationLevel.accepts(5) && tessellationLevel.needsParent(1) &&
        !tessellationLevel.dependency.allows(1) && tessellationLevel.dependency.allows(2),
        "Tessellation level did not preserve sparse values and the Override prerequisite");
    at::Field morphological{L"morphological-aa", L"Morphological anti-aliasing", L"", at::Group::graphics, {0, 1, 1}, {}, true};
    morphological.dependency = {L"aa-mode", 1, 2};
    passed &= check(!morphological.needsParent(0) && morphological.needsParent(1) &&
        !morphological.dependency.allows(std::nullopt) && !morphological.dependency.allows(0) &&
        morphological.dependency.allows(1) && morphological.dependency.allows(2),
        "Morphological anti-aliasing failed to honor both modes or could not be turned off");

    monitor.pixelFormat = L"RGB";
    monitor.hdcp = false;
    monitor.desktopWidth = 2560;
    monitor.desktopHeight = 1440;
    monitor.bitsPerChannel = 8;
    auto output = monitor;
    const auto retimed = at::applyWrites({{L"Color depth",
        [&] { output.bitsPerChannel = 12; output.refresh = 60; return 0; },
        [&] { output = monitor; return 0; },
        [&] { return output.bitsPerChannel == 12; },
        [&] { return output.bitsPerChannel == monitor.bitsPerChannel; }
    }}, 99, [] { return true; }, [&] { return at::sameDisplayOutput(monitor, output); },
        [&] { return at::sameDisplayOutput(monitor, output); });
    passed &= check(!retimed.applied && retimed.restored && output.bitsPerChannel == 8,
        "Correct depth reported success despite the setter changing refresh rate");
    output.bitsPerChannel = 12;
    output.refresh = 143.972;
    passed &= check(at::sameDisplayOutput(monitor, output), "Color depth or refresh rounding was treated as a link mode change");
    output.hdcp.reset();
    passed &= check(!at::sameDisplayOutput(monitor, output), "Missing HDCP read-back was treated as known unchanged");
    const at::CustomResolution active{2560, 1440, 144, 0};
    auto otherMode = active;
    --otherMode.refresh;
    passed &= check(at::sameActiveResolution(active, otherMode) && !at::sameResolutionMode(active, otherMode),
        "Active resolution protection must tolerate rounding but exact saved modes must remain distinct");
    --otherMode.refresh;
    passed &= check(!at::sameActiveResolution(active, otherMode), "Distinct refresh rates were treated as the active mode");
    otherMode = active;
    otherMode.timing[1] = 2720;
    passed &= check(at::sameResolutionMode(active, otherMode) && active != otherMode,
        "Raw timing differences were not preserved for exact mode removal");
    passed &= check(at::Range{-10, 15, 5}.accepts(-5) && !at::Range{-10, 15, 5}.accepts(-3), "Range step check failed");
    passed &= check(at::validCurve({{50, 25}, {60, 25}, {70, 50}}, {20, 100, 5}, {0, 100, 5}), "Valid curve rejected");
    passed &= check(!at::validCurve({{50, 25}, {50, 30}}, {20, 100, 5}, {0, 100, 5}), "Repeated temperature accepted");
    passed &= check(!at::validCurve({{50, 25}, {60, 20}}, {20, 100, 5}, {0, 100, 5}), "Decreasing fan speed accepted");
    int a = 1, b = 2;
    const auto restoreA = [&] { a = 1; return 0; };
    const auto restoreB = [&] { b = 2; return 0; };
    const auto aOk = [&] { return a == 5; };
    const auto aRestored = [&] { return a == 1; };
    const auto bOk = [&] { return b == 6; };
    const auto bRestored = [&] { return b == 2; };
    const auto fail = at::applyWrites({
        {L"first", [&] { a = 5; b = 9; return 99; }, restoreA, aOk, aRestored},
        {L"second", [&] { b = 6; return 0; }, restoreB, bOk, bRestored}
    }, 99);
    passed &= check(!fail.applied && fail.restored && a == 1 && b == 2, "Side effect from a failed writer was not rolled back");
    passed &= check(fail.message.find(L"factory reset") != fail.message.npos, "Factory reset requirement missing");
    const auto mismatch = at::applyWrites({{L"first", [&] { a = 6; return 0; }, restoreA, aOk, aRestored}}, 99);
    passed &= check(!mismatch.applied && mismatch.restored && a == 1, "Read-back mismatch failed to restore");
    const auto failedUndo = at::applyWrites({{L"first", [&] { a = 6; return 0; }, [] { return 1; }, aOk, aRestored}}, 99);
    passed &= check(!failedUndo.applied && !failedUndo.restored, "Failed rollback was reported as verified");
    int calls{};
    const auto stale = at::applyWrites({{L"first", [&] { ++calls; return 0; }, restoreA, aOk, aRestored}}, 99);
    passed &= check(!stale.attempted && !stale.applied && calls == 0, "A stale baseline reached a hardware setter");
    a = 1;
    bool unreadable = false;
    const auto lost = at::applyWrites({{L"first", [&] { unreadable = true; return 99; },
        [&] { ++calls; return 0; }, aOk, [&]() -> std::optional<bool> {
            return unreadable ? std::nullopt : std::optional{true};
        }}}, 99);
    passed &= check(!lost.applied && !lost.restored && calls == 0, "Missing rollback read issued a blind setter");
    const auto differentTarget = at::applyWrites({{L"first", [&] { ++calls; return 0; }, restoreA, aOk, aRestored}},
        99, [] { return false; });
    passed &= check(!differentTarget.applied && calls == 0, "Changed hardware target reached a setter");
    const auto freshMismatch = at::applyWrites({{L"first", [&] { a = 5; return 0; }, restoreA, aOk, aRestored}},
        99, [] { return true; }, [] { return false; });
    passed &= check(!freshMismatch.applied && freshMismatch.restored && a == 1, "Fresh snapshot mismatch bypassed rollback");
    const auto freshRollbackMismatch = at::applyWrites({{L"first", [&] { a = 5; return 99; }, restoreA, aOk, aRestored}},
        99, [] { return true; }, [] { return true; }, [] { return false; });
    passed &= check(!freshRollbackMismatch.applied && !freshRollbackMismatch.restored &&
        freshRollbackMismatch.attempted && a == 1, "Fresh rollback mismatch was accepted");
    at::Snapshot partial;
    partial.gpu = L"adapter-a";
    partial.fields = {
        {L"chill", L"Chill", L"", at::Group::graphics, {0, 1, 1}, 0, true},
        {L"chill-min", L"Minimum FPS", L"", at::Group::graphics, {30, 120, 1}, 61},
        {L"chill-max", L"Maximum FPS", L"", at::Group::graphics, {30, 120, 1}},
        {L"boost", L"Boost", L"", at::Group::graphics, {0, 1, 1}, 1, true}
    };
    const std::array attemptedGraphics{
        at::Change{L"chill", 1, 0}, at::Change{L"chill-min", 50, 60}, at::Change{L"chill-max", 100, 110}
    };
    const auto remaining = at::verifiedGraphicsResidual(partial, L"adapter-a", attemptedGraphics);
    passed &= check(remaining.size() == 1 && remaining.front().key == L"chill" &&
        remaining.front().expected == 1 && remaining.front().value == 0 &&
        at::verifiedGraphicsResidual(partial, L"adapter-b", attemptedGraphics).empty(),
        "Partial graphics recovery accepted unattempted, mismatched, unreadable, or wrong-GPU writes");
    passed &= check(at::gpuModel(L"PCI\\VEN_1002&DEV_747E\\6&1") == L"PCI\\VEN_1002&DEV_747E" &&
        at::gpuModel(L"other") == L"other", "GPU identity normalization failed");
    at::Device first{L"slot-a@1", L"identical-model", L"Same Radeon"}, second{L"slot-b@2", L"identical-model", L"Same Radeon"};
    first.instance = L"slot-a";
    second.instance = L"slot-b";
    const std::array gpus{first, second};
    const std::array reordered{second, first};
    const std::array missing{first};
    const std::array conflicting{second, second};
    passed &= check(!at::selectGpu(gpus, {}, {}, true) && at::selectGpu(gpus, second.key, {}, true) == 1 &&
        at::selectGpu(reordered, {}, second.instance, true) == 0 && !at::selectGpu(missing, second.key, first.instance, true) &&
        !at::selectGpu(missing, {}, second.instance, true) && !at::selectGpu(conflicting, second.key, {}, true) &&
        !at::selectGpu(conflicting, {}, second.instance, true) && !at::selectGpu(missing, {}, first.instance, false) &&
        at::selectGpu(missing, {}, {}, true) == 0, "GPU selection fell back, ignored identity, or depended on enumeration order");
    const auto success = at::applyWrites({{L"first", [&] { a = 5; return 0; }, restoreA, aOk, aRestored}}, 99);
    return check(success.applied && a == 5, "Successful write was rejected") && passed;
}

bool displayColorChecks() {
    using namespace at;
    const DesktopRegion primary{0, 0, 2560, 1440};
    const DesktopRegion secondary{-2560, 0, 2560, 1440};
    const AdapterLuid adapter{1, 0};
    const AdapterLuid otherAdapter{2, 0};
    const MonitorModel sameModel{12, 34};
    const MonitorModel otherModel{12, 35};
    std::array targets{
        WindowsColorTarget{primary, adapter, sameModel, L"primary", 1, DisplayColorMode::sdr, true},
        WindowsColorTarget{secondary, adapter, sameModel, L"secondary", 2, DisplayColorMode::hdr, true},
    };

    bool passed = check(findDisplayColorTarget(targets, primary, adapter, sameModel) == &targets[0] &&
        findDisplayColorTarget(targets, secondary, adapter, sameModel) == &targets[1],
        "Identical extended monitors did not map to their own SDR and HDR targets");
    targets[1].mode = DisplayColorMode::unknown;
    passed &= check(findDisplayColorTarget(targets, primary, adapter, sameModel) == &targets[0] &&
        findDisplayColorTarget(targets, secondary, adapter, sameModel) == &targets[1],
        "Unknown color on a secondary display changed the primary mapping");
    passed &= check(findDisplayColorTarget(targets, primary, {}, sameModel) == &targets[0],
        "Matching monitor model and geometry were rejected when ADLX had no adapter LUID");
    passed &= check(!findDisplayColorTarget(targets, primary, otherAdapter, sameModel) &&
        !findDisplayColorTarget(targets, primary, adapter, otherModel) &&
        !findDisplayColorTarget(targets, primary, {}, {}),
        "Wrong adapter, wrong monitor model, or missing identity was accepted");

    targets[1].desktop = primary;
    targets[1].devicePath.clear();
    passed &= check(!findDisplayColorTarget(targets, primary, adapter, sameModel),
        "A second path with the same geometry was ignored because its identity was unavailable");
    targets[1].desktop.reset();
    targets[0].independent = false;
    passed &= check(!findDisplayColorTarget(targets, primary, adapter, sameModel), "A cloned target was accepted");
    targets[0].independent = true;
    targets[0].desktop.reset();
    passed &= check(!findDisplayColorTarget(targets, primary, adapter, sameModel), "Missing target geometry was accepted");
    targets[0].desktop = primary;
    targets[0].devicePath.clear();
    passed &= check(!findDisplayColorTarget(targets, primary, adapter, sameModel), "A missing monitor path was accepted");
    return passed;
}

bool steamLibraryChecks(const at::fs::path& dir) {
    using namespace at;
    const auto main = dir / L"SteamFixture";
    const auto apps = main / L"steamapps";
    const auto installed = apps / L"common" / L"Game";
    fs::create_directories(installed);
    std::ofstream(apps / L"appmanifest_123.acf") << R"VDF("AppState" { "appid" "123" "name" "Fixture" "installdir" "Game" })VDF";
    auto result = scanSteamLibraries(main);
    bool passed = check(!result.partial && result.games.size() == 1, "Missing legacy libraryfolders file blocked a valid main library");
    const auto config = apps / L"libraryfolders.vdf";
    const auto secondary = dir / L"SecondarySteam";
    const auto secondaryApps = secondary / L"steamapps";
    const auto secondaryGame = secondaryApps / L"common" / L"SecondGame";
    fs::create_directories(secondaryGame);
    std::ofstream(secondaryApps / L"appmanifest_789.acf") << R"VDF("AppState" { "appid" "789" "name" "Second" "installdir" "SecondGame" })VDF";
    std::ofstream(config) << R"VDF("libraryfolders" { "0" { "path" )VDF" << std::quoted(secondary.generic_string()) << " } }";
    result = scanSteamLibraries(main);
    passed &= check(!result.partial && result.games.size() == 2, "Modern secondary Steam library was not discovered");
    std::ofstream(config) << R"VDF("LibraryFolders" { "TimeNextStatsReport" "123" "1" )VDF" <<
        std::quoted(secondary.generic_string()) << " }";
    result = scanSteamLibraries(main);
    passed &= check(!result.partial && result.games.size() == 2, "Legacy secondary Steam library was not discovered");
    fs::remove(secondaryApps / L"appmanifest_789.acf");
    fs::remove(secondaryGame);
    fs::remove(secondaryApps / L"common");
    fs::remove(secondaryApps);
    fs::remove(secondary);
    std::ofstream(config) << R"VDF("libraryfolders" { "path" "unterminated)VDF";
    result = scanSteamLibraries(main);
    passed &= check(result.partial && result.games.size() == 1, "Malformed libraryfolders silently reported a complete scan");
    std::ofstream(config) << R"VDF("libraryfolders" { "path" "relative-library" })VDF";
    result = scanSteamLibraries(main);
    passed &= check(result.partial && result.games.size() == 1, "Invalid secondary library path silently reported a complete scan");
    std::ofstream(config) << R"VDF("libraryfolders" { "path" "relative")VDF";
    result = scanSteamLibraries(main);
    passed &= check(result.partial && result.games.size() == 1, "Unbalanced libraryfolders silently reported a complete scan");
    std::ofstream(config) << R"VDF("wrong-root" {})VDF";
    result = scanSteamLibraries(main);
    passed &= check(result.partial && result.games.size() == 1, "Invalid libraryfolders root silently reported a complete scan");
    std::vector<Game> full;
    for (int id = 1; id <= 1000; ++id) full.push_back({L"Game", std::to_wstring(id), L"", 0, true});
    const auto capacity = mergeDiscoveredGames(full, {{L"Additional game", L"1001", L"", 0, true}});
    passed &= check(capacity.skippedAtCapacity == 1 && full.size() == 1000, "Full game library did not report skipped games");
    fs::remove(config);
    std::ofstream(apps / L"appmanifest_456.acf") << R"VDF("AppState" { "appid" "456)VDF";
    result = scanSteamLibraries(main);
    passed &= check(result.partial && result.games.size() == 1, "Unreadable manifest silently reported a complete scan");
    fs::remove(apps / L"appmanifest_456.acf");
    fs::remove(apps / L"appmanifest_123.acf");
    fs::remove(installed);
    fs::remove(apps / L"common");
    fs::remove(apps);
    fs::remove(main);
    return passed;
}

bool launcherChecks(const at::fs::path& dir) {
    using namespace at;
    const auto manifests = dir / L"manifests";
    const auto install = dir / L"Installed";
    fs::create_directory(manifests);
    fs::create_directory(install);
    std::ofstream(install / L"game.exe").put('x');
    std::ofstream(install / L"gog.exe").put('x');
    std::ofstream(dir / L"outside.exe").put('x');
    const auto manifest = [&](const char* filename, const char* exe, const char* name, bool incomplete = false,
                              const char* category = "games", const char* app = "artifact") {
        std::ofstream out(manifests / filename);
        out << "{\"AppCategories\":[" << std::quoted(category) << "],\"AppName\":" << std::quoted(app) <<
            ",\"bIsIncompleteInstall\":" << (incomplete ? "true" : "false") <<
            ",\"bIsApplication\":true,\"bIsExecutable\":true,\"CatalogNamespace\":\"namespace\",\"CatalogItemId\":\"item\"," <<
            "\"DisplayName\":" << std::quoted(name) << ",\"InstallLocation\":" <<
            std::quoted(install.generic_string()) << ",\"LaunchExecutable\":" << std::quoted(exe) << "}";
    };
    manifest("valid.item", "game.exe", "Epic Test");
    manifest("duplicate.item", "game.exe", "Epic Test");
    manifest("incomplete.item", "game.exe", "Incomplete", true, "games", "incomplete");
    manifest("tool.item", "game.exe", "Tool", false, "tools", "tool");
    manifest("traversal.item", "../outside.exe", "Traversal", false, "games", "traversal");
    manifest("uri.item", "game.exe", "Invalid route", false, "games", "artifact?install=true");
    manifest("stale.item", "deleted.exe", "Uninstalled", false, "games", "stale");
    std::ofstream(manifests / L"malformed.item") << "{?";
    bool partial = false;
    auto epic = scanEpicManifests(manifests, partial);
    bool passed = check(partial && epic.size() == 1 && epic[0].source == GameSource::epic && epic[0].usesLauncher() &&
        epic[0].storeId == L"namespace:item:artifact" && epic[0].name == L"Epic Test", "Epic metadata validation failed");
    auto gog = gogInstalledGame(L"GOG Test", install, install / L"gog.exe", L"--test");
    passed &= check(gog && !gog->usesLauncher() && gog->source == GameSource::gog && gog->arguments == L"--test" &&
        !gogInstalledGame(L"Outside", install, dir / L"outside.exe", L"") &&
        !gogInstalledGame(L"Missing", install, L"missing.exe", L"") &&
        !gogInstalledGame(L"ADS", install, L"game.exe:bad.exe", L""), "GOG executable validation failed");
    if (epic.size() == 1 && gog) {
        gog->storeId = L"1234567890";
        std::vector<Game> library{epic.front()};
        library.front().name = L"Customized";
        library.front().note = L"Keep my profile";
        library.front().graphics = GameGraphicsProfile{L"model", L"GPU", {{L"chill", 1}}};
        auto moved = epic.front();
        moved.target = (install / L"moved.exe").wstring();
        const auto firstScan = mergeDiscoveredGames(library, {epic.front(), moved, *gog, *gog});
        passed &= check(firstScan.added == 1 && firstScan.relocated == 0 &&
            library.front().name == L"Customized" && library.front().note == L"Keep my profile",
            "Re-scan duplicated or replaced a saved game");
        auto movedGog = *gog;
        movedGog.target = (install / L"moved-gog.exe").wstring();
        fs::rename(gog->target, movedGog.target);
        library.back().restoreGraphicsOnExit = true;
        library.back().arguments = L"--custom";
        const auto secondScan = mergeDiscoveredGames(library, {movedGog});
        passed &= check(secondScan.relocated == 1 && secondScan.added == 0 && library.back().target == movedGog.target &&
            !library.back().restoreGraphicsOnExit && library.back().arguments == L"--custom",
            "GOG reinstall stranded or rewrote an existing profile");
        const auto file = dir / L"launchers.atdata";
        const bool saved = writeLibrary(file, library);
        const auto loaded = readLibrary(file);
        passed &= check(saved && loaded.size() == 2 && loaded[0].storeId == library[0].storeId &&
            loaded[0].graphics == library[0].graphics && loaded[1].source == GameSource::gog &&
            loaded[1].storeId == gog->storeId && loaded[1].arguments == L"--custom", "New launcher library format did not round-trip");
        library[0].restoreGraphicsOnExit = true;
        const auto gameProcess = (install / L"Game Process.exe").wstring();
        Game steam{L"Steam Test", L"1234", L"", 0, true};
        steam.restoreGraphicsOnExit = true;
        passed &= check(!writeLibrary(file, {steam}), "Steam tracking was accepted without a game executable");
        steam.trackedExecutable = gameProcess;
        const auto savedTracking = writeLibrary(file, {library[0], steam, library[1]});
        const auto loadedTracking = readLibrary(file);
        passed &= check(savedTracking && loadedTracking.size() == 3 &&
            loadedTracking[0].restoreGraphicsOnExit && loadedTracking[0].restoreExecutable() == library[0].target &&
            loadedTracking[1].restoreGraphicsOnExit && loadedTracking[1].restoreExecutable() == gameProcess &&
            loadedTracking[1].target == L"1234" && loadedTracking[2].source == GameSource::gog,
            "Steam and Epic tracking preferences did not round-trip with the original launch targets");
        library[0].trackedExecutable = gameProcess;
        const auto savedOverride = writeLibrary(file, library);
        const auto loadedOverride = readLibrary(file);
        passed &= check(savedOverride && loadedOverride.size() == 2 &&
            loadedOverride.front().restoreExecutable() == gameProcess, "Epic executable override did not round-trip");

        steam.trackedExecutable = L"relative.exe";
        passed &= check(!writeLibrary(file, {steam}), "Relative tracking executable was accepted");
        library[1].trackedExecutable = gameProcess;
        passed &= check(!writeLibrary(file, library), "GOG tracking override was accepted");
        library[1].trackedExecutable.clear();
        bool unreadable = false;
        passed &= check(writeText(file, L"\uFEFFAT-GAMES-6\n1\n1 0 \"Steam\" \"1234\" \"\" \"\" 0 1 0 \"\" C:/Games/test.exe\n") &&
            readLibrary(file, &unreadable).empty() && unreadable,
            "An unquoted tracking path was accepted from the game library");

        auto launcherPaths = library;
        launcherPaths[0].trackedExecutable = launcherPaths[0].target;
        fs::rename(epic.front().target, moved.target);
        const auto keptOverride = mergeDiscoveredGames(library, {moved});
        const auto clearedOverride = mergeDiscoveredGames(launcherPaths, {moved});
        passed &= check(keptOverride.relocated == 1 && library.front().target == moved.target &&
            !library.front().restoreGraphicsOnExit && library.front().trackedExecutable == gameProcess &&
            clearedOverride.relocated == 1 && !launcherPaths.front().restoreGraphicsOnExit &&
            launcherPaths.front().trackedExecutable.empty(), "Epic reinstall did not correctly disable and relink tracking");
        fs::remove(file);
    }
    for (const auto& entry : fs::directory_iterator(manifests)) fs::remove(entry.path());
    fs::remove(manifests);
    fs::remove(install / L"game.exe");
    fs::remove(install / L"moved.exe");
    fs::remove(install / L"gog.exe");
    fs::remove(install / L"moved-gog.exe");
    fs::remove(install);
    fs::remove(dir / L"outside.exe");
    return passed;
}

} // namespace

int main() {
    const auto scratch = at::fs::temp_directory_path() / (L"RedOverDrive-checks-" + std::to_wstring(GetCurrentProcessId()));
    if (!at::fs::create_directory(scratch)) return 2;
    const bool profiles = profileChecks(scratch);
    const bool transactions = transactionChecks();
    const bool backups = backupChecks(scratch);
    const bool displayColor = displayColorChecks();
    const bool launchers = launcherChecks(scratch) && steamLibraryChecks(scratch);
    const bool autoTuning = autoTuningChecks() && terminationChecks();
    const bool chill = chillFrameLimitChecks() && chillRangeRestoreChecks();
    for (const auto* name : {L"sample.atprofile", L"sample.atprofile.pending-1.atprofile", L"prefs", L"games",
                           L"metrics.csv", L"display.atsettings"})
        at::fs::remove(scratch / name);
    at::fs::remove(scratch);
    return profiles && transactions && backups && displayColor && launchers && autoTuning && chill ? 0 : 1;
}
