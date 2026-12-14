#include "../src/driver.h"
#include "../src/storage.h"

#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

namespace {
using namespace at;

const Field* findField(const Snapshot& snapshot, std::wstring_view key) {
    const auto found = std::ranges::find(snapshot.fields, key, &Field::key);
    return found == snapshot.fields.end() ? nullptr : &*found;
}

bool sameMode(const Snapshot& lhs, const Snapshot& rhs) {
    return lhs.factory == rhs.factory && lhs.currentPreset == rhs.currentPreset && lhs.automaticMode == rhs.automaticMode;
}

std::wstring identity(const Snapshot& snapshot) {
    const auto screen = std::ranges::find(snapshot.displays, snapshot.display, &Display::key);
    return screen == snapshot.displays.end() ? L"" : screen->identity;
}

bool sameValues(const Snapshot& lhs, const Snapshot& rhs) {
    if (lhs.gpu != rhs.gpu || lhs.display != rhs.display || identity(lhs) != identity(rhs) || lhs.curve != rhs.curve ||
        lhs.fields.size() != rhs.fields.size() || lhs.customResolutions != rhs.customResolutions ||
        lhs.currentResolution != rhs.currentResolution || lhs.displayGamma != rhs.displayGamma) return false;
    const auto left = std::ranges::find(lhs.displays, lhs.display, &Display::key);
    const auto right = std::ranges::find(rhs.displays, rhs.display, &Display::key);
    if (left != lhs.displays.end() && (right == rhs.displays.end() || !sameDisplayOutput(*left, *right) ||
        left->bitsPerChannel != right->bitsPerChannel || left->desktopAttached != right->desktopAttached)) return false;
    for (const auto& field : lhs.fields) {
        const auto* other = findField(rhs, field.key);
        if (!other || field.value != other->value) return false;
    }
    return true;
}

Edits begin(const Snapshot& state) {
    Edits edits;
    edits.gpu = state.gpu;
    edits.display = state.display;
    edits.displayIdentity = identity(state);
    if (const auto screen = std::ranges::find(state.displays, state.display, &Display::key); screen != state.displays.end())
        edits.displayOutput = *screen;
    edits.oldCurve = edits.curve = state.curve;
    edits.factory = state.factory;
    edits.preset = state.currentPreset;
    edits.automaticMode = state.automaticMode;
    return edits;
}

void report(const Snapshot& state) {
    std::wcout << L"Driver: " << state.status << L" ADLX " << state.version << L"\n";
    for (const auto& gpu : state.devices) std::wcout << gpu.name << L" driver " << gpu.driver << L"\n";
    const auto display = std::ranges::find(state.displays, state.display, &Display::key);
    if (display != state.displays.end()) std::wcout << L"Display: " << display->name << L"\n";
    if (state.currentResolution) {
        const auto& mode = *state.currentResolution;
        std::wcout << L"Active mode: " << mode.width << L"x" << mode.height << L" at " << mode.refresh << L" Hz\n";
    }
    if (state.customResolutionsSupported) std::wcout << L"Custom modes saved: " << state.customResolutions.size() << L"\n";
    else std::wcout << L"Custom resolutions unavailable: " << state.customResolutionUnavailable << L"\n";
    if (state.displayGamma) {
        std::wcout << L"Gamma mode: " << static_cast<int>(state.displayGamma->mode);
        if (state.displayGamma->mode == DisplayGamma::Mode::coefficient)
            for (const int value : state.displayGamma->coefficients) std::wcout << L" " << value;
        std::wcout << L"\n";
    }
    else std::wcout << L"Gamma unavailable: " << state.displayGammaUnavailable << L"\n";
    std::wcout << L"Factory: " << (state.factory ? (*state.factory ? L"yes" : L"no") : L"unknown")
               << L"; preset: " << state.currentPreset.value_or(-1) << L"; automatic mode: "
               << state.automaticMode.value_or(-1) << L"\n";
    for (const auto& field : state.fields)
        if (field.value) std::wcout << field.key << L": " << *field.value << L" [" << field.range.minimum << L", "
            << field.range.maximum << L", step " << field.range.step << (field.readOnly ? L", status only" : L"") << L"]\n";
    for (const auto& point : state.curve) std::wcout << L"Fan point: " << point.temperature << L" C, " << point.speed << L"%\n";
    std::wcout << L"Fan speed step: " << state.fanSpeed.step << L"\n";
    for (const auto& [id, name] : state.presets) std::wcout << L"Preset " << id << L": " << name << L"\n";
    std::wcout.flush();
}

bool restore(Driver& driver, const Snapshot& before, const Snapshot& after, bool presetTest) {
    if (after.gpu != before.gpu || after.display != before.display || identity(after) != identity(before)) return false;
    if (sameMode(before, after) && sameValues(before, after)) return true;

    auto edits = begin(after);
    edits.curve = before.curve;
    bool canRestore = true;
    for (const auto& field : before.fields) {
        const auto* current = findField(after, field.key);
        if (!current || field.value != current->value) {
            if (!current || !current->value || !field.value || field.readOnly || current->readOnly) canRestore = false;
            else edits.fields.push_back({field.key, *current->value, *field.value});
        }
    }
    auto restored = after;
    if (!presetTest && canRestore && (!edits.fields.empty() || edits.curve != edits.oldCurve)) {
        const auto result = driver.apply(edits);
        std::wcout << L"Inverse: " << result.message << L"\n";
        restored = driver.refresh(before.gpu, before.display);
    }
    if (restored.gpu != before.gpu || restored.display != before.display || identity(restored) != identity(before)) return false;
    if (!sameMode(before, restored) || (presetTest && !sameValues(before, restored))) {
        if (before.factory == true || (presetTest && before.currentPreset)) {
            const auto result = driver.setPreset(restored, before.factory == true ? -1 : *before.currentPreset);
            std::wcout << L"Original tuning mode: " << result.message << L"\n";
            restored = driver.refresh(before.gpu, before.display);
            // Some AMD drivers report factory mode throughout a preset change.
            if (!sameMode(before, restored) && before.currentPreset) {
                const auto second = driver.setPreset(restored, *before.currentPreset);
                std::wcout << L"Original preset: " << second.message << L"\n";
                restored = driver.refresh(before.gpu, before.display);
            }
        }
    }
    return sameMode(before, restored) && sameValues(before, restored);
}

bool backupDisplay(const fs::path& file, const Snapshot& state) {
    std::wofstream out(file);
    if (!out) return false;
    out << L"Selected display ID " << state.display << L"\n";
    auto printMode = [&](const CustomResolution& mode) {
        out << mode.width << L' ' << mode.height << L' ' << mode.refresh << L' ' << mode.scan << L' '
            << mode.standard << L' ' << mode.pixelClock;
        for (const int timing : mode.timing) out << L' ' << timing;
        out << L'\n';
    };
    if (state.currentResolution) {
        out << L"Active ";
        printMode(*state.currentResolution);
    }
    for (const auto& mode : state.customResolutions) {
        out << L"Saved ";
        printMode(mode);
    }
    if (state.displayGamma) {
        const auto& gamma = *state.displayGamma;
        out << L"Gamma " << static_cast<int>(gamma.mode) << L'\n';
        for (const int value : gamma.coefficients) out << value << L' ';
        out << L'\n';
        for (const auto value : gamma.ramp) out << value << L' ';
        out << L'\n';
    }
    out.close();
    return static_cast<bool>(out);
}

int exerciseResolution(Driver& driver, const Snapshot& before) {
    if (!before.customResolutionsSupported || !before.currentResolution || before.currentResolution->scan != 0 ||
        before.currentResolution->refresh < 60) {
        std::wcout << L"SKIP: a supported and verified progressive mode was not available.\n";
        return 3;
    }
    auto target = *before.currentResolution;
    target.refresh -= 3;
    if (std::ranges::any_of(before.customResolutions, [&](const auto& mode) { return sameResolutionMode(target, mode); })) {
        std::wcout << L"SKIP: a matching custom mode already exists.\n";
        return 3;
    }
    std::wcout << L"Registering " << target.width << L"x" << target.height << L" at " << target.refresh
               << L" Hz without selecting it in Windows.\n" << std::flush;
    const auto added = driver.createCustomResolution(before, target.width, target.height, target.refresh);
    std::wcout << L"Create: " << added.message << L"\n";
    const auto after = driver.refresh(before.gpu, before.display);
    auto saved = [&](const CustomResolution& mode) {
        return std::ranges::find(before.customResolutions, mode) != before.customResolutions.end();
    };
    const auto count = std::ranges::count_if(after.customResolutions, [&](const auto& mode) { return !saved(mode); });
    const auto match = std::ranges::find_if(after.customResolutions, [&](const auto& mode) {
        return !saved(mode) && sameActiveResolution(target, mode);
    });
    const bool safeToRemove = after.gpu == before.gpu && after.display == before.display && identity(after) == identity(before) &&
        count == 1 && match != after.customResolutions.end() && after.currentResolution == before.currentResolution &&
        std::ranges::includes(after.customResolutions, before.customResolutions);
    const bool verified = safeToRemove && sameResolutionMode(target, *match) && added.applied;
    if (safeToRemove) {
        std::wcout << L"Read-back: " << match->width << L"x" << match->height << L" at " << match->refresh
                   << L" Hz is saved. The active mode is unchanged.\n" << std::flush;
        const auto removed = driver.deleteCustomResolution(after, *match);
        std::wcout << L"Remove: " << removed.message << L"\n";
    }
    const auto restored = driver.refresh(before.gpu, before.display);
    const bool isRestored = sameValues(before, restored) && sameMode(before, restored);
    std::wcout << (isRestored ? L"Original saved modes, active mode and driver settings verified.\n" :
                                L"RESTORE COULD NOT BE VERIFIED.\n");
    return !isRestored ? 4 : !verified ? 5 : 0;
}

int exerciseGamma(Driver& driver, const Snapshot& before) {
    if (!before.displayGamma || (before.displayGamma->mode != DisplayGamma::Mode::sRGB &&
        before.displayGamma->mode != DisplayGamma::Mode::coefficient)) {
        std::wcout << L"SKIP: a verified coefficient or sRGB baseline was not available for a conservative gamma change.\n";
        return 3;
    }
    auto coefficients = before.displayGamma->mode == DisplayGamma::Mode::coefficient
        ? before.displayGamma->coefficients : std::array{31308, 12920, 55, 55, 2400};
    const int current = coefficients.back();
    if (current < 1600 || current > 2800) {
        std::wcout << L"SKIP: the original gamma is outside the adjustable range.\n";
        return 3;
    }
    const int target = current > 1609 ? current - 10 : current + 10;
    coefficients.back() = target;
    std::wcout << L"Testing gamma " << current / 1000.0 << L" -> " << target / 1000.0 << L".\n" << std::flush;
    const auto changed = driver.setDisplayGamma(before, target);
    std::wcout << L"Apply: " << changed.message << L"\n";
    const auto after = driver.refresh(before.gpu, before.display);
    const bool targetConfirmed = after.gpu == before.gpu && after.display == before.display && identity(after) == identity(before);
    const bool verified = targetConfirmed && changed.applied && after.displayGamma &&
        after.displayGamma == changed.snapshot.displayGamma && after.displayGamma->mode == DisplayGamma::Mode::coefficient &&
        after.displayGamma->coefficients == coefficients;
    if (targetConfirmed && after.displayGamma && after.displayGamma != before.displayGamma) {
        std::wcout << L"Read-back gamma mode: " << static_cast<int>(after.displayGamma->mode)
                   << L", coefficient " << after.displayGamma->coefficients.back() << L"\n" << std::flush;
        const auto undo = driver.restoreDisplayGamma(after, *before.displayGamma);
        std::wcout << L"Restore: " << undo.message << L"\n";
    }
    const auto restored = driver.refresh(before.gpu, before.display);
    const bool isRestored = sameValues(before, restored) && sameMode(before, restored);
    std::wcout << (isRestored ? L"Exact original gamma and driver settings verified.\n" : L"RESTORE COULD NOT BE VERIFIED.\n");
    return !isRestored ? 4 : !verified ? 5 : 0;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    std::error_code error;
    constexpr std::array<std::wstring_view, 13> actions{L"read", L"core-min", L"core-max", L"core-voltage",
        L"memory-max", L"fan-curve", L"fan-zero", L"power-limit", L"freesync", L"preset-quiet", L"preset-balanced",
        L"custom-resolution", L"display-gamma"};
    if (argc != 3 || !at::fs::is_directory(argv[1], error) || std::ranges::find(actions, argv[2]) == actions.end()) {
        std::wcerr << L"Usage: RedOverDriveHardwareChecks <isolated-directory> <";
        for (size_t i = 0; i < actions.size(); ++i) std::wcerr << (i ? L"|" : L"") << actions[i];
        std::wcerr << L">\n";
        return 2;
    }
    Driver driver(false, argv[1]);
    const std::wstring_view operation = argv[2];
    auto before = driver.refresh({}, {});
    for (const auto& screen : before.displays) {
        if (screen.width > 0 && screen.refresh > 0 && screen.gpu == before.gpu) {
            before = driver.refresh(before.gpu, screen.key);
            break;
        }
    }
    report(before);
    if (operation == L"read") return before.gpu.empty() ? 2 : 0;
    if (operation == L"custom-resolution" || operation == L"display-gamma") {
        const auto screen = std::ranges::find(before.displays, before.display, &Display::key);
        if (before.devices.size() != 1 || before.devices.front().name.find(L"RX 7800 XT") == std::wstring::npos ||
            screen == before.displays.end() || screen->name != L"VG27A" || !screen->canConfigure() ||
            !backupDisplay(fs::path(argv[1]) / (std::wstring(operation) + L"-original.txt"), before)) {
            std::wcout << L"SKIP: the RX 7800 XT / VG27A baseline could not be established and backed up.\n";
            return 3;
        }
        return operation == L"custom-resolution" ? exerciseResolution(driver, before) : exerciseGamma(driver, before);
    }
    if (before.devices.size() != 1 || before.devices.front().name.find(L"RX 7800 XT") == std::wstring::npos ||
        before.factory != true || before.automaticMode.value_or(0) != 0 ||
        !writeProfile(fs::path(argv[1]) / (std::wstring(operation) + L"-original.atprofile"), tuningProfile(before))) {
        std::wcout << L"SKIP: the RX 7800 XT factory baseline could not be established or backed up.\n";
        return 3;
    }
    int stableSamples = 0;
    for (int attempt = 0; attempt < 12 && stableSamples < 3; ++attempt) {
        const auto sample = driver.sample(before.gpu);
        const bool idle = sample.values[usage] && sample.values[temperature] && *sample.values[usage] <= 15 &&
                          *sample.values[temperature] <= 65;
        stableSamples = idle ? stableSamples + 1 : 0;
        if (stableSamples < 3) Sleep(400);
    }
    if (stableSamples < 3) {
        std::wcout << L"SKIP: the GPU is busy, warm, or telemetry is unavailable.\n";
        return 3;
    }
    auto edits = begin(before);
    const int preset = operation == L"preset-quiet" ? 1 : operation == L"preset-balanced" ? 2 : -1;
    const bool presetTest = preset >= 0;
    if (presetTest) {
        if (preset == before.currentPreset || std::ranges::none_of(before.presets,
            [&](const auto& entry) { return entry.first == preset; })) {
            std::wcout << L"SKIP: requested preset is unavailable or already selected.\n";
            return 3;
        }
        std::wcout << L"Applying driver preset " << preset << L".\n";
    } else if (operation == L"fan-curve") {
        bool staged = false;
        for (size_t i = 1; i + 1 < edits.curve.size(); ++i) {
            edits.curve[i].speed += before.fanSpeed.step;
            if (before.fanSpeed.step == 1 && validCurve(edits.curve, before.fanTemperature, before.fanSpeed)) {
                std::wcout << L"Fan point " << i + 1 << L": " << before.curve[i].speed << L"% -> " << edits.curve[i].speed << L"%\n";
                staged = true;
                break;
            }
            edits.curve[i].speed = before.curve[i].speed;
        }
        if (!staged) { std::wcout << L"SKIP: no interior fan point can be increased by 1%.\n"; return 3; }
    } else {
        const auto* field = findField(before, operation);
        if (!field || !field->value || field->readOnly) { std::wcout << L"SKIP: control unavailable.\n"; return 3; }
        const int from = *field->value;
        int next = from;
        if (operation == L"core-min" && field->range.step == 1) next += 1;
        else if ((operation == L"core-max" || operation == L"core-voltage" || operation == L"power-limit") &&
                 field->range.step == 1) next -= 1;
        else if (operation == L"memory-max" && field->range.step <= 2)
            next += from == field->range.minimum ? field->range.step : -field->range.step;
        else if ((operation == L"freesync" || operation == L"fan-zero") && from == 1) next = 0;
        if (next == from || !field->range.accepts(next)) { std::wcout << L"SKIP: no conservative increment.\n"; return 3; }
        edits.fields.push_back({field->key, from, next});
        std::wcout << field->key << L": " << from << L" -> " << next << L"\n";
    }
    std::wcout.flush();
    const auto result = presetTest ? driver.setPreset(before, preset) : driver.apply(edits);
    std::wcout << L"Apply: " << result.message << L"\n";
    const auto after = driver.refresh(before.gpu, before.display);
    bool verified = after.gpu == before.gpu && after.display == before.display && identity(after) == identity(before);
    if (presetTest) {
        verified &= after.currentPreset == preset;
        if (verified) report(after);
    } else if (operation == L"fan-curve") {
        verified &= after.curve == edits.curve;
    } else {
        const auto* actual = findField(after, operation);
        verified &= actual && actual->value == edits.fields.front().value;
        if (actual && actual->value) std::wcout << L"Read-back: " << *actual->value << L"\n";
    }
    const bool restored = restore(driver, before, after, presetTest);
    std::wcout << (verified ? L"Requested change verified. " : L"Requested change did not read back. ")
               << (restored ? L"Original settings and tuning mode verified.\n" : L"RESTORE COULD NOT BE VERIFIED.\n");
    return !restored ? 4 : !verified ? 5 : 0;
}
