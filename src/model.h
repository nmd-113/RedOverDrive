#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace at {

inline std::wstring_view gpuModel(std::wstring_view pnp) {
    if (pnp.starts_with(L"PCI\\")) {
        const auto instance = pnp.find(L'\\', 4);
        if (instance != pnp.npos) return pnp.substr(0, instance);
    }
    return pnp;
}

enum class Group { graphics, core, memory, fan, power, display, smart };

struct Range {
    int minimum{};
    int maximum{};
    int step{1};
    bool operator==(const Range&) const = default;

    [[nodiscard]] bool accepts(int value) const {
        return step > 0 && value >= minimum && value <= maximum &&
               (static_cast<std::int64_t>(value) - minimum) % step == 0;
    }
};

struct SettingDependency {
    std::wstring parent;
    int required{1};
    std::optional<int> alternate;

    [[nodiscard]] bool allows(std::optional<int> value) const {
        return value && (*value == required || value == alternate);
    }

    bool operator==(const SettingDependency&) const = default;
};

struct Field {
    std::wstring key, name, unit;
    Group group{};
    Range range{};
    std::optional<int> value;
    bool toggle{}, readOnly{};
    std::vector<std::wstring> options;
    std::vector<int> optionValues;
    bool systemWide{};
    SettingDependency dependency;
    bool readAfterParentChange{};

    [[nodiscard]] bool needsParent(int candidate) const {
        return !dependency.parent.empty() && (!toggle || candidate != 0);
    }

    [[nodiscard]] std::optional<size_t> optionIndex(int candidate) const {
        if (optionValues.empty()) {
            if (candidate >= 0 && static_cast<size_t>(candidate) < options.size()) return static_cast<size_t>(candidate);
        } else if (optionValues.size() == options.size()) {
            const auto found = std::ranges::find(optionValues, candidate);
            if (found != optionValues.end()) return static_cast<size_t>(found - optionValues.begin());
        }
        return std::nullopt;
    }

    [[nodiscard]] int optionValue(size_t index) const {
        return optionValues.empty() ? static_cast<int>(index) : optionValues.at(index);
    }

    [[nodiscard]] bool accepts(int candidate) const {
        return options.empty() ? range.accepts(candidate) : optionIndex(candidate).has_value();
    }

    bool operator==(const Field&) const = default;
};

struct FanPoint {
    int temperature{}, speed{};
    bool operator==(const FanPoint&) const = default;
};

inline bool validCurve(const std::vector<FanPoint>& curve, Range temperature, Range speed) {
    if (curve.empty()) return false;
    for (size_t i = 0; i < curve.size(); ++i) {
        if (!temperature.accepts(curve[i].temperature) || !speed.accepts(curve[i].speed))
            return false;
        if (i && (curve[i].temperature <= curve[i - 1].temperature || curve[i].speed < curve[i - 1].speed))
            return false;
    }
    return true;
}

struct Profile {
    std::wstring gpu;
    std::map<std::wstring, int> values;
    std::vector<FanPoint> curve;
    bool operator==(const Profile&) const = default;
};

enum class GpuKind { unknown, integrated, discrete };

struct Device {
    std::wstring key, modelKey, name, driver, software, memoryType;
    unsigned memoryMb{};
    std::wstring instance, location;
    GpuKind kind{};
    bool external{};
    std::wstring recoveryKey, legacyRecoveryKey;
};

inline std::optional<size_t> selectGpu(std::span<const Device> devices, std::wstring_view exact,
                                       std::wstring_view preferred, bool complete) {
    const auto only = [&](std::wstring_view wanted, auto field) -> std::optional<size_t> {
        const auto first = std::ranges::find(devices, wanted, field);
        if (first == devices.end() || std::ranges::find(first + 1, devices.end(), wanted, field) != devices.end()) return {};
        return static_cast<size_t>(first - devices.begin());
    };
    if (!exact.empty()) return only(exact, &Device::key);
    if (!complete) return {};
    if (!preferred.empty()) return only(preferred, &Device::instance);
    if (devices.size() == 1) return 0;
    return {};
}

enum class DisplayColorMode { unknown, sdr, hdr, wideColor, advancedColor };

