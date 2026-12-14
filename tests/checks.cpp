#include "../src/storage.h"
#include "../src/transaction.h"

#include <windows.h>

#include <fstream>
#include <iostream>

namespace {

bool check(bool expression, const char* message) {
    if (!expression) std::cerr << message << '\n';
    return expression;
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

    const auto writeText = [](const at::fs::path& target, std::wstring_view text) {
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(text.data()), static_cast<std::streamsize>(text.size() * sizeof(wchar_t)));
        return out.good();
    };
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
    passed &= check(at::gpuModel(L"PCI\\VEN_1002&DEV_747E\\6&1") == L"PCI\\VEN_1002&DEV_747E" &&
        at::gpuModel(L"other") == L"other", "GPU identity normalization failed");
    const auto success = at::applyWrites({{L"first", [&] { a = 5; return 0; }, restoreA, aOk, aRestored}}, 99);
    return check(success.applied && a == 5, "Successful write was rejected") && passed;
}

} // namespace

int main() {
    const auto scratch = at::fs::temp_directory_path() / (L"RedOverDrive-checks-" + std::to_wstring(GetCurrentProcessId()));
    if (!at::fs::create_directory(scratch)) return 2;
    const bool profiles = profileChecks(scratch);
    const bool transactions = transactionChecks();
    for (const auto* name : {L"sample.atprofile", L"sample.atprofile.pending-1.atprofile", L"prefs", L"games", L"metrics.csv"})
        at::fs::remove(scratch / name);
    at::fs::remove(scratch);
    return profiles && transactions ? 0 : 1;
}