inline std::wstring_view displayColorModeName(DisplayColorMode mode) {
    switch (mode) {
    case DisplayColorMode::sdr: return L"SDR";
    case DisplayColorMode::hdr: return L"HDR";
    case DisplayColorMode::wideColor: return L"Wide color gamut";
    case DisplayColorMode::advancedColor: return L"Advanced Color";
    default: return L"Unavailable";
    }
}

struct Display {
    std::wstring key, name, gpu, identity;
    std::wstring connector, pixelFormat, orientation;
    std::optional<int> bitsPerChannel;
    std::optional<bool> hdcp;
    std::optional<bool> desktopAttached;
    int width{}, height{}, desktopWidth{}, desktopHeight{};
    double refresh{};
    std::optional<bool> canChangePixelFormat;
    std::vector<std::wstring> supportedPixelFormats;
    std::optional<int> pixelFormatValue;
    std::vector<int> supportedPixelFormatValues;
    DisplayColorMode colorMode{};
    std::wstring colorTarget;
    bool active() const { return desktopAttached == true; }
    bool canConfigure() const { return active() && !identity.empty(); }
};

inline bool sameVerifiedDisplayTarget(const Display& baseline, const Display& current) {
    return baseline.canConfigure() && current.canConfigure() && !baseline.gpu.empty() &&
        baseline.key == current.key && baseline.gpu == current.gpu && baseline.identity == current.identity &&
        (baseline.colorTarget.empty() || baseline.colorTarget == current.colorTarget);
}

inline bool sameDisplayOutput(const Display& baseline, const Display& current) {
    return (baseline.pixelFormat.empty() || baseline.pixelFormat == current.pixelFormat) &&
        (!baseline.hdcp || baseline.hdcp == current.hdcp) &&
        (baseline.refresh <= 0 || std::abs(baseline.refresh - current.refresh) <= 0.05) &&
        (baseline.desktopWidth <= 0 || baseline.desktopWidth == current.desktopWidth) &&
        (baseline.desktopHeight <= 0 || baseline.desktopHeight == current.desktopHeight);
}

struct CustomResolution {
    int width{}, height{}, refresh{}, scan{}, standard{};
    long pixelClock{};
    std::array<int, 11> timing{};
    auto operator<=>(const CustomResolution&) const = default;
};

inline bool sameResolutionMode(const CustomResolution& a, const CustomResolution& b) {
    return a.width == b.width && a.height == b.height && a.refresh == b.refresh && a.scan == b.scan;
}

inline bool sameActiveResolution(const CustomResolution& a, const CustomResolution& b) {
    return a.width == b.width && a.height == b.height && a.scan == b.scan && std::abs(a.refresh - b.refresh) <= 1;
}

struct DisplayGamma {
    enum class Mode { defaultRamp, sRGB, bt709, gamma36, coefficient, reGammaRamp };
    Mode mode{};
    std::array<int, 5> coefficients{};
    std::array<std::uint16_t, 768> ramp{};
    bool operator==(const DisplayGamma&) const = default;
};

struct RsrState {
    std::optional<int> discoveryResult, supportResult, enabledResult;
    std::optional<bool> supported, enabled;
};

struct ShaderCacheState {
    std::optional<int> discoveryResult, supportResult;
    std::optional<bool> supported;
};

enum class AutoTuningMode { undervoltGpu = 1, overclockGpu, overclockVram };
inline constexpr std::array autoTuningModes{
    AutoTuningMode::undervoltGpu, AutoTuningMode::overclockGpu, AutoTuningMode::overclockVram};
inline constexpr std::array autoTuningNames{L"Undervolt GPU", L"Overclock GPU", L"Overclock VRAM"};

struct Snapshot {
    std::vector<Device> devices;
    std::vector<Display> displays;
    std::wstring gpu, display, status, version;
    std::vector<Field> fields;
    std::vector<FanPoint> curve;
    Range fanTemperature, fanSpeed;
    std::vector<std::pair<int, std::wstring>> presets;
    std::optional<int> currentPreset;
    bool presetModeKnown{};
    std::optional<int> automaticMode;
    std::optional<bool> factory;
    std::array<std::optional<bool>, autoTuningModes.size()> autoTuningSupport;
    bool tuningReadbackReady{}, autoTuningPending{}, tuningWriteBlocked{}, autoTuningResetAvailable{};
    std::optional<unsigned> systemRamMb;
    bool customResolutionsSupported{};
    std::vector<CustomResolution> customResolutions;
    std::optional<CustomResolution> currentResolution;
    std::wstring customResolutionUnavailable;
    std::optional<DisplayGamma> displayGamma;
    std::wstring displayGammaUnavailable;
    RsrState rsr;
    ShaderCacheState shaderCache;
};

// ADLX reports GPU-wide settings, not the effective limiter inside a running game.
inline std::wstring chillFrameLimitWarning(const Snapshot& snapshot) {
    const auto value = [&](std::wstring_view key) -> std::optional<int> {
        const auto field = std::ranges::find(snapshot.fields, key, &Field::key);
        return field == snapshot.fields.end() ? std::nullopt : field->value;
    };
    if (value(L"chill") != 1 || value(L"frame-limit") != 1) return {};
    const auto cap = value(L"frame-limit-fps");
    const auto low = value(L"chill-min");
    const auto high = value(L"chill-max");
    if (!cap || !low || !high)
        return L"Chill and FRTC are active; their combined limits could not be verified.";
    if (*cap <= *low && *low < *high)
        return L"FRTC (" + std::to_wstring(*cap) + L" FPS) may hold Chill at or below its minimum.";
    if (*cap < *high)
        return L"FRTC (" + std::to_wstring(*cap) + L" FPS) may prevent Chill reaching its maximum.";
    return {};
}

constexpr bool tuning(Group group) {
    return group == Group::core || group == Group::memory || group == Group::fan || group == Group::power;
}

inline Profile tuningProfile(const Snapshot& snapshot) {
    Profile result;
    for (const auto& device : snapshot.devices)
        if (device.key == snapshot.gpu) result.gpu = device.modelKey;
    for (const auto& field : snapshot.fields)
        if (tuning(field.group) && field.value && !field.readOnly) result.values.emplace(field.key, *field.value);
    result.curve = snapshot.curve;
    return result;
}

enum Metric { usage, temperature, hotspot, clock, memoryClock, boardPower, chipPower, fanRpm,
              memoryUsed, voltage, cpuUsage, systemRamUsed, fps, metricCount };
inline constexpr std::array<std::string_view, metricCount> metricColumns{"gpu_usage_pct", "gpu_temp_c", "hotspot_c",
    "gpu_clock_mhz", "vram_clock_mhz", "board_power_w", "chip_power_w", "fan_rpm", "vram_used_mb", "voltage_mv",
    "cpu_usage_pct", "system_ram_used_mb", "fps"};

struct Metrics {
    std::wstring gpu;
    std::array<std::optional<double>, metricCount> values{};
    std::uint64_t timeMs{};
};

struct Change {
    std::wstring key;
    int expected{}, value{};
};

struct Edits {
    std::wstring gpu, display, displayIdentity;
    std::vector<Change> fields;
    std::vector<FanPoint> oldCurve, curve;
    std::optional<bool> factory;
    std::optional<int> preset, automaticMode;
    bool presetModeKnown{};
    std::optional<Display> displayOutput;
};

struct Operation {
    Snapshot snapshot;
    std::wstring message;
    bool applied{};
    std::vector<Change> residualGraphics;
};

// Only retain attempted graphics writes that a fresh read confirms on the original GPU.
inline std::vector<Change> verifiedGraphicsResidual(const Snapshot& snapshot, std::wstring_view gpu,
                                                    std::span<const Change> attempted) {
    std::vector<Change> residual;
    if (gpu.empty() || snapshot.gpu != gpu) return residual;
    for (const auto& change : attempted) {
        const auto field = std::ranges::find(snapshot.fields, change.key, &Field::key);
        if (change.expected != change.value && field != snapshot.fields.end() && field->group == Group::graphics &&
            !field->readOnly && !field->systemWide && field->value == change.value && field->accepts(change.expected))
            residual.push_back(change);
    }
    return residual;
}

} // namespace at
