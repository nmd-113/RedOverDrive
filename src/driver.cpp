#include "driver.h"
#include "auto_tuning.h"
#include "adlx_lifecycle.h"
#include "display_color.h"
#include "storage.h"
#include "transaction.h"

#include <windows.h>
#include <cfgmgr32.h>
#include <ADLXVersion.h>
#include <ADLX.h>
#include <I3DSettings.h>
#include <I3DSettings2.h>
#include <I3DSettings3.h>
#include <IDesktops.h>
#include <IDisplays.h>
#include <IDisplays3.h>
#include <IDisplayGamma.h>
#include <IDisplaySettings.h>
#include <IGPUAutoTuning.h>
#include <IGPUManualFanTuning.h>
#include <IGPUManualGFXTuning.h>
#include <IGPUManualPowerTuning.h>
#include <IGPUManualVRAMTuning.h>
#include <IGPUPresetTuning.h>
#include <IGPUTuning1.h>
#include <IPerformanceMonitoring.h>
#include <ISmartAccessMemory.h>
#include <ISystem2.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>
#include <utility>

namespace at {
namespace {
using namespace adlx;

bool ok(ADLX_RESULT result) { return ADLX_SUCCEEDED(result); }
int resultCode(ADLX_RESULT result) { return ok(result) ? 0 : static_cast<int>(result); }

bool canChangeRsrConflictingSettings(const RsrState& state) {
    if (state.enabled) return !*state.enabled;
    if (state.discoveryResult == ADLX_NOT_SUPPORTED || state.supportResult == ADLX_NOT_SUPPORTED ||
        state.supported == false) return true;
    // Some Driver Only installations expose the interface but fail both RSR queries.
    return state.discoveryResult == ADLX_OK && state.supportResult == ADLX_FAIL &&
        state.enabledResult == ADLX_FAIL && !state.supported;
}

template<class T>
IADLXInterfacePtr_T<T> query(IADLXInterface* source) {
    IADLXInterfacePtr_T<T> result;
    if (source) source->QueryInterface(T::IID(), reinterpret_cast<void**>(&result));
    return result;
}

template<class O, class T, class M>
std::optional<T> read(O* object, M method) {
    T value{};
    if (object && ok(std::invoke(method, object, &value))) return value;
    return std::nullopt;
}

template<class O, class M>
std::wstring stringFrom(O* object, M method) {
    return widen(read<O, const char*>(object, method).value_or(nullptr));
}

Range rangeFrom(const ADLX_IntRange& range) {
    return {range.minValue, range.maxValue, range.step};
}

struct Binding {
    Field field;
    std::function<std::optional<int>()> get;
    std::function<ADLX_RESULT(int)> set;
    std::optional<bool> supported;
};

template<class P, class R, class G, class S>
void scalar(std::vector<Binding>& out, Field field, P object, R range, G get, S set) {
    ADLX_IntRange limits{};
    if (!object || !ok(std::invoke(range, object.GetPtr(), &limits))) {
        out.push_back({std::move(field), {}, {}});
        return;
    }
    field.range = rangeFrom(limits);
    auto readValue = [object, get]() mutable -> std::optional<int> {
        adlx_int value{};
        if (ok(std::invoke(get, object.GetPtr(), &value))) return value;
        return std::nullopt;
    };
    field.value = readValue();
    const bool validRange = field.range.step > 0 && field.range.minimum <= field.range.maximum;
    if (!validRange) field.value.reset();
    field.readOnly = field.value && !field.range.accepts(*field.value);
    std::function<ADLX_RESULT(int)> write = [object, set](int value) mutable {
        return std::invoke(set, object.GetPtr(), value);
    };
    if (field.readOnly) write = {};
    out.push_back({std::move(field), std::move(readValue), std::move(write), validRange});
}

template<class P>
void toggle(std::vector<Binding>& out, const wchar_t* key, const wchar_t* label, Group group, P object,
            ADLX_RESULT discovery = ADLX_OK) {
    Field field{key, label, L"", group, {0, 1, 1}, {}, true};
    adlx_bool supported{};
    const bool known = object && ok(object->IsSupported(&supported));
    const std::optional<bool> capability = known ? std::optional{supported} :
        discovery == ADLX_NOT_SUPPORTED ? std::optional{false} : std::nullopt;
    if (capability != true) {
        out.push_back({std::move(field), {}, {}, capability});
        return;
    }
    auto get = [object]() mutable -> std::optional<int> {
        adlx_bool enabled{};
        if (ok(object->IsEnabled(&enabled))) return enabled ? 1 : 0;
        return std::nullopt;
    };
    field.value = get();
    out.push_back({std::move(field), get, [object](int value) mutable { return object->SetEnabled(value != 0); }, capability});
}

template<class O, class E>
void enumSetting(std::vector<Binding>& out, Field field, IADLXInterfacePtr_T<O> object,
                 ADLX_RESULT (O::*get)(E*), ADLX_RESULT (O::*set)(E), std::optional<bool> supported) {
    auto readValue = [object, get, range = field.range, choices = field.optionValues]() mutable -> std::optional<int> {
        const auto value = read<O, E>(object, get);
        if (!value) return std::nullopt;
        const auto candidate = static_cast<int>(*value);
        const bool valid = choices.empty() ? range.accepts(candidate) :
            std::ranges::find(choices, candidate) != choices.end();
        return valid ? std::optional{candidate} : std::nullopt;
    };
    if (supported == true) field.value = readValue();
    field.readOnly = field.value && (field.options.size() < 2 || !field.accepts(*field.value));
    std::function<ADLX_RESULT(int)> write = [object, set](int value) mutable {
        return object ? std::invoke(set, object.GetPtr(), static_cast<E>(value)) : ADLX_NOT_SUPPORTED;
    };
    if (field.readOnly || supported != true) write = {};
    out.push_back({std::move(field), std::move(readValue), std::move(write), supported});
}

template<class O, class E>
void graphicsChoice(std::vector<Binding>& out, const wchar_t* key, const wchar_t* label, IADLXInterfacePtr_T<O> object,
                    ADLX_RESULT (O::*get)(E*), ADLX_RESULT (O::*set)(E), std::vector<std::wstring> options,
                    std::vector<int> values = {}) {
    const Range range = values.empty() ? Range{0, static_cast<int>(options.size()) - 1, 1} :
        Range{std::ranges::min(values), std::ranges::max(values), 1};
    Field field{key, label, L"", Group::graphics, range};
    field.options = std::move(options);
    field.optionValues = std::move(values);
    enumSetting(out, std::move(field), object, get, set, read<O, adlx_bool>(object, &O::IsSupported));
}

void frameGenerationRatios(std::vector<Binding>& out, IADLX3DFidelityFXFrameGenUpgradePtr upgrade,
                           std::optional<bool> supported) {
    using F = IADLX3DFidelityFXFrameGenUpgrade;
    Field field{L"fsr-frame-gen-ratio", L"FSR frame generation ratio", L"", Group::graphics,
                {FFX_FRAME_GEN_2X, FFX_FRAME_GEN_2X, 1}};
    // This SDK defines only the 2× ratio. Unknown values from newer runtimes stay unavailable.
    field.optionValues = {FFX_FRAME_GEN_2X};
    field.options = {L"2×"};
    enumSetting(out, std::move(field), upgrade, &F::GetRatio, &F::SetRatio, supported);
}

void memoryTimings(std::vector<Binding>& out, IADLXManualVRAMTuning2Ptr memory) {
    using V = IADLXManualVRAMTuning2;
    Field field{L"memory-timing", L"VRAM timing", L"", Group::memory};
    auto supported = read<V, adlx_bool>(memory, &V::IsSupportedMemoryTiming);
    IADLXMemoryTimingDescriptionListPtr timings;
    if (supported == true && ok(memory->GetSupportedMemoryTimingDescriptionList(&timings)) && timings &&
        timings->Size() <= 64) {
        constexpr std::pair<ADLX_MEMORYTIMING_DESCRIPTION, const wchar_t*> choices[]{
            {MEMORYTIMING_DEFAULT, L"Default"}, {MEMORYTIMING_FAST_TIMING, L"Fast timing"},
            {MEMORYTIMING_FAST_TIMING_LEVEL_2, L"Fast timing level 2"}, {MEMORYTIMING_AUTOMATIC, L"Automatic"},
            {MEMORYTIMING_MEMORYTIMING_LEVEL_1, L"Timing level 1"}, {MEMORYTIMING_MEMORYTIMING_LEVEL_2, L"Timing level 2"}
        };
        for (adlx_uint i = timings->Begin(); i < timings->End(); ++i) {
            IADLXMemoryTimingDescriptionPtr item;
            if (!ok(timings->At(i, &item)) || !item) continue;
            const auto code = read<IADLXMemoryTimingDescription, ADLX_MEMORYTIMING_DESCRIPTION>(
                item, &IADLXMemoryTimingDescription::GetDescription);
            if (!code) continue;
            const auto choice = std::ranges::find_if(choices, [&](const auto& entry) { return entry.first == *code; });
            if (choice == std::end(choices) || std::ranges::find(field.optionValues, *code) != field.optionValues.end()) continue;
            field.optionValues.push_back(*code);
            field.options.emplace_back(choice->second);
        }
    }
    if (supported == true && field.options.empty()) supported.reset();
    enumSetting(out, std::move(field), memory, &V::GetMemoryTimingDescription, &V::SetMemoryTimingDescription, supported);
}

void displayColorDepth(std::vector<Binding>& out, IADLXDisplayColorDepthPtr depth, Display* selected) {
    using D = IADLXDisplayColorDepth;
    Field field{L"color-depth", L"Output color depth", L"bpc", Group::display, {6, 16, 2}};
    const auto supported = read<D, adlx_bool>(depth, &D::IsSupported);
    const auto readDepth = [depth]() mutable -> std::optional<int> {
        const auto value = read<D, ADLX_COLOR_DEPTH>(depth, &D::GetValue);
        if (!value || *value < BPC_6 || *value > BPC_16) return {};
        return 6 + 2 * static_cast<int>(*value - BPC_6);
    };
    auto get = readDepth;
    field.value = get();
    if (selected) selected->bitsPerChannel = field.value;
    if (supported == true && selected && selected->canConfigure()) {
        for (int bpc = field.range.minimum; bpc <= field.range.maximum; bpc += field.range.step) {
            const auto code = static_cast<ADLX_COLOR_DEPTH>(BPC_6 + (bpc - 6) / 2);
            adlx_bool available{};
            if (ok(depth->IsSupportedColorDepth(code, &available)) && available) {
                field.optionValues.push_back(bpc);
                field.options.push_back(std::to_wstring(bpc) + L" bpc");
            }
        }
    }
    field.readOnly = field.options.size() < 2 || !field.value || !field.accepts(*field.value);
    std::function<ADLX_RESULT(int)> write;
    if (!field.readOnly) write = [depth](int bpc) mutable {
        if (bpc < 6 || bpc > 16 || bpc % 2 != 0) return ADLX_INVALID_ARGS;
        const auto code = static_cast<ADLX_COLOR_DEPTH>(BPC_6 + (bpc - 6) / 2);
        adlx_bool available{};
        const auto result = depth->IsSupportedColorDepth(code, &available);
        if (!ok(result)) return result;
        return available ? depth->SetValue(code) : ADLX_NOT_SUPPORTED;
    };
    out.push_back({std::move(field), std::move(get), std::move(write), supported});
}

CustomResolution fromDriverMode(const ADLX_CustomResolution& mode) {
    const auto& t = mode.detailedTiming;
    return {mode.resWidth, mode.resHeight, mode.refreshRate, mode.presentation, mode.timingStandard, mode.GPixelClock,
            {t.timingFlags, t.hTotal, t.vTotal, t.hDisplay, t.vDisplay, t.hFrontPorch, t.vFrontPorch,
             t.hSyncWidth, t.vSyncWidth, t.hPolarity, t.vPolarity}};
}

ADLX_CustomResolution toDriverMode(const CustomResolution& mode) {
    const auto& t = mode.timing;
    return {mode.width, mode.height, mode.refresh, static_cast<ADLX_DISPLAY_SCAN_TYPE>(mode.scan),
            static_cast<ADLX_TIMING_STANDARD>(mode.standard), mode.pixelClock,
            {t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8], t[9], t[10]}};
}

std::optional<CustomResolution> currentResolution(const IADLXDisplayCustomResolutionPtr& custom) {
    IADLXDisplayResolutionPtr mode;
    if (!custom || !ok(custom->GetCurrentAppliedResolution(&mode))) return {};
    const auto value = read<IADLXDisplayResolution, ADLX_CustomResolution>(mode, &IADLXDisplayResolution::GetValue);
    if (!value || value->resWidth <= 0 || value->resHeight <= 0 || value->refreshRate <= 0) return {};
    return fromDriverMode(*value);
}

std::optional<std::vector<CustomResolution>> resolutionList(const IADLXDisplayCustomResolutionPtr& custom,
                                                         IADLXDisplayResolutionPtr* match = nullptr,
                                                         const CustomResolution* wanted = nullptr) {
    IADLXDisplayResolutionListPtr list;
    if (!custom || !ok(custom->GetResolutionList(&list)) || !list || list->Size() > 1024) return {};
    std::vector<CustomResolution> values;
    values.reserve(list->Size());
    for (adlx_uint i = list->Begin(); i < list->End(); ++i) {
        IADLXDisplayResolutionPtr item;
        if (!ok(list->At(i, &item)) || !item) return {};
        const auto value = read<IADLXDisplayResolution, ADLX_CustomResolution>(item, &IADLXDisplayResolution::GetValue);
        if (!value || value->resWidth <= 0 || value->resHeight <= 0 || value->refreshRate <= 0) return {};
        auto entry = fromDriverMode(*value);
        if (match && wanted && entry == *wanted) {
            if (*match) return {};
            *match = item;
        }
        values.push_back(entry);
    }
    std::ranges::sort(values);
    return values;
}

// CVT reduced blanking v1 progressive timing. ADLX uses integer Hz and kHz.
std::optional<CustomResolution> customResolution(int width, int height, int refresh) {
    if (width < RESOLUTION_MIN || width > RESOLUTION_MAX || width % 8 != 0 ||
        height < RESOLUTION_MIN || height > RESOLUTION_MAX ||
        refresh < REFRESH_RATE_MIN || refresh > REFRESH_RATE_MAX) return {};
    const int vSync = width * 3 == height * 4 ? 4 : width * 9 == height * 16 ? 5 :
                      width * 10 == height * 16 ? 6 : width * 4 == height * 5 ||
                      width * 9 == height * 15 ? 7 : 10;
    const double lineUs = (1000000.0 / refresh - 460.0) / height;
    const int hTotal = width + 160;
    const int vTotal = height + std::max(3 + vSync + 6, static_cast<int>(460.0 / lineUs) + 1);
    const auto pixelClock = static_cast<long>(std::floor(hTotal * 1000.0 / lineUs / 250.0) * 250.0);
    if (pixelClock <= PIXEL_CLOCK_MIN || pixelClock > PIXEL_CLOCK_MAX) return {};
    return CustomResolution{width, height, refresh, PROGRESSIVE, CVT_RB, pixelClock,
                            {0, hTotal, vTotal, width, height, 48, 3, 32, vSync, 0, 1}};
}

AdapterLuid adapterLuid(LUID luid) { return {luid.LowPart, luid.HighPart}; }

DisplayColorMode windowsColorMode(const DISPLAYCONFIG_PATH_TARGET_INFO& target) {
    using Mode = DisplayColorMode;
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 color{};
    color.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, sizeof(color), target.adapterId, target.id};
    if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS) {
        switch (color.activeColorMode) {
        case DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR: return color.advancedColorActive ? Mode::advancedColor : Mode::sdr;
        case DISPLAYCONFIG_ADVANCED_COLOR_MODE_WCG: return Mode::wideColor;
        case DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR: return Mode::hdr;
        default: return Mode::unknown;
        }
    }
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO legacy{};
    legacy.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, sizeof(legacy), target.adapterId, target.id};
    if (DisplayConfigGetDeviceInfo(&legacy.header) != ERROR_SUCCESS) return Mode::unknown;
    return legacy.advancedColorEnabled ? Mode::advancedColor : Mode::sdr;
}

std::vector<WindowsColorTarget> windowsColorTargets() {
    UINT32 pathCount{}, modeCount{};
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    constexpr UINT32 flags = QDC_ONLY_ACTIVE_PATHS;
    LONG result = ERROR_INSUFFICIENT_BUFFER;
    for (int attempt = 0; attempt < 3 && result == ERROR_INSUFFICIENT_BUFFER; ++attempt) {
        if (GetDisplayConfigBufferSizes(flags, &pathCount, &modeCount) != ERROR_SUCCESS ||
            !pathCount || pathCount > 256 || modeCount > 1024) return {};
        paths.resize(pathCount);
        modes.resize(modeCount);
        result = QueryDisplayConfig(flags, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
    }
    if (result != ERROR_SUCCESS || !pathCount || pathCount > paths.size() || modeCount > modes.size()) return {};
    paths.resize(pathCount);

    std::vector<WindowsColorTarget> targets;
    for (const auto& path : paths) {
        const auto& source = path.sourceInfo;
        const auto& target = path.targetInfo;
        WindowsColorTarget info;
        info.adapter = adapterLuid(target.adapterId);
        info.id = target.id;
        info.independent = (path.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0 && target.targetAvailable &&
            std::ranges::count_if(paths, [&](const auto& other) {
                return (other.sourceInfo.id == source.id && adapterLuid(other.sourceInfo.adapterId) == adapterLuid(source.adapterId)) ||
                       (other.targetInfo.id == target.id && adapterLuid(other.targetInfo.adapterId) == info.adapter);
            }) == 1;
        if (source.modeInfoIdx < modeCount) {
            const auto& mode = modes[source.modeInfoIdx];
            if (mode.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE && mode.id == source.id &&
                adapterLuid(mode.adapterId) == adapterLuid(source.adapterId)) {
                const auto& desktop = mode.sourceMode;
                info.desktop = DesktopRegion{desktop.position.x, desktop.position.y, desktop.width, desktop.height};
            }
        }
        DISPLAYCONFIG_TARGET_DEVICE_NAME name{};
        name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(name), target.adapterId, target.id};
        if (DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS) {
            info.devicePath = name.monitorDevicePath;
            if (name.flags.edidIdsValid) info.model = MonitorModel{name.edidManufactureId, name.edidProductCodeId};
        }
        info.mode = windowsColorMode(target);
        targets.push_back(std::move(info));
    }
    return targets;
}

std::wstring colorTargetKey(const WindowsColorTarget& target) {
    return std::to_wstring(target.adapter.low) + L":" + std::to_wstring(target.adapter.high) +
        L":" + std::to_wstring(target.id) + L":" + target.devicePath;
}

bool stillWindowsSdr(std::wstring_view key) {
    const auto targets = windowsColorTargets();
    const auto target = std::ranges::find_if(targets, [&](const WindowsColorTarget& row) {
        return row.independent && row.desktop && !row.devicePath.empty() && colorTargetKey(row) == key;
    });
    return target != targets.end() && target->mode == DisplayColorMode::sdr &&
        findDisplayColorTarget(targets, *target->desktop, target->adapter, target->model) == &*target;
}

std::optional<DisplayGamma> readDisplayGamma(const IADLXDisplayGammaPtr& gamma) {
    using G = IADLXDisplayGamma;
    using Mode = DisplayGamma::Mode;
    if (!gamma) return {};
    const auto current = [&](auto method) { return read<G, adlx_bool>(gamma, method); };
    if (current(&G::IsCurrentDeGammaRamp) != false || current(&G::IsCurrentReGammaPQ) != false ||
        current(&G::IsCurrentReGammaPQ2084Interim) != false) return {};
    const std::pair<Mode, std::optional<bool>> modes[]{
        {Mode::sRGB, current(&G::IsCurrentReGammaSRGB)},
        {Mode::bt709, current(&G::IsCurrentReGammaBT709)},
        {Mode::gamma36, current(&G::IsCurrentReGamma36)},
        {Mode::coefficient, current(&G::IsCurrentRegammaCoefficient)},
        {Mode::reGammaRamp, current(&G::IsCurrentReGammaRamp)},
    };
    DisplayGamma value;
    bool identified = false;
    for (const auto& [mode, enabled] : modes) {
        if (!enabled) return {};
        if (!*enabled) continue;
        if (identified) return {};
        identified = true;
        value.mode = mode;
    }
    if (!identified) return {};
    if ((value.mode == Mode::sRGB && current(&G::IsSupportedReGammaSRGB) != true) ||
        (value.mode == Mode::bt709 && current(&G::IsSupportedReGammaBT709) != true) ||
        (value.mode == Mode::gamma36 && current(&G::IsSupportedReGamma36) != true)) return {};
    if (value.mode == Mode::coefficient) {
        const auto coeff = read<G, ADLX_RegammaCoeff>(gamma, &G::GetGammaCoefficient);
        if (!coeff || coeff->gamma <= 0) return {};
        value.coefficients = {coeff->coefficientA0, coeff->coefficientA1, coeff->coefficientA2, coeff->coefficientA3, coeff->gamma};
    } else if (value.mode == Mode::reGammaRamp) {
        const auto ramp = read<G, ADLX_GammaRamp>(gamma, &G::GetGammaRamp);
        if (!ramp) return {};
        std::ranges::copy(ramp->gamma, value.ramp.begin());
    }
    return value;
}

ADLX_RESULT writeDisplayGamma(const IADLXDisplayGammaPtr& gamma, const DisplayGamma& value) {
    using Mode = DisplayGamma::Mode;
    switch (value.mode) {
    case Mode::sRGB: return gamma->SetReGammaSRGB();
    case Mode::bt709: return gamma->SetReGammaBT709();
    case Mode::gamma36: return gamma->SetReGamma36();
    case Mode::coefficient: {
        const auto& c = value.coefficients;
        return gamma->SetReGammaCoefficient({c[0], c[1], c[2], c[3], c[4]});
    }
    case Mode::reGammaRamp: {
        ADLX_GammaRamp ramp{};
        std::ranges::copy(value.ramp, ramp.gamma);
        return gamma->SetReGammaRamp(ramp);
    }
    case Mode::defaultRamp: return ADLX_NOT_SUPPORTED;
    }
    return ADLX_NOT_SUPPORTED;
}

struct Preset {
    const wchar_t* name;
    ADLX_RESULT (IADLXGPUPresetTuning::*support)(adlx_bool*);
    ADLX_RESULT (IADLXGPUPresetTuning::*current)(adlx_bool*);
    ADLX_RESULT (IADLXGPUPresetTuning::*apply)();
};

constexpr Preset presets[] = {
    {L"Power Saver", &IADLXGPUPresetTuning::IsSupportedPowerSaver, &IADLXGPUPresetTuning::IsCurrentPowerSaver, &IADLXGPUPresetTuning::SetPowerSaver},
    {L"Quiet", &IADLXGPUPresetTuning::IsSupportedQuiet, &IADLXGPUPresetTuning::IsCurrentQuiet, &IADLXGPUPresetTuning::SetQuiet},
    {L"Balanced", &IADLXGPUPresetTuning::IsSupportedBalanced, &IADLXGPUPresetTuning::IsCurrentBalanced, &IADLXGPUPresetTuning::SetBalanced},
    {L"Turbo", &IADLXGPUPresetTuning::IsSupportedTurbo, &IADLXGPUPresetTuning::IsCurrentTurbo, &IADLXGPUPresetTuning::SetTurbo},
    {L"Rage", &IADLXGPUPresetTuning::IsSupportedRage, &IADLXGPUPresetTuning::IsCurrentRage, &IADLXGPUPresetTuning::SetRage},
};

std::vector<FanPoint> readCurve(IADLXManualFanTuning* fan) {
    IADLXManualFanTuningStateListPtr list;
    if (!fan || !ok(fan->GetFanTuningStates(&list)) || !list || list->Size() > 32) return {};
    std::vector<FanPoint> points;
    for (adlx_uint i = list->Begin(); i < list->End(); ++i) {
        IADLXManualFanTuningStatePtr state;
        FanPoint point;
        if (!ok(list->At(i, &state)) || !state ||
            !ok(state->GetTemperature(&point.temperature)) || !ok(state->GetFanSpeed(&point.speed))) return {};
        points.push_back(point);
    }
    return points;
}

std::optional<bool> curveMatches(IADLXManualFanTuning* fan, const std::vector<FanPoint>& points) {
    auto current = readCurve(fan);
    if (current.empty()) return std::nullopt;
    return current == points;
}

ADLX_RESULT prepareCurve(IADLXManualFanTuning* fan, const std::vector<FanPoint>& points,
                         IADLXManualFanTuningStateListPtr& list) {
    auto result = fan->GetEmptyFanTuningStates(&list);
    if (!ok(result)) return result;
    if (!list || list->Size() != points.size()) return ADLX_INVALID_ARGS;
    size_t index = 0;
    for (adlx_uint i = list->Begin(); i < list->End(); ++i, ++index) {
        IADLXManualFanTuningStatePtr state;
        if (!ok(result = list->At(i, &state))) return result;
        if (!state) return ADLX_FAIL;
        if (!ok(result = state->SetTemperature(points[index].temperature))) return result;
        if (!ok(result = state->SetFanSpeed(points[index].speed))) return result;
    }
    adlx_int invalid = -1;
    return fan->IsValidFanTuningStates(list, &invalid);
}

struct Live {
    Snapshot snapshot;
    std::vector<Binding> fields;
    std::optional<bool> enhancedSyncSupported, integerScalingSupported;
    IADLXGPUPresetTuningPtr preset;
    IADLXGPUAutoTuningPtr autoTuning;
    IADLXManualFanTuningPtr fan;
    IADLXGPUPtr gpu;
    IADLXDisplayCustomResolutionPtr customResolution;
    IADLXDisplayGammaPtr gamma;
    IADLXDisplayPixelFormatPtr pixelFormat;
    IADLX3DResetShaderCachePtr shaderCache;
};

struct GpuIdentity {
    std::wstring pnp, legacyKey, key;
};

GpuIdentity gpuIdentity(const IADLXGPUPtr& gpu, const IADLXGPU2Ptr& gpu2) {
    GpuIdentity identity;
    identity.pnp = stringFrom(gpu.GetPtr(), &IADLXGPU::PNPString);
    if (const auto id = read<IADLXGPU, adlx_int>(gpu, &IADLXGPU::UniqueId))
        identity.legacyKey = identity.pnp + L"#" + std::to_wstring(*id);
    identity.key = identity.legacyKey;
    if (const auto luid = read<IADLXGPU2, ADLX_LUID>(gpu2, &IADLXGPU2::LUID); luid && (luid->lowPart || luid->highPart)) {
        identity.key += L"@" + std::to_wstring(luid->highPart) + L":" + std::to_wstring(luid->lowPart);
    }
    return identity;
}

void identifyWindowsGpu(Device& device, std::wstring pnp) {
    if (gpuModel(pnp) == pnp || pnp.size() >= MAX_DEVICE_ID_LEN) return;
    DEVINST node{};
    if (CM_Locate_DevNodeW(&node, pnp.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return;
    wchar_t instance[MAX_DEVICE_ID_LEN]{};
    if (CM_Get_Device_IDW(node, instance, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS) device.instance = instance;

    wchar_t location[MAX_PATH]{};
    ULONG type{}, bytes = sizeof(location);
    if (CM_Get_DevNode_Registry_PropertyW(node, CM_DRP_LOCATION_INFORMATION, &type, location, &bytes, 0) == CR_SUCCESS &&
        type == REG_SZ && bytes >= sizeof(wchar_t) && bytes <= sizeof(location) && location[bytes / sizeof(wchar_t) - 1] == L'\0')
        device.location = location;
}

std::vector<std::pair<GpuIdentity, IADLXGPUPtr>> enumerateGpus(IADLXSystem* system, bool& complete) {
    std::vector<std::pair<GpuIdentity, IADLXGPUPtr>> adapters;
    IADLXGPUListPtr list;
    complete = ok(system->GetGPUs(&list)) && list;
    if (!complete) return adapters;
    for (adlx_uint i = list->Begin(); i < list->End(); ++i) {
        IADLXGPUPtr gpu;
        if (!ok(list->At(i, &gpu)) || !gpu) {
            complete = false;
            continue;
        }
        auto identity = gpuIdentity(gpu, query<IADLXGPU2>(gpu));
        if (identity.key.empty()) complete = false;
        else adapters.emplace_back(std::move(identity), std::move(gpu));
    }
    std::map<std::wstring, unsigned> counts;
    for (const auto& [identity, gpu] : adapters) ++counts[identity.key];
    if (std::erase_if(adapters, [&](const auto& entry) { return counts.at(entry.first.key) != 1; })) complete = false;
    std::ranges::sort(adapters, [](const auto& left, const auto& right) {
        return std::tie(left.first.pnp, left.first.legacyKey, left.first.key) <
            std::tie(right.first.pnp, right.first.legacyKey, right.first.key);
    });
    return adapters;
}

std::wstring displayIdentity(IADLXDisplay* display, const std::wstring& name, const std::wstring& gpu) {
    if (!display || gpu.empty()) return {};
    const auto maker = read<IADLXDisplay, adlx_uint>(display, &IADLXDisplay::ManufacturerID);
    const auto port = read<IADLXDisplay, ADLX_DISPLAY_CONNECTOR_TYPE>(display, &IADLXDisplay::ConnectorType);
    const auto edid = stringFrom(display, &IADLXDisplay::EDID);
    if (!maker || !port || (edid.empty() && name.empty())) return {};
    return gpu + L"|" + name + L"|" + std::to_wstring(*maker) + L"|" + std::to_wstring(*port) + L"|" + edid;
}

std::optional<MonitorModel> displayModel(std::wstring_view edid) {
    constexpr std::wstring_view header = L"00FFFFFFFFFFFF00";
    if (edid.size() < 256 || !std::equal(header.begin(), header.end(), edid.begin(), [](wchar_t lhs, wchar_t rhs) {
            return lhs == rhs || (lhs == L'F' && rhs == L'f');
        })) return {};
    const auto nibble = [](wchar_t c) {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'A' && c <= L'F') return c - L'A' + 10;
        if (c >= L'a' && c <= L'f') return c - L'a' + 10;
        return -1;
    };
    std::array<unsigned, 128> bytes{};
    unsigned sum{};
    for (size_t i = 0; i < bytes.size(); ++i) {
        const int hi = nibble(edid[i * 2]), lo = nibble(edid[i * 2 + 1]);
        if (hi < 0 || lo < 0) return {};
        bytes[i] = static_cast<unsigned>(hi * 16 + lo);
        sum += bytes[i];
    }
    if (sum % 256 != 0) return {};
    // DisplayConfig returns both identifiers in the byte order of the EDID buffer on Windows.
    return MonitorModel{static_cast<std::uint16_t>(bytes[8] | (bytes[9] << 8)),
                        static_cast<std::uint16_t>(bytes[10] | (bytes[11] << 8))};
}

const wchar_t* connectorName(ADLX_DISPLAY_CONNECTOR_TYPE type) {
    switch (type) {
    case DISPLAY_CONTYPE_HDMI_TYPE_A:
    case DISPLAY_CONTYPE_HDMI_TYPE_B: return L"HDMI";
    case DISPLAY_CONTYPE_DISPLAYPORT: return L"DisplayPort";
    case DISPLAY_CONTYPE_EDP: return L"Embedded DisplayPort";
    case DISPLAY_CONTYPE_USB_TYPE_C: return L"USB-C";
    case DISPLAY_CONTYPE_DVI_D: return L"DVI-D";
    case DISPLAY_CONTYPE_DVI_I: return L"DVI-I";
    case DISPLAY_CONTYPE_VGA: return L"VGA";
    case DISPLAY_CONTYPE_WIRELESSDISPLAY: return L"Wireless";
    default: return L"";
    }
}

bool sameTarget(const Snapshot& snapshot, const Edits& edits, bool displayChanged) {
    if (snapshot.gpu != edits.gpu) return false;
    if (!displayChanged) return true;
    const auto found = std::ranges::find(snapshot.displays, edits.display, &Display::key);
    return snapshot.display == edits.display && !edits.displayIdentity.empty() &&
        found != snapshot.displays.end() && edits.displayOutput &&
        found->identity == edits.displayIdentity && sameVerifiedDisplayTarget(*edits.displayOutput, *found);
}

const Display* selectedDisplay(const Snapshot& snapshot) {
    const auto found = std::ranges::find(snapshot.displays, snapshot.display, &Display::key);
    return found == snapshot.displays.end() ? nullptr : &*found;
}

bool sameDisplayTarget(const Snapshot& baseline, const Snapshot& current) {
    const auto* expected = selectedDisplay(baseline);
    const auto* found = selectedDisplay(current);
    return expected && found && expected->canConfigure() && found->canConfigure() &&
        expected->key == found->key && expected->gpu == found->gpu &&
        expected->identity == found->identity && baseline.gpu == current.gpu;
}

bool sameActiveSignal(const Snapshot& baseline, const Snapshot& current) {
    if (!sameDisplayTarget(baseline, current)) return false;
    const auto& expected = *selectedDisplay(baseline);
    const auto& found = *selectedDisplay(current);
    return sameDisplayOutput(expected, found) && expected.bitsPerChannel == found.bitsPerChannel &&
        (!baseline.currentResolution || baseline.currentResolution == current.currentResolution);
}

bool sameGammaSignal(const Snapshot& baseline, const Snapshot& current) {
    if (!sameActiveSignal(baseline, current)) return false;
    const auto& expected = *selectedDisplay(baseline);
    const auto& found = *selectedDisplay(current);
    return expected.colorMode == DisplayColorMode::sdr && found.colorMode == DisplayColorMode::sdr &&
        !expected.colorTarget.empty() && expected.colorTarget == found.colorTarget;
}

ADLX_RESULT createResolution(const IADLXDisplayCustomResolutionPtr& custom, const CustomResolution& mode) {
    IADLXDisplayResolutionPtr entry;
    auto result = custom->GetCurrentAppliedResolution(&entry);
    if (!ok(result)) return result;
    if (!entry) return ADLX_FAIL;
    result = entry->SetValue(toDriverMode(mode));
    if (!ok(result)) return result;
    return custom->CreateNewResolution(entry);
}

std::optional<CustomResolution> addedResolution(const std::vector<CustomResolution>& before,
                                               const std::vector<CustomResolution>& after) {
    if (after.size() != before.size() + 1) return {};
    const auto extra = std::ranges::mismatch(before, after);
    if (extra.in2 == after.end() || !std::ranges::equal(extra.in1, before.end(), extra.in2 + 1, after.end()))
        return {};
    return *extra.in2;
}

fs::path savePendingRecovery(const fs::path& target, const Profile& profile) {
    if (target.empty() || profile.gpu.empty()) return {};
    const fs::path pending = target.native() + L".pending-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                             std::to_wstring(GetTickCount64()) + L".atprofile";
    return writeProfile(pending, profile) ? pending : fs::path{};
}

class SettingsListener final : public IADLX3DSettingsChangedListener, public IADLXGPUTuningChangedListener,
                               public IADLXDisplaySettingsChangedListener {
public:
    explicit SettingsListener(std::function<void()> notify) : notify_(std::move(notify)) {}

    void disconnect() {
        std::scoped_lock lock(mutex_);
        notify_ = {};
    }

    adlx_bool ADLX_STD_CALL On3DSettingsChanged(IADLX3DSettingsChangedEvent*) override { return changed(); }
    adlx_bool ADLX_STD_CALL OnGPUTuningChanged(IADLXGPUTuningChangedEvent*) override { return changed(); }
    adlx_bool ADLX_STD_CALL OnDisplaySettingsChanged(IADLXDisplaySettingsChangedEvent*) override { return changed(); }

private:
    adlx_bool changed() {
        std::scoped_lock lock(mutex_);
        if (notify_) notify_();
        return true;
    }

    std::mutex mutex_;
    std::function<void()> notify_;
};

class AutoTuningListener final : public IADLXGPUAutoTuningCompleteListener {
public:
    AutoTuningCompletion completion;

    adlx_bool ADLX_STD_CALL OnGPUAutoTuningComplete(IADLXGPUAutoTuningCompleteEvent* event) override {
        if (event) completion.record({event->IsUndervoltGPUCompleted(), event->IsOverclockGPUCompleted(),
                                      event->IsOverclockVRAMCompleted()});
        return true;
    }
};

} // namespace

class Driver::Impl {
public:
    Impl(bool disabled, fs::path data, std::function<void()> settingsChanged)
        : disabled_(disabled), data_(std::move(data)), settingsChanged_(std::move(settingsChanged)) {}
    ~Impl() { close(); }
    Live inspect(const std::wstring& gpuKey, const std::wstring& displayKey, bool reconnect = false,
                 const std::wstring& preferredInstance = {}, bool reconcile = true);
    void setTelemetryTracking(bool enabled);
    Metrics sample(const std::wstring& gpu);
    Operation apply(const Edits& edits);
    Operation resetShaderCache(const std::wstring& gpu, const std::wstring& display);
    Operation setPreset(const Snapshot& expected, int preset);
    Operation startAutoTuning(const Snapshot& expected, AutoTuningMode mode);
    Operation restoreAutoTuning(const Snapshot& expected, const Snapshot& factory);
    Operation changeCustomResolution(const Snapshot& expected, const CustomResolution& mode, bool add);
    Operation changeDisplayGamma(const Snapshot& expected, const DisplayGamma& desired);
    Operation previewPixelFormat(const Snapshot& expected, int format, const std::function<bool()>& confirm);

private:
    void open();
    ADLX_RESULT close(bool preserveFactoryBaselines = false);
    void inspectTuning(Live& live);
    void inspectGraphics(Live& live);
    void inspectDisplays(Live& live, const std::wstring& key);
    void reconcileAutoTuning(Live& live);
    Operation resetPendingAutoTuning(const Snapshot& expected);
    bool disabled_{}, tried_{}, retry_{}, trackTelemetry_{}, trackingTelemetry_{};
    fs::path data_;
    HMODULE library_{};
    AdlxTerminationState terminationState_;
    IADLXSystem* system_{};
    ADLXTerminate_Fn terminate_{};
    IADLXGPUTuningServicesPtr tuning_;
    // ADLX does not expose a way to detach an Auto Tuning completion listener.
    std::vector<std::unique_ptr<AutoTuningListener>> autoListeners_;
    struct AutoTuningRun {
        Snapshot baseline;
        size_t index{};
        AutoTuningListener* listener{};
        fs::path pending, recovery;
        bool accepted{}, modeObserved{}, resetRequested{}, resetAccepted{};
    };
    std::optional<AutoTuningRun> autoRun_;
    struct AutoTuningRestore { Snapshot factory, completed; };
    std::map<std::wstring, AutoTuningRestore> autoFactoryBaselines_;
    IADLX3DSettingsServicesPtr graphics_;
    std::function<void()> settingsChanged_;
    std::unique_ptr<SettingsListener> settingsListener_;
    IADLX3DSettingsChangedHandlingPtr graphicsEvents_;
    IADLXGPUTuningChangedHandlingPtr tuningEvents_;
    IADLXDisplayServicesPtr displays_;
    IADLXDisplayChangedHandlingPtr displayEvents_;
    IADLXDesktopServicesPtr desktops_;
    IADLXPerformanceMonitoringServicesPtr perf_;
    IADLXGPUMetricsSupportPtr metricSupport_;
    IADLXGPUPtr metricGpu_;
    std::wstring metricKey_, version_, error_;
    unsigned sampleFailures_{};
};

void Driver::Impl::open() {
    if (tried_ || !terminationState_.canOpen()) return;
    tried_ = true;
    if (disabled_) {
        error_ = L"AMD driver access disabled for this session.";
        return;
    }
    library_ = LoadLibraryExW(L"amdadlx64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library_) {
        error_ = L"The AMD ADLX driver library is unavailable.";
        return;
    }
#pragma warning(suppress: 4191)
    const auto init = reinterpret_cast<ADLXInitialize_Fn>(GetProcAddress(library_, ADLX_INIT_FUNCTION_NAME));
#pragma warning(suppress: 4191)
    const auto queryVersion = reinterpret_cast<ADLXQueryFullVersion_Fn>(GetProcAddress(library_, ADLX_QUERY_FULL_VERSION_FUNCTION_NAME));
#pragma warning(suppress: 4191)
    terminate_ = reinterpret_cast<ADLXTerminate_Fn>(GetProcAddress(library_, ADLX_TERMINATE_FUNCTION_NAME));
    adlx_uint64 runtime{};
    if (!init || !queryVersion || !terminate_ || !ok(queryVersion(&runtime)) || !runtime) {
        error_ = L"The AMD driver does not expose a compatible ADLX interface.";
        return;
    }
    const auto result = init(std::min(runtime, static_cast<adlx_uint64>(ADLX_FULL_VERSION)), &system_);
    if (!ok(result) || !system_) {
        system_ = nullptr;
        error_ = L"ADLX initialization failed (code " + std::to_wstring(result) + L").";
        return;
    }
    version_ = std::to_wstring((runtime >> 48) & 0xFFFF) + L"." +
               std::to_wstring((runtime >> 32) & 0xFFFF) + L"." +
               std::to_wstring((runtime >> 16) & 0xFFFF) + L"." + std::to_wstring(runtime & 0xFFFF);
    system_->GetGPUTuningServices(&tuning_);
    system_->Get3DSettingsServices(&graphics_);
    system_->GetDisplaysServices(&displays_);
    system_->GetDesktopsServices(&desktops_);
    system_->GetPerformanceMonitoringServices(&perf_);
    if (settingsChanged_) {
        settingsListener_ = std::make_unique<SettingsListener>(settingsChanged_);
        if (!graphics_ || !ok(graphics_->Get3DSettingsChangedHandling(&graphicsEvents_)) || !graphicsEvents_ ||
            graphicsEvents_->Add3DSettingsEventListener(settingsListener_.get()) != ADLX_OK) graphicsEvents_.Release();
        if (!tuning_ || !ok(tuning_->GetGPUTuningChangedHandling(&tuningEvents_)) || !tuningEvents_ ||
            tuningEvents_->AddGPUTuningEventListener(settingsListener_.get()) != ADLX_OK) tuningEvents_.Release();
        if (!displays_ || !ok(displays_->GetDisplayChangedHandling(&displayEvents_)) || !displayEvents_ ||
            displayEvents_->AddDisplaySettingsEventListener(settingsListener_.get()) != ADLX_OK) displayEvents_.Release();
    }
    if (trackTelemetry_) setTelemetryTracking(true);
}

void Driver::Impl::setTelemetryTracking(bool enabled) {
    trackTelemetry_ = enabled;
    if (!perf_ || enabled == trackingTelemetry_) return;
    const auto result = enabled ? perf_->StartPerformanceMetricsTracking() : perf_->StopPerformanceMetricsTracking();
    if (result == ADLX_OK) trackingTelemetry_ = enabled;
}

ADLX_RESULT Driver::Impl::close(bool preserveFactoryBaselines) {
    if (const auto failed = terminationState_.failure()) return *failed;
    if (settingsListener_) settingsListener_->disconnect();
    if (graphicsEvents_) graphicsEvents_->Remove3DSettingsEventListener(settingsListener_.get());
    if (tuningEvents_) tuningEvents_->RemoveGPUTuningEventListener(settingsListener_.get());
    if (displayEvents_) displayEvents_->RemoveDisplaySettingsEventListener(settingsListener_.get());
    graphicsEvents_.Release();
    tuningEvents_.Release();
    displayEvents_.Release();
    metricSupport_.Release();
    metricGpu_.Release();
    metricKey_.clear();
    sampleFailures_ = 0;
    if (trackingTelemetry_ && perf_) perf_->StopPerformanceMetricsTracking();
    trackingTelemetry_ = false;
    perf_.Release();
    displays_.Release();
    desktops_.Release();
    graphics_.Release();
    tuning_.Release();
    const auto terminated = system_ && terminate_ ? terminate_() : ADLX_OK;
    system_ = nullptr;
    terminate_ = nullptr;
    terminationState_.finish(terminated, [this] {
        if (library_) FreeLibrary(library_);
    }, [this] {
        // Termination was not confirmed. The runtime may still own callbacks, even when detach succeeded.
        // Leave the DLL loaded and the disconnected listeners alive until process exit.
        settingsListener_.release();
        for (auto& listener : autoListeners_) listener.release();
        settingsChanged_ = {};
    });
    settingsListener_.reset();
    autoListeners_.clear();
    autoRun_.reset();
    if (!preserveFactoryBaselines) autoFactoryBaselines_.clear();
    library_ = nullptr;
    tried_ = retry_ = false;
    version_.clear();
    error_.clear();
    if (terminationState_.failure()) error_ = L"AMD driver termination failed (ADLX " +
        std::to_wstring(terminated) + L"). Close and reopen RedOverDrive to reconnect.";
    return terminated;
}

Live Driver::Impl::inspect(const std::wstring& gpuKey, const std::wstring& displayKey, bool reconnect,
                           const std::wstring& preferredInstance, bool reconcile) {
    if (reconnect && !autoRun_ && (!system_ || retry_ || !perf_ || !displays_ || !desktops_ || !tuning_ || !graphics_)) close();
    if (reconnect) {
        metricSupport_.Release();
        metricGpu_.Release();
        metricKey_.clear();
        sampleFailures_ = 0;
    }
    open();
    Live live;
    auto& snapshot = live.snapshot;
    snapshot.version = version_;
    if (!system_) {
        snapshot.status = error_;
        return live;
    }
    bool complete{};
    auto adapters = enumerateGpus(system_, complete);
    for (auto& [identity, device] : adapters) {
        Device info;
        info.key = identity.key;
        info.modelKey = gpuModel(identity.pnp);
        info.name = stringFrom(device.GetPtr(), &IADLXGPU::Name);
        info.memoryType = stringFrom(device.GetPtr(), &IADLXGPU::VRAMType);
        info.memoryMb = read<IADLXGPU, adlx_uint>(device, &IADLXGPU::TotalVRAM).value_or(0);
        if (const auto type = read<IADLXGPU, ADLX_GPU_TYPE>(device, &IADLXGPU::Type)) {
            if (*type == GPUTYPE_INTEGRATED) info.kind = GpuKind::integrated;
            if (*type == GPUTYPE_DISCRETE) info.kind = GpuKind::discrete;
        }
        info.external = read<IADLXGPU, adlx_bool>(device, &IADLXGPU::IsExternal).value_or(false);
        if (auto gpu2 = query<IADLXGPU2>(device); gpu2) {
            info.driver = stringFrom(gpu2.GetPtr(), &IADLXGPU2::AMDWindowsDriverVersion);
            info.software = stringFrom(gpu2.GetPtr(), &IADLXGPU2::AMDSoftwareVersion);
        }
        identifyWindowsGpu(info, identity.pnp);
        snapshot.devices.push_back(std::move(info));
    }
    if (complete) for (size_t i = 0; i < adapters.size(); ++i) {
        auto& device = snapshot.devices[i];
        const auto& legacy = adapters[i].first.legacyKey;
        if (!legacy.empty() && std::ranges::count_if(adapters, [&](const auto& entry) { return entry.first.legacyKey == legacy; }) == 1)
            device.legacyRecoveryKey = legacy;
        if (!device.instance.empty() && std::ranges::count(snapshot.devices, device.instance, &Device::instance) == 1)
            device.recoveryKey = L"instance:" + device.instance;
        else device.recoveryKey = device.legacyRecoveryKey;
    }
    if (const auto selected = selectGpu(snapshot.devices, gpuKey, preferredInstance, complete)) {
        live.gpu = adapters[*selected].second;
        snapshot.gpu = snapshot.devices[*selected].key;
    }
    if (!complete && adapters.empty()) retry_ = true;
    snapshot.systemRamMb = read<IADLXSystem, adlx_uint>(system_, &IADLXSystem::TotalSystemRAM);
    inspectDisplays(live, displayKey);
    if (live.gpu) {
        inspectGraphics(live);
        inspectTuning(live);
        snapshot.status = L"AMD driver connected";
    } else if (!gpuKey.empty() || !preferredInstance.empty()) snapshot.status = L"Selected GPU unavailable. Choose an available GPU.";
    else if (!snapshot.devices.empty()) snapshot.status = L"Select the GPU you want RedOverDrive to control.";
    else if (!complete) snapshot.status = L"AMD GPU identities could not be verified.";
    else snapshot.status = L"No compatible AMD GPU detected.";
    struct DependencyEntry {
        std::wstring_view key;
        const wchar_t* parent;
        int required{1};
        std::optional<int> alternate;
    };
    constexpr DependencyEntry dependencies[]{
        {L"boost-resolution", L"boost"}, {L"chill-min", L"chill"}, {L"chill-max", L"chill"},
        {L"sharpness", L"sharpening"}, {L"sharpen-desktop", L"sharpening"}, {L"frame-limit-fps", L"frame-limit"},
        {L"scaling-mode", L"gpu-scaling"}, {L"integer-scaling", L"gpu-scaling"},
        {L"afmf-algorithm", L"afmf"}, {L"afmf-search", L"afmf"}, {L"afmf-performance", L"afmf"},
        {L"afmf-fast-motion", L"afmf"}, {L"fsr-frame-gen-ratio", L"fsr-frame-gen"},
        {L"morphological-aa", L"aa-mode", AA_MODE_ENHANCE_APP_SETTINGS, AA_MODE_OVERRIDE_APP_SETTINGS},
        {L"aa-level", L"aa-mode", AA_MODE_OVERRIDE_APP_SETTINGS}, {L"anisotropic-level", L"anisotropic-filter"},
        {L"tessellation-level", L"tessellation-mode", T_MODE_OVERRIDE_APP_SETTINGS},
        {L"enhanced-sync", L"vsync", WFVR_ALWAYS_OFF},
    };
    for (auto& binding : live.fields) {
        const auto dependency = std::ranges::find(dependencies, binding.field.key, &DependencyEntry::key);
        if (dependency != std::end(dependencies)) {
            binding.field.dependency = {dependency->parent, dependency->required, dependency->alternate};
            const auto parent = std::ranges::find_if(live.fields, [&](const Binding& candidate) {
                return candidate.field.key == dependency->parent;
            });
            binding.field.readAfterParentChange = !binding.field.value && parent != live.fields.end() && parent->field.value &&
                !binding.field.dependency.allows(parent->field.value) &&
                (binding.supported == true || binding.field.key == L"integer-scaling");
        }
        snapshot.fields.push_back(binding.field);
    }
    if (reconcile) reconcileAutoTuning(live);
    return live;
}

void Driver::Impl::inspectGraphics(Live& live) {
    auto gpu = live.gpu.GetPtr();
    IADLX3DAntiLagPtr antiLag;
    IADLX3DChillPtr chill;
    IADLX3DBoostPtr boost;
    IADLX3DEnhancedSyncPtr sync;
    IADLX3DImageSharpeningPtr sharpening;
    IADLX3DFrameRateTargetControlPtr frameLimit;
    IADLX3DRadeonSuperResolutionPtr rsr;
    IADLX3DWaitForVerticalRefreshPtr vsync;
    IADLX3DAntiAliasingPtr antiAliasing;
    IADLX3DMorphologicalAntiAliasingPtr morphological;
    IADLX3DAnisotropicFilteringPtr anisotropic;
    IADLX3DTessellationPtr tessellation;
    IADLX3DImageSharpenDesktopPtr sharpenDesktop;
    IADLX3DAMDFluidMotionFramesPtr frameGeneration;
    IADLX3DFidelityFXSuperResolutionPtr fsr;
    IADLX3DFidelityFXFrameGenUpgradePtr fsrFrameGen;
    ADLX_RESULT antiLagResult = ADLX_FAIL, chillResult = ADLX_FAIL, boostResult = ADLX_FAIL;
    ADLX_RESULT afmfResult = ADLX_NOT_SUPPORTED, fsrResult = ADLX_NOT_SUPPORTED, fsrFrameGenResult = ADLX_NOT_SUPPORTED;
    if (graphics_) {
        auto& state = live.snapshot.shaderCache;
        state.discoveryResult = graphics_->GetResetShaderCache(gpu, &live.shaderCache);
        if (state.discoveryResult == ADLX_OK && live.shaderCache) {
            adlx_bool supported{};
            state.supportResult = live.shaderCache->IsSupported(&supported);
            if (state.supportResult == ADLX_OK) state.supported = supported;
        }
        antiLagResult = graphics_->GetAntiLag(gpu, &antiLag);
        chillResult = graphics_->GetChill(gpu, &chill);
        boostResult = graphics_->GetBoost(gpu, &boost);
        graphics_->GetEnhancedSync(gpu, &sync);
        graphics_->GetImageSharpening(gpu, &sharpening);
        graphics_->GetFrameRateTargetControl(gpu, &frameLimit);
        live.snapshot.rsr.discoveryResult = graphics_->GetRadeonSuperResolution(&rsr);
        graphics_->GetWaitForVerticalRefresh(gpu, &vsync);
        graphics_->GetAntiAliasing(gpu, &antiAliasing);
        graphics_->GetMorphologicalAntiAliasing(gpu, &morphological);
        graphics_->GetAnisotropicFiltering(gpu, &anisotropic);
        graphics_->GetTessellation(gpu, &tessellation);
        if (auto v1 = query<IADLX3DSettingsServices1>(graphics_); v1) afmfResult = v1->GetAMDFluidMotionFrames(&frameGeneration);
        if (auto v2 = query<IADLX3DSettingsServices2>(graphics_); v2) v2->GetImageSharpenDesktop(gpu, &sharpenDesktop);
        if (auto v3 = query<IADLX3DSettingsServices3>(graphics_); v3) {
            fsrResult = v3->GetFidelityFXSuperResolution(gpu, &fsr);
            fsrFrameGenResult = v3->GetFidelityFXFrameGenUpgrade(gpu, &fsrFrameGen);
        }
    }
    toggle(live.fields, L"anti-lag", L"Radeon Anti-Lag", Group::graphics, antiLag, antiLagResult);
    toggle(live.fields, L"boost", L"Radeon Boost", Group::graphics, boost, boostResult);
    using B = IADLX3DBoost;
    if (!live.fields.back().field.value) boost.Release();
    scalar(live.fields, {L"boost-resolution", L"Boost minimum resolution", L"%", Group::graphics},
        boost, &B::GetResolutionRange, &B::GetResolution, &B::SetResolution);
    toggle(live.fields, L"chill", L"Radeon Chill", Group::graphics, chill, chillResult);
    using C = IADLX3DChill;
    if (!live.fields.back().field.value) chill.Release();
    scalar(live.fields, {L"chill-min", L"Chill minimum frame rate", L"FPS", Group::graphics},
        chill, &C::GetFPSRange, &C::GetMinFPS, &C::SetMinFPS);
    scalar(live.fields, {L"chill-max", L"Chill maximum frame rate", L"FPS", Group::graphics},
        chill, &C::GetFPSRange, &C::GetMaxFPS, &C::SetMaxFPS);
    toggle(live.fields, L"sharpening", L"Radeon Image Sharpening", Group::graphics, sharpening);
    using S = IADLX3DImageSharpening;
    if (!live.fields.back().field.value) sharpening.Release();
    scalar(live.fields, {L"sharpness", L"Image sharpening strength", L"%", Group::graphics},
        sharpening, &S::GetSharpnessRange, &S::GetSharpness, &S::SetSharpness);
    toggle(live.fields, L"enhanced-sync", L"Enhanced Sync", Group::graphics, sync);
    live.enhancedSyncSupported = read<IADLX3DEnhancedSync, adlx_bool>(sync, &IADLX3DEnhancedSync::IsSupported);
    const auto enhancedIndex = live.fields.size() - 1;
    Field vertical{L"vsync", L"Wait for vertical refresh", L"", Group::graphics, {0, 3, 1}};
    vertical.options = {L"Always off", L"Off unless app specifies", L"On unless app specifies", L"Always on"};
    using VSync = IADLX3DWaitForVerticalRefresh;
    auto getVSync = [vsync]() mutable -> std::optional<int> {
        const auto mode = read<VSync, ADLX_WAIT_FOR_VERTICAL_REFRESH_MODE>(vsync, &VSync::GetMode);
        if (mode && static_cast<int>(*mode) >= 0 && static_cast<int>(*mode) <= 3) return static_cast<int>(*mode);
        return std::nullopt;
    };
    if (read<VSync, adlx_bool>(vsync, &VSync::IsSupported).value_or(false)) vertical.value = getVSync();
    if (!vertical.value) {
        live.fields[enhancedIndex].field.readOnly = true;
        live.fields[enhancedIndex].set = {};
    }
    live.fields.push_back({std::move(vertical), getVSync, [vsync](int value) mutable {
        return vsync ? vsync->SetMode(static_cast<ADLX_WAIT_FOR_VERTICAL_REFRESH_MODE>(value)) : ADLX_NOT_SUPPORTED;
    }});
    toggle(live.fields, L"frame-limit", L"Frame Rate Target Control", Group::graphics, frameLimit);
    using F = IADLX3DFrameRateTargetControl;
    if (!live.fields.back().field.value) frameLimit.Release();
    scalar(live.fields, {L"frame-limit-fps", L"Target frame rate", L"FPS", Group::graphics},
        frameLimit, &F::GetFPSRange, &F::GetFPS, &F::SetFPS);
    auto& rsrState = live.snapshot.rsr;
    Field rsrField{L"rsr", L"Radeon Super Resolution (system-wide)", L"", Group::graphics, {0, 1, 1}, {}, true, true};
    rsrField.systemWide = true;
    if (rsr && rsrState.discoveryResult && ok(static_cast<ADLX_RESULT>(*rsrState.discoveryResult))) {
        adlx_bool supported{}, enabled{};
        const auto supportResult = rsr->IsSupported(&supported);
        const auto enabledResult = rsr->IsEnabled(&enabled);
        rsrState.supportResult = supportResult;
        rsrState.enabledResult = enabledResult;
        if (ok(supportResult)) rsrState.supported = supported;
        if (ok(enabledResult)) {
            rsrState.enabled = enabled;
            if (enabled || rsrState.supported != false) rsrField.value = enabled ? 1 : 0;
        }
    }
    live.fields.push_back({std::move(rsrField), [rsr]() -> std::optional<int> {
        const auto enabled = read<IADLX3DRadeonSuperResolution, adlx_bool>(rsr, &IADLX3DRadeonSuperResolution::IsEnabled);
        return enabled ? std::optional<int>(*enabled ? 1 : 0) : std::nullopt;
    }, {}, rsrState.supported});
    using AA = IADLX3DAntiAliasing;
    graphicsChoice(live.fields, L"aa-mode", L"Anti-aliasing mode", antiAliasing, &AA::GetMode, &AA::SetMode,
        {L"Use application settings", L"Enhance application settings", L"Override application settings"});
    graphicsChoice(live.fields, L"aa-level", L"Anti-aliasing level", antiAliasing, &AA::GetLevel, &AA::SetLevel,
        {L"2×", L"2×EQ", L"4×", L"4×EQ", L"8×", L"8×EQ"},
        {AA_LEVEL_2X, AA_LEVEL_2XEQ, AA_LEVEL_4X, AA_LEVEL_4XEQ, AA_LEVEL_8X, AA_LEVEL_8XEQ});
    graphicsChoice(live.fields, L"aa-method", L"Anti-aliasing method", antiAliasing, &AA::GetMethod, &AA::SetMethod,
        {L"Multisampling", L"Adaptive multisampling", L"Supersampling"});
    toggle(live.fields, L"morphological-aa", L"Morphological anti-aliasing", Group::graphics, morphological);
    toggle(live.fields, L"anisotropic-filter", L"Anisotropic filtering", Group::graphics, anisotropic);
    using AF = IADLX3DAnisotropicFiltering;
    graphicsChoice(live.fields, L"anisotropic-level", L"Anisotropic filtering level", anisotropic, &AF::GetLevel, &AF::SetLevel,
        {L"2×", L"4×", L"8×", L"16×"}, {AF_LEVEL_X2, AF_LEVEL_X4, AF_LEVEL_X8, AF_LEVEL_X16});
    using T = IADLX3DTessellation;
    graphicsChoice(live.fields, L"tessellation-mode", L"Tessellation mode", tessellation, &T::GetMode, &T::SetMode,
        {L"AMD optimized", L"Use application settings", L"Override application settings"});
    graphicsChoice(live.fields, L"tessellation-level", L"Maximum tessellation level", tessellation, &T::GetLevel, &T::SetLevel,
        {L"Off", L"2×", L"4×", L"6×", L"8×", L"16×", L"32×", L"64×"},
        {T_LEVEL_OFF, T_LEVEL_2X, T_LEVEL_4X, T_LEVEL_6X, T_LEVEL_8X, T_LEVEL_16X, T_LEVEL_32X, T_LEVEL_64X});
    toggle(live.fields, L"sharpen-desktop", L"Sharpen Desktop", Group::graphics, sharpenDesktop);
    toggle(live.fields, L"afmf", L"AMD Fluid Motion Frames (system-wide)", Group::graphics, frameGeneration, afmfResult);
    live.fields.back().field.systemWide = true;
    const auto afmfSupported = live.fields.back().supported;
    using A = IADLX3DAMDFluidMotionFrames1;
    const auto afmfAdvanced = query<A>(frameGeneration);
    const auto afmfSetting = [&](const wchar_t* key, const wchar_t* name, auto get, auto set, std::vector<std::wstring> options,
                                 std::optional<bool> supported) {
        Field field{key, name, L"", Group::graphics, {0, static_cast<int>(options.size()) - 1, 1}};
        field.options = std::move(options);
        field.systemWide = true;
        enumSetting(live.fields, std::move(field), afmfAdvanced, get, set, supported);
    };
    const auto algorithmSupport = afmfSupported == true ? read<A, adlx_bool>(afmfAdvanced, &A::IsSupportedAlgorithm) : afmfSupported;
    afmfSetting(L"afmf-algorithm", L"AFMF algorithm", &A::GetAlgorithm, &A::SetAlgorithm,
        {L"Auto", L"Enhanced", L"Standard"}, algorithmSupport);
    afmfSetting(L"afmf-search", L"AFMF search mode", &A::GetSearchMode, &A::SetSearchMode,
        {L"Auto", L"Standard", L"High"}, afmfSupported);
    afmfSetting(L"afmf-performance", L"AFMF performance mode", &A::GetPerformanceMode, &A::SetPerformanceMode,
        {L"Auto", L"Quality", L"Performance"}, afmfSupported);
    afmfSetting(L"afmf-fast-motion", L"AFMF fast motion response", &A::GetFastMotionResponse, &A::SetFastMotionResponse,
        {L"Repeat frames", L"Blend frames"}, afmfSupported);
    toggle(live.fields, L"fsr-upgrade", L"FSR upscaling upgrade", Group::graphics, fsr, fsrResult);
    toggle(live.fields, L"fsr-frame-gen", L"FSR frame generation upgrade", Group::graphics, fsrFrameGen, fsrFrameGenResult);
    frameGenerationRatios(live.fields, fsrFrameGen, live.fields.back().supported);

    IADLXSmartAccessMemoryPtr sam;
    auto extension = query<IADLXGPUTuningServices1>(tuning_);
    if (extension) extension->GetSmartAccessMemory(gpu, &sam);
    toggle(live.fields, L"sam", L"Smart Access Memory", Group::smart, sam);
    live.fields.back().field.readOnly = true;
    live.fields.back().set = {}; // Changing SAM may restart the display driver.
}

void Driver::Impl::inspectDisplays(Live& live, const std::wstring& key) {
    IADLXDisplayListPtr list;
    std::vector<IADLXDisplayPtr> handles;
    std::set<std::wstring> ambiguousDisplays;
    auto& snapshot = live.snapshot;
    snapshot.customResolutionUnavailable = L"Select an active, identified AMD display.";
    snapshot.displayGammaUnavailable = snapshot.customResolutionUnavailable;
    bool displayListComplete = displays_ && ok(displays_->GetDisplays(&list)) && list;
    if (displayListComplete) {
        for (adlx_uint i = list->Begin(); i < list->End(); ++i) {
            IADLXDisplayPtr display;
            if (!ok(list->At(i, &display)) || !display) { displayListComplete = false; continue; }
            const auto id = read<IADLXDisplay, adlx_size>(display, &IADLXDisplay::UniqueId);
            if (!id) { displayListComplete = false; continue; }
            Display info;
            info.key = std::to_wstring(*id);
            if (std::ranges::find(snapshot.displays, info.key, &Display::key) != snapshot.displays.end()) {
                ambiguousDisplays.insert(info.key);
                continue;
            }
            info.name = stringFrom(display.GetPtr(), &IADLXDisplay::Name);
            if (const auto port = read<IADLXDisplay, ADLX_DISPLAY_CONNECTOR_TYPE>(display, &IADLXDisplay::ConnectorType))
                info.connector = connectorName(*port);
            if (!ok(display->NativeResolution(&info.width, &info.height))) info.width = info.height = 0;
            info.refresh = read<IADLXDisplay, adlx_double>(display, &IADLXDisplay::RefreshRate).value_or(0);
            if (!std::isfinite(info.refresh) || info.refresh < 0) info.refresh = 0;
            IADLXGPUPtr owner;
            if (ok(display->GetGPU(&owner)) && owner) {
                const auto ownerId = gpuIdentity(owner, query<IADLXGPU2>(owner));
                info.gpu = ownerId.key;
                info.identity = displayIdentity(display, info.name, ownerId.legacyKey.empty() ? ownerId.key : ownerId.legacyKey);
            }
            if (info.name.empty()) info.name = L"Display " + std::to_wstring(i + 1);
            snapshot.displays.push_back(std::move(info));
            handles.push_back(display);
        }
    }
    std::vector<std::optional<DesktopRegion>> regions(snapshot.displays.size());
    IADLXDesktopListPtr desktopList;
    bool desktopListComplete = desktops_ && ok(desktops_->GetDesktops(&desktopList)) && desktopList;
    if (desktopListComplete) {
        std::set<std::wstring> found;
        for (adlx_uint i = desktopList->Begin(); i < desktopList->End(); ++i) {
            IADLXDesktopPtr desktop;
            IADLXDisplayListPtr attached;
            if (!ok(desktopList->At(i, &desktop)) || !desktop || !ok(desktop->GetDisplays(&attached)) || !attached) {
                desktopListComplete = false;
                continue;
            }
            int width{}, height{};
            if (!ok(desktop->Size(&width, &height))) width = height = 0;
            const auto rotation = read<IADLXDesktop, ADLX_ORIENTATION>(desktop, &IADLXDesktop::Orientation);
            const auto position = read<IADLXDesktop, ADLX_Point>(desktop, &IADLXDesktop::TopLeft);
            const auto displayCount = read<IADLXDesktop, adlx_uint>(desktop, &IADLXDesktop::GetNumberOfDisplays);
            for (adlx_uint j = attached->Begin(); j < attached->End(); ++j) {
                IADLXDisplayPtr monitor;
                if (!ok(attached->At(j, &monitor)) || !monitor) { desktopListComplete = false; continue; }
                const auto id = read<IADLXDisplay, adlx_size>(monitor, &IADLXDisplay::UniqueId);
                if (!id) { desktopListComplete = false; continue; }
                const auto keyForMonitor = std::to_wstring(*id);
                const auto match = std::ranges::find(snapshot.displays, keyForMonitor, &Display::key);
                if (match == snapshot.displays.end()) { desktopListComplete = false; continue; }
                match->desktopAttached = true;
                if (!found.insert(keyForMonitor).second) {
                    ambiguousDisplays.insert(keyForMonitor);
                    continue;
                }
                match->desktopWidth = width;
                match->desktopHeight = height;
                if (rotation == ORIENTATION_LANDSCAPE) match->orientation = L"Landscape";
                else if (rotation == ORIENTATION_PORTRAIT) match->orientation = L"Portrait";
                else if (rotation == ORIENTATION_LANDSCAPE_FLIPPED) match->orientation = L"Landscape (flipped)";
                else if (rotation == ORIENTATION_PORTRAIT_FLIPPED) match->orientation = L"Portrait (flipped)";
                // Some runtimes label each extended desktop as duplicate. Windows checks for shared sources below.
                if (displayCount == 1 && attached->Size() == 1 && position && width > 0 && height > 0)
                    regions[static_cast<size_t>(match - snapshot.displays.begin())] = DesktopRegion{
                        position->x, position->y, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
            }
        }
        if (desktopListComplete) for (auto& monitor : snapshot.displays)
            if (!monitor.desktopAttached) monitor.desktopAttached = false;
    }
    // Display settings require an unambiguous association between the ID and the target.
    for (auto& monitor : snapshot.displays)
        if (!displayListComplete || !desktopListComplete || ambiguousDisplays.contains(monitor.key)) monitor.identity.clear();
    if (std::ranges::any_of(regions, [](const auto& region) { return region.has_value(); })) {
        const auto targets = windowsColorTargets();
        for (size_t i = 0; i < regions.size(); ++i) {
            auto& info = snapshot.displays[i];
            if (!info.canConfigure() || !regions[i] || std::ranges::count(regions, regions[i]) != 1) continue;
            const auto& display = handles[i];
            IADLXGPUPtr owner;
            std::optional<AdapterLuid> adapter;
            if (ok(display->GetGPU(&owner)) && owner) {
                const auto gpu = query<IADLXGPU2>(owner);
                if (const auto luid = read<IADLXGPU2, ADLX_LUID>(gpu, &IADLXGPU2::LUID);
                    luid && (luid->lowPart || luid->highPart)) adapter = AdapterLuid{luid->lowPart, luid->highPart};
            }
            const auto model = displayModel(stringFrom(display.GetPtr(), &IADLXDisplay::EDID));
            if (const auto* target = findDisplayColorTarget(targets, *regions[i], adapter, model)) {
                info.colorMode = target->mode;
                info.colorTarget = colorTargetKey(*target);
            }
        }
    }
    auto selected = std::ranges::find(snapshot.displays, key, &Display::key);
    if (selected == snapshot.displays.end())
        selected = std::ranges::find_if(snapshot.displays, [&](const Display& d) { return d.gpu == snapshot.gpu && d.active(); });
    if (selected == snapshot.displays.end()) selected = std::ranges::find_if(snapshot.displays, &Display::active);
    if (selected == snapshot.displays.end()) selected = snapshot.displays.begin();

    IADLXDisplayFreeSyncPtr freeSync;
    IADLXDisplayGPUScalingPtr scaling;
    IADLXDisplayVSRPtr vsr;
    IADLXDisplayScalingModePtr scalingMode;
    IADLXDisplayIntegerScalingPtr integerScaling;
    IADLXDisplayCustomColorPtr color;
    IADLXDisplayDynamicRefreshRateControlPtr dynamicRefresh;
    IADLXDisplayFreeSyncColorAccuracyPtr freesyncColor;
    ADLX_RESULT dynamicRefreshResult = ADLX_NOT_SUPPORTED, freesyncColorResult = ADLX_NOT_SUPPORTED;
    IADLXDisplayColorDepthPtr depth;
    if (selected != snapshot.displays.end()) {
        snapshot.display = selected->key;
        const auto& chosen = handles[static_cast<size_t>(selected - snapshot.displays.begin())];
        displays_->GetFreeSync(chosen, &freeSync);
        displays_->GetGPUScaling(chosen, &scaling);
        displays_->GetVirtualSuperResolution(chosen, &vsr);
        displays_->GetScalingMode(chosen, &scalingMode);
        if (displays_->GetIntegerScaling(chosen, &integerScaling) == ADLX_NOT_SUPPORTED)
            live.integerScalingSupported = false;
        if (integerScaling) live.integerScalingSupported =
            read<IADLXDisplayIntegerScaling, adlx_bool>(integerScaling, &IADLXDisplayIntegerScaling::IsSupported);
        displays_->GetCustomColor(chosen, &color);
        if (auto v3 = query<IADLXDisplayServices3>(displays_); v3) {
            dynamicRefreshResult = v3->GetDynamicRefreshRateControl(chosen, &dynamicRefresh);
            freesyncColorResult = v3->GetFreeSyncColorAccuracy(chosen, &freesyncColor);
        }

        auto& format = live.pixelFormat;
        IADLXDisplayHDCPPtr hdcp;
        displays_->GetColorDepth(chosen, &depth);
        displays_->GetPixelFormat(chosen, &format);
        selected->canChangePixelFormat = read<IADLXDisplayPixelFormat, adlx_bool>(format, &IADLXDisplayPixelFormat::IsSupported);
        displays_->GetHDCP(chosen, &hdcp);
        constexpr const wchar_t* labels[]{L"RGB 4:4:4 Full", L"YCbCr 4:4:4", L"YCbCr 4:2:2", L"RGB 4:4:4 Limited", L"YCbCr 4:2:0"};
        if (const auto value = read<IADLXDisplayPixelFormat, ADLX_PIXEL_FORMAT>(format, &IADLXDisplayPixelFormat::GetValue);
            value && *value >= RGB_444_FULL && *value <= YCBCR_420) {
            selected->pixelFormatValue = static_cast<int>(*value);
            selected->pixelFormat = labels[*value - RGB_444_FULL];
        }
        if (selected->canChangePixelFormat == true) {
            for (int id = RGB_444_FULL; id <= YCBCR_420; ++id) {
                adlx_bool supported{};
                if (ok(format->IsSupportedPixelFormat(static_cast<ADLX_PIXEL_FORMAT>(id), &supported)) && supported) {
                    selected->supportedPixelFormats.emplace_back(labels[id - RGB_444_FULL]);
                    selected->supportedPixelFormatValues.push_back(id);
                }
            }
        }
        selected->hdcp = read<IADLXDisplayHDCP, adlx_bool>(hdcp, &IADLXDisplayHDCP::IsEnabled);
        if (selected->canConfigure()) {
            snapshot.customResolutionUnavailable = L"The driver does not expose custom resolutions for this display.";
            if (ok(displays_->GetCustomResolution(chosen, &live.customResolution)) &&
                read<IADLXDisplayCustomResolution, adlx_bool>(live.customResolution,
                    &IADLXDisplayCustomResolution::IsSupported) == true) {
                snapshot.customResolutionUnavailable = L"The driver could not read the mode list and active signal.";
                snapshot.currentResolution = currentResolution(live.customResolution);
                if (auto modes = resolutionList(live.customResolution); modes && snapshot.currentResolution) {
                    snapshot.customResolutions = std::move(*modes);
                    snapshot.customResolutionsSupported = true;
                    snapshot.customResolutionUnavailable.clear();
                }
            }
            if (selected->colorMode == DisplayColorMode::sdr) {
                snapshot.displayGammaUnavailable = L"The driver does not expose gamma for this display.";
                if (ok(displays_->GetGamma(chosen, &live.gamma)) && live.gamma) {
                    snapshot.displayGammaUnavailable = L"The driver could not identify a restorable gamma state.";
                    snapshot.displayGamma = readDisplayGamma(live.gamma);
                    if (snapshot.displayGamma) snapshot.displayGammaUnavailable.clear();
                }
            } else if (selected->colorMode == DisplayColorMode::unknown) {
                snapshot.displayGammaUnavailable = L"Windows could not confirm SDR for the selected display.";
            } else snapshot.displayGammaUnavailable = L"Switch the selected display to SDR in Windows to adjust gamma.";
        }
    }
    toggle(live.fields, L"freesync", L"AMD FreeSync", Group::display, freeSync);
    toggle(live.fields, L"gpu-scaling", L"GPU Scaling", Group::display, scaling);
    using Mode = IADLXDisplayScalingMode;
    Field mode{L"scaling-mode", L"Scaling mode", L"", Group::display, {PRESERVE_ASPECT_RATIO, CENTERED, 1}};
    mode.options = {L"Preserve aspect ratio", L"Full panel", L"Centered"};
    auto readMode = [scalingMode]() mutable -> std::optional<int> {
        const auto value = read<Mode, ADLX_SCALE_MODE>(scalingMode, &Mode::GetMode);
        if (!value || *value < PRESERVE_ASPECT_RATIO || *value > CENTERED) return {};
        return static_cast<int>(*value);
    };
    if (read<Mode, adlx_bool>(scalingMode, &Mode::IsSupported).value_or(false)) mode.value = readMode();
    live.fields.push_back({std::move(mode), readMode, [scalingMode](int value) mutable {
        return scalingMode ? scalingMode->SetMode(static_cast<ADLX_SCALE_MODE>(value)) : ADLX_NOT_SUPPORTED;
    }});
    toggle(live.fields, L"integer-scaling", L"Integer Scaling", Group::display, integerScaling);
    toggle(live.fields, L"vsr", L"Virtual Super Resolution", Group::display, vsr);
    toggle(live.fields, L"dynamic-refresh", L"Dynamic Refresh Rate Control", Group::display, dynamicRefresh, dynamicRefreshResult);
    toggle(live.fields, L"freesync-color", L"FreeSync HDR color accuracy", Group::display, freesyncColor, freesyncColorResult);
    displayColorDepth(live.fields, depth, selected == snapshot.displays.end() ? nullptr : &*selected);
    using C = IADLXDisplayCustomColor;
    const auto addColor = [&](Field field, auto support, auto range, auto readValue, auto writeValue) {
        auto supported = read<C, adlx_bool>(color, support).value_or(false);
        scalar(live.fields, std::move(field), supported ? color : IADLXDisplayCustomColorPtr{}, range, readValue, writeValue);
    };
    addColor({L"display-brightness", L"Color brightness", L"", Group::display},
        &C::IsBrightnessSupported, &C::GetBrightnessRange, &C::GetBrightness, &C::SetBrightness);
    addColor({L"display-contrast", L"Contrast", L"", Group::display},
        &C::IsContrastSupported, &C::GetContrastRange, &C::GetContrast, &C::SetContrast);
    addColor({L"display-hue", L"Hue", L"", Group::display}, &C::IsHueSupported, &C::GetHueRange, &C::GetHue, &C::SetHue);
    addColor({L"display-saturation", L"Saturation", L"", Group::display},
        &C::IsSaturationSupported, &C::GetSaturationRange, &C::GetSaturation, &C::SetSaturation);
    addColor({L"display-temperature", L"Color temperature", L"K", Group::display},
        &C::IsTemperatureSupported, &C::GetTemperatureRange, &C::GetTemperature, &C::SetTemperature);
    if (selected == snapshot.displays.end() || !selected->canConfigure())
        for (auto& field : live.fields) { field.field.readOnly = true; field.set = {}; }
}

void Driver::Impl::inspectTuning(Live& live) {
    auto& snapshot = live.snapshot;
    auto gpu = live.gpu.GetPtr();
    auto get = [&](auto supports, auto getter, std::optional<bool>* capability = nullptr) {
        IADLXInterfacePtr object;
        if (tuning_) {
            adlx_bool supported{};
            const auto result = std::invoke(supports, tuning_.GetPtr(), gpu, &supported);
            if (capability) {
                if (ok(result)) *capability = supported;
                else if (result == ADLX_NOT_SUPPORTED) *capability = false;
            }
            if (ok(result) && supported && !ok(std::invoke(getter, tuning_.GetPtr(), gpu, &object)))
                object.Release();
        }
        return object;
    };
    using T = IADLXGPUTuningServices;
    auto gfx = get(&T::IsSupportedManualGFXTuning, &T::GetManualGFXTuning);
    auto vram = get(&T::IsSupportedManualVRAMTuning, &T::GetManualVRAMTuning);
    auto fan = get(&T::IsSupportedManualFanTuning, &T::GetManualFanTuning);
    auto power = get(&T::IsSupportedManualPowerTuning, &T::GetManualPowerTuning);
    std::optional<bool> presetSupported, autoSupported;
    auto preset = get(&T::IsSupportedPresetTuning, &T::GetPresetTuning, &presetSupported);
    auto autoBase = get(&T::IsSupportedAutoTuning, &T::GetAutoTuning, &autoSupported);
    if (autoSupported == false) {
        snapshot.automaticMode = 0;
        snapshot.autoTuningSupport.fill(false);
    }
    snapshot.presetModeKnown = presetSupported == false;
    using A = IADLXGPUAutoTuning;
    live.autoTuning = query<A>(autoBase);
    if (auto& automatic = live.autoTuning; automatic) {
        snapshot.automaticMode = 0;
        bool known = true;
        const std::array modes{
            std::pair{&A::IsSupportedUndervoltGPU, &A::IsCurrentUndervoltGPU},
            std::pair{&A::IsSupportedOverclockGPU, &A::IsCurrentOverclockGPU},
            std::pair{&A::IsSupportedOverclockVRAM, &A::IsCurrentOverclockVRAM}
        };
        for (size_t i = 0; i < modes.size(); ++i) {
            adlx_bool supported{}, active{};
            const auto support = std::invoke(modes[i].first, automatic.GetPtr(), &supported);
            if (support == ADLX_NOT_SUPPORTED) {
                snapshot.autoTuningSupport[i] = false;
                continue;
            }
            if (support != ADLX_OK) { known = false; continue; }
            snapshot.autoTuningSupport[i] = supported;
            if (!supported) continue;
            if (std::invoke(modes[i].second, automatic.GetPtr(), &active) != ADLX_OK) { known = false; continue; }
            if (active) {
                if (snapshot.automaticMode != 0) known = false;
                snapshot.automaticMode = static_cast<int>(i + 1);
            }
        }
        if (!known) snapshot.automaticMode.reset();
    }
    using G = IADLXManualGraphicsTuning2;
    using V = IADLXManualVRAMTuning2;
    using P = IADLXManualPowerTuning;
    auto graphics = query<G>(gfx);
    auto memory = query<V>(vram);
    auto limits = query<P>(power);
    live.fan = query<IADLXManualFanTuning>(fan);
    live.preset = query<IADLXGPUPresetTuning>(preset);
    scalar(live.fields, {L"core-min", L"Minimum GPU frequency", L"MHz", Group::core},
           graphics, &G::GetGPUMinFrequencyRange, &G::GetGPUMinFrequency, &G::SetGPUMinFrequency);
    scalar(live.fields, {L"core-max", L"Maximum GPU frequency / offset", L"MHz", Group::core},
           graphics, &G::GetGPUMaxFrequencyRange, &G::GetGPUMaxFrequency, &G::SetGPUMaxFrequency);
    scalar(live.fields, {L"core-voltage", L"GPU voltage / offset", L"mV", Group::core},
           graphics, &G::GetGPUVoltageRange, &G::GetGPUVoltage, &G::SetGPUVoltage);
    scalar(live.fields, {L"memory-max", L"Maximum VRAM frequency", L"MHz", Group::memory},
           memory, &V::GetMaxVRAMFrequencyRange, &V::GetMaxVRAMFrequency, &V::SetMaxVRAMFrequency);
    memoryTimings(live.fields, memory);
    scalar(live.fields, {L"power-limit", L"Power limit adjustment", L"%", Group::power},
           limits, &P::GetPowerLimitRange, &P::GetPowerLimit, &P::SetPowerLimit);
    if (live.fan) {
        ADLX_IntRange speed{}, temperature{};
        if (ok(live.fan->GetFanTuningRanges(&speed, &temperature)) && speed.step > 0 && temperature.step > 0) {
            snapshot.fanSpeed = rangeFrom(speed);
            snapshot.fanTemperature = rangeFrom(temperature);
            snapshot.curve = readCurve(live.fan);
        }
    }
    live.fields.push_back({{L"fan-zero", L"Zero RPM", L"", Group::fan, {0, 1, 1}, {}, true}, {}, {}});
    if (live.fan) {
        auto fanControl = live.fan;
        adlx_bool supported{};
        if (ok(fanControl->IsSupportedZeroRPM(&supported)) && supported) {
            auto getValue = [fanControl]() mutable -> std::optional<int> {
                return read<IADLXManualFanTuning, adlx_bool>(fanControl, &IADLXManualFanTuning::GetZeroRPMState);
            };
            auto& field = live.fields.back();
            field.field.value = getValue();
            field.supported = true;
            field.get = getValue;
            field.set = [fanControl](int value) mutable { return fanControl->SetZeroRPMState(value != 0); };
        }
        using Fan = IADLXManualFanTuning;
        if (read<Fan, adlx_bool>(fanControl, &Fan::IsSupportedMinFanSpeed).value_or(false))
            scalar(live.fields, {L"fan-min", L"Minimum fan speed", L"RPM", Group::fan}, fanControl,
                &Fan::GetMinFanSpeedRange, &Fan::GetMinFanSpeed, &Fan::SetMinFanSpeed);
        if (read<Fan, adlx_bool>(fanControl, &Fan::IsSupportedTargetFanSpeed).value_or(false))
            scalar(live.fields, {L"fan-target", L"Target fan speed", L"RPM", Group::fan}, fanControl,
                &Fan::GetTargetFanSpeedRange, &Fan::GetTargetFanSpeed, &Fan::SetTargetFanSpeed);
    }
    if (tuning_)
        snapshot.factory = read<IADLXGPUTuningServices, adlx_bool>(tuning_, [&](auto* s, adlx_bool* v) { return s->IsAtFactory(gpu, v); });
    const auto readable = [](const Binding& binding) { return tuning(binding.field.group) && binding.field.value.has_value(); };
    snapshot.tuningReadbackReady = (!live.fan || !snapshot.curve.empty()) &&
        (std::ranges::any_of(live.fields, readable) || !snapshot.curve.empty()) &&
        std::ranges::none_of(live.fields, [](const Binding& binding) {
            return tuning(binding.field.group) && binding.supported == true && !binding.field.value;
        });
    if (live.preset) {
        snapshot.presetModeKnown = true;
        for (size_t i = 0; i < std::size(presets); ++i) {
            using PresetInterface = IADLXGPUPresetTuning;
            const auto& presetInfo = presets[i];
            adlx_bool supported{};
            const auto supportResult = std::invoke(presetInfo.support, live.preset.GetPtr(), &supported);
            if (supportResult == ADLX_NOT_SUPPORTED) continue;
            if (!ok(supportResult)) { snapshot.presetModeKnown = false; continue; }
            if (!supported) continue;
            snapshot.presets.emplace_back(static_cast<int>(i), presetInfo.name);
            const auto active = read<PresetInterface, adlx_bool>(live.preset, presetInfo.current);
            if (!active || (*active && snapshot.currentPreset)) snapshot.presetModeKnown = false;
            if (active == true) snapshot.currentPreset = static_cast<int>(i);
        }
        if (!snapshot.presetModeKnown) snapshot.currentPreset.reset();
    }
}

Metrics Driver::Impl::sample(const std::wstring& key) {
    Metrics metrics{key};
    metrics.timeMs = GetTickCount64();
    if (!system_ || !perf_ || key.empty()) return metrics;
    if (key != metricKey_ || !metricGpu_ || !metricSupport_) {
        metricKey_ = key;
        metricGpu_.Release();
        metricSupport_.Release();
        bool complete{};
        const auto adapters = enumerateGpus(system_, complete);
        const auto found = std::ranges::find_if(adapters, [&](const auto& entry) { return entry.first.key == key; });
        if (found != adapters.end()) metricGpu_ = found->second;
        if (metricGpu_) perf_->GetSupportedGPUMetrics(metricGpu_, &metricSupport_);
    }
    IADLXGPUMetricsPtr sample;
    auto missed = [&] {
        if (++sampleFailures_ == 3) {
            retry_ = true;
            metricGpu_.Release();
            metricSupport_.Release();
        }
    };
    if (!metricSupport_ || !ok(perf_->GetCurrentGPUMetrics(metricGpu_, &sample)) || !sample) {
        missed();
    } else {
        using S = IADLXGPUMetricsSupport;
        using M = IADLXGPUMetrics;
        auto readMetric = [&]<class T>(Metric id, auto support, ADLX_RESULT (M::*value)(T*)) {
            if (!read<S, adlx_bool>(metricSupport_, support).value_or(false)) return;
            const auto result = read<M, T>(sample, value);
            if (result && std::isfinite(static_cast<double>(*result))) metrics.values[id] = *result;
        };
        readMetric(usage, &S::IsSupportedGPUUsage, &M::GPUUsage);
        readMetric(temperature, &S::IsSupportedGPUTemperature, &M::GPUTemperature);
        readMetric(hotspot, &S::IsSupportedGPUHotspotTemperature, &M::GPUHotspotTemperature);
        readMetric(clock, &S::IsSupportedGPUClockSpeed, &M::GPUClockSpeed);
        readMetric(memoryClock, &S::IsSupportedGPUVRAMClockSpeed, &M::GPUVRAMClockSpeed);
        readMetric(boardPower, &S::IsSupportedGPUTotalBoardPower, &M::GPUTotalBoardPower);
        readMetric(chipPower, &S::IsSupportedGPUPower, &M::GPUPower);
        readMetric(fanRpm, &S::IsSupportedGPUFanSpeed, &M::GPUFanSpeed);
        readMetric(memoryUsed, &S::IsSupportedGPUVRAM, &M::GPUVRAM);
        readMetric(voltage, &S::IsSupportedGPUVoltage, &M::GPUVoltage);
        if (std::ranges::any_of(metrics.values, [](auto value) { return value.has_value(); })) sampleFailures_ = 0;
        else missed();
    }

    if (!trackingTelemetry_) return metrics;
    IADLXSystemMetricsSupportPtr systemSupport;
    IADLXSystemMetricsListPtr systemHistory;
    IADLXSystemMetricsPtr systemSample;
    if (ok(perf_->GetSupportedSystemMetrics(&systemSupport)) && systemSupport &&
        ok(perf_->GetSystemMetricsHistory(2000, 0, &systemHistory)) && systemHistory &&
        systemHistory->End() > systemHistory->Begin() &&
        ok(systemHistory->At(systemHistory->End() - 1, &systemSample)) && systemSample) {
        using SystemSupport = IADLXSystemMetricsSupport;
        using SystemSample = IADLXSystemMetrics;
        if (read<SystemSupport, adlx_bool>(systemSupport, &SystemSupport::IsSupportedCPUUsage) == true) {
            const auto value = read<SystemSample, adlx_double>(systemSample, &SystemSample::CPUUsage);
            if (value && *value >= 0 && *value <= 100) metrics.values[cpuUsage] = *value;
        }
        if (read<SystemSupport, adlx_bool>(systemSupport, &SystemSupport::IsSupportedSystemRAM) == true) {
            const auto value = read<SystemSample, adlx_int>(systemSample, &SystemSample::SystemRAM);
            if (value && *value >= 0) metrics.values[systemRamUsed] = *value;
        }
    }
    IADLXFPSListPtr frameHistory;
    IADLXFPSPtr frames;
    if (ok(perf_->GetFPSHistory(2000, 0, &frameHistory)) && frameHistory &&
        frameHistory->End() > frameHistory->Begin() &&
        ok(frameHistory->At(frameHistory->End() - 1, &frames))) {
        const auto value = read<IADLXFPS, adlx_int>(frames, &IADLXFPS::FPS);
        if (value && *value > 0) metrics.values[fps] = *value;
    }
    return metrics;
}

Operation Driver::Impl::apply(const Edits& edits) {
    auto live = inspect(edits.gpu, edits.display);
    auto fail = [&](std::wstring message) { return Operation{std::move(live.snapshot), std::move(message)}; };
    if (!live.gpu || live.snapshot.gpu != edits.gpu)
        return fail(L"The selected GPU is no longer available.");
    const bool curveChanged = edits.curve != edits.oldCurve;
    bool tuningChanged = curveChanged, graphicsChanged = false, displayChanged = false;
    bool scalingOffVerified = false, checkRsr = false;
    std::set<std::wstring> seen;
    std::vector<Write> writes;
    std::vector<Change> attemptedGraphics;
    std::map<std::wstring, int> targets;
    std::map<std::wstring, int> originals;
    std::set<std::wstring> mayBecomeUnreadable;
    auto writeField = [&](const Binding& binding, int before, int after) {
        const auto& field = binding.field;
        originals.emplace(field.key, before);
        Write write{field.name, [] { return 0; }, {},
            [get = binding.get, after, key = field.key, &scalingOffVerified] {
                const auto actual = get();
                return actual == after || (!actual && scalingOffVerified && key == L"integer-scaling" && after == 0);
            },
            [get = binding.get, before]() -> std::optional<bool> {
                const auto current = get();
                if (!current) return std::nullopt;
                return *current == before;
            }};
        if (binding.set) {
            write.apply = [set = binding.set, after] { return resultCode(set(after)); };
            if (field.group == Group::graphics && before != after) {
                write.apply = [set = binding.set, change = Change{field.key, before, after}, &attemptedGraphics] {
                    attemptedGraphics.push_back(change);
                    return resultCode(set(change.value));
                };
            }
            if (field.accepts(before)) write.undo = [set = binding.set, before] { return resultCode(set(before)); };
        }
        return write;
    };
    auto guardField = [&](const Binding& binding) {
        const auto& field = binding.field;
        const int baseline = *field.value;
        auto guard = writeField(binding, baseline, baseline);
        guard.apply = [] { return 0; };
        const auto parent = targets.find(field.dependency.parent);
        if (parent != targets.end() && !field.dependency.allows(parent->second)) {
            // Some drivers hide the saved child value when its mode is inactive.
            mayBecomeUnreadable.insert(field.key);
            guard.applied = [get = binding.get, baseline] {
                const auto actual = get();
                return !actual || actual == baseline;
            };
        }
        writes.insert(writes.begin(), std::move(guard));
    };

    auto fields = edits.fields;
    const auto rank = [&](const Change& change) {
        if (change.value == 0 && (change.key == L"chill" || change.key == L"boost" || change.key == L"anti-lag"))
            return -3;
        if (change.key == L"integer-scaling" && change.value == 0) return -3;
        if (change.key == L"gpu-scaling") return change.value == 1 ? -2 : 1;
        if (change.key == L"color-depth") return 2;
        if (std::ranges::any_of(live.snapshot.fields, [&](const Field& field) {
                return field.dependency.parent == change.key && field.dependency.allows(change.value);
            })) return -2;
        if (change.key == L"aa-mode" && change.value == AA_MODE_USE_APP_SETTINGS) return 1;
        return change.value == 0 ? -1 : 0;
    };
    std::stable_sort(fields.begin(), fields.end(), [&](const Change& a, const Change& b) {
        return rank(a) < rank(b);
    });
    auto orderLimits = [&](const wchar_t* minKey, const wchar_t* maxKey, bool offsetPossible) {
        const auto minimum = std::ranges::find(live.snapshot.fields, minKey, &Field::key);
        const auto maximum = std::ranges::find(live.snapshot.fields, maxKey, &Field::key);
        if (minimum == live.snapshot.fields.end() || maximum == live.snapshot.fields.end() ||
            !minimum->value || !maximum->value || (offsetPossible && maximum->range.minimum <= 0)) return true;
        const auto minEdit = std::ranges::find(fields, minKey, &Change::key);
        const auto maxEdit = std::ranges::find(fields, maxKey, &Change::key);
        if (minEdit == fields.end() && maxEdit == fields.end()) return true;
        const int low = minEdit == fields.end() ? *minimum->value : minEdit->value;
        const int high = maxEdit == fields.end() ? *maximum->value : maxEdit->value;
        if (low > high) return false;
        if (minEdit != fields.end() && maxEdit != fields.end() && low > *maximum->value && minEdit < maxEdit)
            std::iter_swap(minEdit, maxEdit);
        else if (minEdit != fields.end() && maxEdit != fields.end() && high < *minimum->value && maxEdit < minEdit)
            std::iter_swap(minEdit, maxEdit);
        return true;
    };
    if (!orderLimits(L"core-min", L"core-max", true))
        return fail(L"The minimum GPU frequency cannot exceed the maximum frequency.");
    if (!orderLimits(L"chill-min", L"chill-max", false))
        return fail(L"The Chill minimum frame rate cannot exceed the maximum.");
    for (const auto& change : fields) {
        const auto found = std::ranges::find_if(live.fields, [&](const Binding& entry) { return entry.field.key == change.key; });
        if (found == live.fields.end() || !found->get || !found->set || !found->field.value || found->field.readOnly ||
            !seen.insert(change.key).second)
            return fail(L"A requested setting is unavailable.");
        const auto& field = found->field;
        if (field.group == Group::display && !sameTarget(live.snapshot, edits, true))
            return fail(L"The selected display is no longer available.");
        if (*field.value != change.expected)
            return fail(field.name + L" changed in the driver. Review the current values before applying.");
        if (!field.accepts(change.value) || !field.accepts(change.expected))
            return fail(field.name + L" is not among the values the driver supports.");
        if (change.value == change.expected) continue;
        auto write = writeField(*found, change.expected, change.value);
        if (field.needsParent(change.value)) {
            const auto parent = std::ranges::find_if(live.fields, [&](const Binding& b) {
                return b.field.key == field.dependency.parent;
            });
            if (parent == live.fields.end() || !parent->get)
                return fail(L"The setting required by " + field.name + L" could not be read. Refresh before applying.");
            write.apply = [getParent = parent->get, dependency = field.dependency, set = std::move(write.apply)] {
                return dependency.allows(getParent()) ? set() : resultCode(ADLX_NOT_SUPPORTED);
            };
        }
        if (field.key == L"gpu-scaling" && change.value == 0) {
            const auto integer = std::ranges::find_if(live.fields, [](const Binding& b) { return b.field.key == L"integer-scaling"; });
            const auto readInteger = integer == live.fields.end() ? std::function<std::optional<int>()>{} : integer->get;
            write.apply = [readInteger, readScaling = found->get, applyOff = std::move(write.apply),
                           requireIntegerRead = live.integerScalingSupported != false, &scalingOffVerified] {
                if (requireIntegerRead && (!readInteger || readInteger() != 0)) return resultCode(ADLX_FAIL);
                const auto result = applyOff();
                scalingOffVerified = result == 0 && readScaling() == 0;
                return result;
            };
        }
        writes.push_back(std::move(write));
        targets.emplace(field.key, change.value);
        tuningChanged |= tuning(field.group);
        graphicsChanged |= field.group == Group::graphics;
        displayChanged |= field.group == Group::display;
    }

    auto value = [&](const std::wstring& key) -> std::optional<int> {
        if (const auto found = targets.find(key); found != targets.end()) return found->second;
        const auto found = std::ranges::find(live.snapshot.fields, key, &Field::key);
        return found == live.snapshot.fields.end() ? std::nullopt : found->value;
    };
    for (const auto& field : live.snapshot.fields) {
        const auto setting = targets.find(field.key);
        if (setting != targets.end() && field.needsParent(setting->second) &&
            !field.dependency.allows(value(field.dependency.parent)))
            return fail(L"The required setting for " + field.name + L" is inactive. Review the selected mode and try again.");
    }

    if (graphicsChanged) {
        // The driver can change other graphics switches as a side effect.
        for (const auto& binding : live.fields) {
            const auto& field = binding.field;
            if (field.group != Group::graphics || !field.value || !binding.get || targets.contains(field.key)) continue;
            guardField(binding);
        }
        if ((targets.contains(L"chill") || targets.contains(L"anti-lag") || targets.contains(L"boost")) &&
            value(L"chill") == 1 && (value(L"anti-lag") == 1 || value(L"boost") == 1))
            return fail(L"Turn off Chill before enabling Anti-Lag or Boost, or stage those changes together.");
        const auto enabling = [&](const wchar_t* key) { return targets.contains(key) && value(key) == 1; };
        const auto knownOff = [&](const wchar_t* key) {
            const auto binding = std::ranges::find_if(live.fields, [&](const Binding& b) { return b.field.key == key; });
            return value(key) == 0 || (binding != live.fields.end() && binding->supported == false);
        };
        if ((enabling(L"chill") && (!knownOff(L"anti-lag") || !knownOff(L"boost"))) ||
            ((enabling(L"anti-lag") || enabling(L"boost")) && !knownOff(L"chill")))
            return fail(L"Refresh the conflicting graphics settings before applying.");
        if (targets.contains(L"aa-mode") && value(L"aa-mode") == AA_MODE_USE_APP_SETTINGS &&
            !knownOff(L"morphological-aa"))
            return fail(L"Turn off morphological anti-aliasing before choosing application settings.");
        if (enabling(L"boost") || enabling(L"chill") || enabling(L"sharpening")) {
            checkRsr = true;
            if (live.snapshot.rsr.enabled == true)
                return fail(L"Radeon Super Resolution is active. Disable it in AMD Software before enabling this feature.");
            if (!canChangeRsrConflictingSettings(live.snapshot.rsr))
                return fail(L"Radeon Super Resolution status could not be verified. Refresh before applying.");
        }
        if (targets.contains(L"vsync") && value(L"vsync") != WFVR_ALWAYS_OFF &&
            live.enhancedSyncSupported != false && value(L"enhanced-sync") != 0)
            return fail(L"Turn off Enhanced Sync before changing vertical refresh, or refresh its status when unavailable.");
    }

    const auto* display = selectedDisplay(live.snapshot);
    const bool reopenAfterFreeSync = targets.contains(L"freesync") && display && display->connector == L"HDMI" &&
        !display->colorTarget.empty() && std::ranges::count_if(live.snapshot.displays, [](const Display& monitor) {
            return monitor.active() && !monitor.colorTarget.empty();
        }) > 1;
    if (reopenAfterFreeSync && autoRun_)
        return fail(L"Wait for Auto Tuning to finish before changing FreeSync on this display.");

    if (displayChanged) {
        if (targets.contains(L"color-depth")) {
            const auto screen = std::ranges::find(live.snapshot.displays, edits.display, &Display::key);
            if (!edits.displayOutput || screen == live.snapshot.displays.end() ||
                !sameDisplayOutput(*edits.displayOutput, *screen))
                return fail(L"The display output changed. Refresh and review the current signal before applying color depth.");
        }
        const auto changing = [&](const wchar_t* key, int desired) {
            return targets.contains(key) && value(key) == desired;
        };
        if ((targets.contains(L"scaling-mode") || changing(L"integer-scaling", 1)) && value(L"gpu-scaling") != 1)
            return fail(L"Turn on GPU Scaling before changing scaling mode or enabling Integer Scaling, or stage both together.");
        const bool scalingOffRequested = changing(L"gpu-scaling", 0);
        if (scalingOffRequested && (value(L"integer-scaling") == 1 ||
            (live.integerScalingSupported != false && !value(L"integer-scaling"))))
            return fail(L"Turn off Integer Scaling before disabling GPU Scaling. Refresh if Integer Scaling cannot be read.");
        if (changing(L"integer-scaling", 1) || changing(L"scaling-mode", CENTERED)) {
            const auto rsr = value(L"rsr");
            if (rsr == 1)
                return fail(L"This scaling change can turn off Radeon Super Resolution. Verify RSR is disabled first.");
            const auto guard = std::ranges::find_if(live.fields, [](const Binding& field) { return field.field.key == L"rsr"; });
            if (guard != live.fields.end() && guard->get && rsr)
                guardField(*guard);
        }
        for (const auto& binding : live.fields) {
            const auto& field = binding.field;
            if (field.group != Group::display || !field.value || !binding.get || targets.contains(field.key)) continue;
            guardField(binding);
        }
    }

    if (curveChanged) {
        const auto& before = live.snapshot.curve;
        if (before != edits.oldCurve) return fail(L"The fan curve changed in the driver. Review the current curve.");
        if (!live.fan || edits.curve.size() != before.size() ||
            !validCurve(edits.curve, live.snapshot.fanTemperature, live.snapshot.fanSpeed))
            return fail(L"The fan curve must use supported increments, rising temperatures, and nondecreasing speeds.");
        IADLXManualFanTuningStateListPtr previous, next;
        auto fan = live.fan;
        const auto proposed = prepareCurve(fan, edits.curve, next);
        const auto original = prepareCurve(fan, before, previous);
        if (!ok(proposed) || !ok(original))
            return fail(L"The driver could not validate the proposed fan curve or its rollback values.");
        writes.push_back({L"Fan curve",
            [fan, next]() mutable { return resultCode(fan->SetFanTuningStates(next)); },
            [fan, previous]() mutable { return resultCode(fan->SetFanTuningStates(previous)); },
            [fan, points = edits.curve]() mutable { return readCurve(fan) == points; },
            [fan, points = before]() mutable { return curveMatches(fan, points); }});
    }
    if (writes.empty()) return fail(L"There are no changes to apply.");
    fs::path recovery, pending;
    if (tuningChanged) {
        if (live.snapshot.tuningWriteBlocked)
            return fail(L"Waiting for the driver to confirm Auto Tuning. Refresh before changing tuning settings.");
        if (edits.factory != live.snapshot.factory || edits.presetModeKnown != live.snapshot.presetModeKnown ||
            edits.preset != live.snapshot.currentPreset ||
            edits.automaticMode != live.snapshot.automaticMode)
            return fail(L"The active tuning mode changed in the driver. Review the current values before applying.");
        for (const auto& binding : live.fields) {
            const auto& field = binding.field;
            if (!tuning(field.group) || !field.value || !binding.get || targets.contains(field.key)) continue;
            guardField(binding);
        }
        if (!curveChanged && !live.snapshot.curve.empty()) {
            const auto points = live.snapshot.curve;
            auto fan = live.fan;
            IADLXManualFanTuningStateListPtr previous;
            const auto result = prepareCurve(fan, points, previous);
            if (!ok(result)) return fail(L"The driver could not validate rollback values for the current fan curve.");
            writes.insert(writes.begin(), {L"Fan curve", [] { return 0; },
                [fan, previous]() mutable { return resultCode(fan->SetFanTuningStates(previous)); },
                [fan, points]() mutable { return curveMatches(fan, points) == true; },
                [fan, points]() mutable { return curveMatches(fan, points); }});
        }
        const auto target = std::ranges::find(live.snapshot.devices, edits.gpu, &Device::key);
        if (target != live.snapshot.devices.end()) recovery = recoveryFile(data_, target->recoveryKey);
        pending = savePendingRecovery(recovery, tuningProfile(live.snapshot));
        if (pending.empty())
            return fail(L"Could not save the recovery profile. Tuning was not applied.");
    }
    bool firstCheck = true;
    Snapshot updated;
    auto matches = [&](const Snapshot& current, bool applied, bool preflight = false) {
        if (!sameTarget(current, edits, displayChanged)) return false;
        if (checkRsr && (preflight || applied) && !canChangeRsrConflictingSettings(current.rsr)) return false;
        if (targets.contains(L"color-depth")) {
            const auto before = std::ranges::find(live.snapshot.displays, edits.display, &Display::key);
            const auto after = std::ranges::find(current.displays, edits.display, &Display::key);
            if (before == live.snapshot.displays.end() || after == current.displays.end() || !sameDisplayOutput(*before, *after))
                return false;
        }
        if (tuningChanged && current.curve != (applied && curveChanged ? edits.curve : live.snapshot.curve)) return false;
        if (!applied && tuningChanged && (current.factory != live.snapshot.factory ||
            current.presetModeKnown != live.snapshot.presetModeKnown ||
            current.currentPreset != live.snapshot.currentPreset || current.automaticMode != live.snapshot.automaticMode))
            return false;
        return std::ranges::all_of(originals, [&](const auto& entry) {
            const auto target = targets.find(entry.first);
            const int expected = applied && target != targets.end() ? target->second : entry.second;
            const auto field = std::ranges::find(current.fields, entry.first, &Field::key);
            if (field == current.fields.end()) return false;
            if (preflight && target != targets.end() && (!field->accepts(target->second) || field->readOnly))
                return false;
            if (applied && scalingOffVerified && entry.first == L"integer-scaling" && expected == 0 && !field->value)
                return true;
            if (applied && !field->value && mayBecomeUnreadable.contains(entry.first)) return true;
            return field->value == expected;
        });
    };
    auto result = applyWrites(writes, ADLX_RESET_NEEDED, [&] {
        auto current = inspect(edits.gpu, edits.display).snapshot;
        if (std::exchange(firstCheck, false)) return matches(current, false, true);
        return sameTarget(current, edits, displayChanged);
    }, [&] {
        updated = inspect(edits.gpu, edits.display).snapshot;
        return matches(updated, true);
    }, [&] {
        updated = inspect(edits.gpu, edits.display).snapshot;
        return matches(updated, false);
    });
    if (updated.gpu.empty() || (!result.applied && !result.restored))
        updated = inspect(edits.gpu, edits.display).snapshot;
    if (reopenAfterFreeSync && result.attempted) {
        // Some HDMI displays reconfigure only when the ADLX session ends. Finish it here while the window stays open.
        // Release transaction bindings before closing ADLX. Keep the software's verified factory snapshots.
        writes.clear();
        live = Live{std::move(live.snapshot)};
        const auto closed = close(true);
        updated = inspect(edits.gpu, edits.display).snapshot;
        if (terminationState_.failure()) {
            result.applied = result.restored = false;
            result.message = L"FreeSync changes could not be verified. " + updated.status;
        }
        if (closed == ADLX_OK && (result.applied || result.restored)) {
            for (int attempt = 0; attempt < 6 && !matches(updated, result.applied); ++attempt) {
                Sleep(200);
                updated = inspect(edits.gpu, edits.display).snapshot;
            }
        }
        if (result.applied && (closed != ADLX_OK || !matches(updated, true))) {
            result.applied = false;
            result.message = L"FreeSync was written, but the reopened AMD driver session did not verify the changes. Review the current values.";
        } else if (result.applied) {
            result.message = L"Changes applied and verified after reconnecting to the AMD driver.";
        } else if (result.restored && (closed != ADLX_OK || !matches(updated, false))) {
            result.restored = false;
            result.message = L"The reopened AMD driver session could not verify the previous display settings.";
        }
    }
    if (result.applied && checkRsr && !updated.rsr.enabled && updated.rsr.supported != false &&
        updated.rsr.discoveryResult != ADLX_NOT_SUPPORTED && updated.rsr.supportResult != ADLX_NOT_SUPPORTED)
        result.message += L" Radeon Super Resolution status was unavailable.";
    if (result.applied && graphicsChanged) {
        const auto warning = chillFrameLimitWarning(updated);
        if (!warning.empty()) result.message += L" " + warning;
    }
    if (!pending.empty()) {
        if (result.applied) {
            if (!MoveFileExW(pending.c_str(), recovery.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                result.message += L" The recovery snapshot remains in a separate file.";
        } else if (!result.attempted || result.restored) {
            DeleteFileW(pending.c_str());
        } else {
            result.message += L" A separate recovery snapshot was saved.";
        }
    }
    auto residual = !result.applied && !result.restored ?
        verifiedGraphicsResidual(updated, edits.gpu, attemptedGraphics) : std::vector<Change>{};
    return {std::move(updated), std::move(result.message), result.applied, std::move(residual)};
}

Operation Driver::Impl::resetShaderCache(const std::wstring& gpu, const std::wstring& display) {
    auto live = inspect(gpu, display);
    if (gpu.empty() || !live.gpu || live.snapshot.gpu != gpu)
        return {std::move(live.snapshot), L"The selected GPU is no longer available."};
    if (live.snapshot.shaderCache.supported != true || !live.shaderCache)
        return {std::move(live.snapshot), L"Shader cache reset is unavailable on the selected GPU."};
    const auto result = live.shaderCache->ResetShaderCache();
    if (result != ADLX_OK)
        return {std::move(live.snapshot), L"The AMD driver did not confirm the shader cache reset (ADLX " +
            std::to_wstring(result) + L")."};
    return {std::move(live.snapshot), L"AMD driver reports that the shader cache was reset.", true};
}

Operation Driver::Impl::setPreset(const Snapshot& expected, int preset) {
    const auto& gpu = expected.gpu;
    const auto& display = expected.display;
    auto live = inspect(gpu, display);
    auto fail = [&](std::wstring text) { return Operation{std::move(live.snapshot), std::move(text)}; };
    if (!live.gpu || live.snapshot.gpu != gpu || !tuning_) return fail(L"The selected GPU is unavailable.");
    if (live.snapshot.tuningWriteBlocked) {
        if (preset == -1 && live.snapshot.autoTuningResetAvailable) return resetPendingAutoTuning(expected);
        return fail(L"Waiting for the driver to confirm Auto Tuning. Refresh before changing tuning settings.");
    }
    if (preset < -1 || (preset == -1 && !live.snapshot.factory) ||
        (preset >= 0 && (!live.preset || !std::ranges::any_of(live.snapshot.presets,
            [&](const auto& entry) { return entry.first == preset; }))))
        return fail(L"This tuning mode is unavailable.");
    if (!live.snapshot.presetModeKnown || !live.snapshot.automaticMode.has_value())
        return fail(L"The driver could not read the previous tuning mode. Refresh before changing it.");
    if ((preset == -1 && atFactoryTuning(live.snapshot)) || live.snapshot.currentPreset == preset)
        return fail(L"The requested tuning mode is already active.");
    const auto profile = tuningProfile(live.snapshot);
    if (!sameTuningState(expected, live.snapshot))
        return fail(L"Tuning values or mode changed in the driver. Review them before continuing.");
    const auto device = std::ranges::find(live.snapshot.devices, gpu, &Device::key);
    const auto recovery = device != live.snapshot.devices.end() ? recoveryFile(data_, device->recoveryKey) : fs::path{};
    const auto factoryBaseline = autoFactoryBaselines_.find(gpu);
    if (preset == -1 && factoryBaseline != autoFactoryBaselines_.end() &&
        sameTuningGpu(factoryBaseline->second.factory, live.snapshot) && !live.snapshot.currentPreset &&
        live.snapshot.automaticMode == factoryBaseline->second.completed.automaticMode) {
        if (autoRun_) return fail(L"Finish verifying the Auto Tuning operation on the other GPU before restoring this one.");
        const auto mode = std::ranges::find(autoTuningModes, static_cast<AutoTuningMode>(*live.snapshot.automaticMode));
        if (mode == autoTuningModes.end()) return fail(L"The completed Auto Tuning mode could not be identified.");
        // Preserve the saved factory baseline even if a completed run's reset finishes after the first readback.
        const auto pendingFactory = savePendingRecovery(recovery, tuningProfile(factoryBaseline->second.factory));
        if (pendingFactory.empty()) return fail(L"Could not save the factory recovery profile. Tuning was not changed.");
        autoRun_ = AutoTuningRun{factoryBaseline->second.factory, static_cast<size_t>(mode - autoTuningModes.begin()),
            nullptr, pendingFactory, recovery, true, true, false, false};
        return resetPendingAutoTuning(expected);
    }
    const auto pending = savePendingRecovery(recovery, profile);
    if (pending.empty())
        return fail(L"Could not save the recovery profile. Tuning was not changed.");
    auto current = inspect(gpu, display);
    if (!current.gpu || (preset >= 0 && !current.preset) ||
        !sameTuningState(current.snapshot, live.snapshot) || current.snapshot.tuningWriteBlocked) {
        DeleteFileW(pending.c_str());
        return {std::move(current.snapshot), L"The hardware or tuning state changed before Apply. Review the current values."};
    }
    const auto result = preset == -1 ? tuning_->ResetToFactory(current.gpu)
        : std::invoke(presets[preset].apply, current.preset.GetPtr());
    auto updated = inspect(gpu, display).snapshot;
    const bool verified = updated.gpu == gpu && (preset == -1
        ? atFactoryTuning(updated) : updated.presetModeKnown && updated.currentPreset == preset);
    if (!ok(result) || !verified) {
        std::wstring message = result == ADLX_RESET_NEEDED
            ? L"This preset requires an explicit factory reset before retrying."
            : ok(result) ? L"The driver did not confirm the requested tuning mode."
                         : L"Driver returned ADLX " + std::to_wstring(result) + L".";
        const auto& original = live.snapshot;
        const bool originalKnown = original.factory && original.presetModeKnown && original.automaticMode.has_value();
        if (originalKnown && !sameTuningState(updated, original) && updated.gpu == gpu && updated.presetModeKnown &&
            updated.automaticMode == 0 && (atFactoryTuning(original) || original.currentPreset.has_value())) {
            auto target = inspect(gpu, display);
            if (sameTuningState(target.snapshot, updated)) {
                if (atFactoryTuning(original)) tuning_->ResetToFactory(target.gpu);
                else if (target.preset && std::ranges::any_of(target.snapshot.presets, [&](const auto& entry) {
                    return entry.first == *original.currentPreset;
                })) std::invoke(presets[*original.currentPreset].apply, target.preset.GetPtr());
                updated = inspect(gpu, display).snapshot;
            }
        }
        if (originalKnown && sameTuningState(updated, original)) {
            DeleteFileW(pending.c_str());
            message += L" Previous tuning mode and readable values verified.";
        } else message += L" The previous tuning mode or values could not be verified. A manual recovery snapshot was saved.";
        return {std::move(updated), std::move(message)};
    }
    autoFactoryBaselines_.erase(gpu);
    const bool promoted = MoveFileExW(pending.c_str(), recovery.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    return {std::move(updated), promoted ? L"Tuning mode applied and verified. Recovery profile saved."
        : L"Tuning mode applied and verified. The recovery snapshot remains in a separate file.", true};
}

void Driver::Impl::reconcileAutoTuning(Live& live) {
    if (!autoRun_) return;
    auto& run = *autoRun_;
    const auto completion = run.listener ? run.listener->completion.waitFor(std::chrono::milliseconds(0)) : std::nullopt;
    if (run.resetRequested) {
        // A timed-out reset may still take effect. Only the original factory state can resolve it.
        if (sameTuningGpu(run.baseline, live.snapshot)) {
            const auto gpu = live.snapshot.gpu, display = live.snapshot.display;
            const bool restored = pollFactoryReadback(run.baseline, live.snapshot, [&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                live = inspect(gpu, display, false, {}, false);
                return live.snapshot;
            });
            if (restored) {
                if (run.resetAccepted) DeleteFileW(run.pending.c_str());
                autoFactoryBaselines_.erase(run.baseline.gpu);
                autoRun_.reset();
                return;
            }
        }
    } else if (autoTuningModeVerified(run.baseline, live.snapshot, run.index, completion)) {
        run.modeObserved = true;
        if (run.accepted) {
            // The late callback may precede the getters. Use the same stability check as immediate completion.
            const auto gpu = live.snapshot.gpu, display = live.snapshot.display;
            const bool stable = pollAutoTuningReadback(run.baseline, live.snapshot, run.index, completion, [&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                live = inspect(gpu, display, false, {}, false); // Keep the new binding objects with their snapshot.
                return live.snapshot;
            });
            if (stable) {
                autoFactoryBaselines_.insert_or_assign(live.snapshot.gpu, AutoTuningRestore{run.baseline, live.snapshot});
                MoveFileExW(run.pending.c_str(), run.recovery.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
                autoRun_.reset();
                return;
            }
        }
    }
    if (!run.resetRequested && completion && std::ranges::none_of(*completion, std::identity{}) && sameTuningState(run.baseline, live.snapshot)) {
        DeleteFileW(run.pending.c_str());
        autoRun_.reset();
        return;
    }
    live.snapshot.autoTuningPending = true;
    live.snapshot.tuningWriteBlocked = !differentTuningGpu(run.baseline, live.snapshot);
    live.snapshot.autoTuningResetAvailable =
        canResetPendingAutoTuning(run.baseline, live.snapshot, run.index, run.modeObserved);
}

Operation Driver::Impl::resetPendingAutoTuning(const Snapshot& expected) {
    if (!autoRun_) return {expected, L"The pending Auto Tuning run is unavailable."};
    auto& run = *autoRun_;
    auto live = inspect(expected.gpu, expected.display, false, {}, false);
    const auto recovery = readProfile(run.pending);
    if (!live.gpu || !tuning_ || !sameTuningState(expected, live.snapshot) ||
        !canResetPendingAutoTuning(run.baseline, live.snapshot, run.index, run.modeObserved) ||
        !recovery || *recovery != tuningProfile(run.baseline)) {
        if (!run.listener && !run.resetRequested) {
            // This reset-only run was provisional. No driver setter was called.
            autoRun_.reset();
            return {std::move(live.snapshot), L"The completed Auto Tuning target changed before reset. The factory recovery file was kept."};
        }
        live.snapshot.autoTuningPending = true;
        live.snapshot.tuningWriteBlocked = !differentTuningGpu(run.baseline, live.snapshot);
        live.snapshot.autoTuningResetAvailable = canResetPendingAutoTuning(run.baseline, live.snapshot, run.index, run.modeObserved);
        return {std::move(live.snapshot), L"Could not verify the pending Auto Tuning target or recovery file. Refresh before retrying."};
    }
    // The factory recovery snapshot was saved before Auto Tuning started. No incomplete current values
    // are written over it. Verify the original factory state twice after this explicit reset.
    run.resetRequested = true;
    const auto result = tuning_->ResetToFactory(live.gpu);
    run.resetAccepted = result == ADLX_OK;
    auto updated = inspect(expected.gpu, expected.display, false, {}, false).snapshot;
    const bool restored = pollFactoryReadback(run.baseline, updated, [&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        updated = inspect(expected.gpu, expected.display, false, {}, false).snapshot;
        return updated;
    });
    if (restored) {
        if (result == ADLX_OK) DeleteFileW(run.pending.c_str());
        autoFactoryBaselines_.erase(expected.gpu);
        autoRun_.reset();
        return {std::move(updated), result == ADLX_OK ? L"Factory settings restored and original readable values verified." :
            L"The driver returned an error, but original factory settings were verified. The recovery file was kept.", result == ADLX_OK};
    }
    updated.autoTuningPending = true;
    updated.tuningWriteBlocked = !differentTuningGpu(run.baseline, updated);
    updated.autoTuningResetAvailable = canResetPendingAutoTuning(run.baseline, updated, run.index, run.modeObserved);
    return {std::move(updated), L"Factory restoration could not be verified. The original factory recovery file was kept."};
}

Operation Driver::Impl::startAutoTuning(const Snapshot& expected, AutoTuningMode mode) {
    using namespace std::chrono_literals;
    using A = IADLXGPUAutoTuning;
    constexpr std::array start{&A::StartUndervoltGPU, &A::StartOverclockGPU, &A::StartOverclockVRAM};
    const auto index = static_cast<size_t>(static_cast<int>(mode)) - 1;
    auto live = inspect(expected.gpu, expected.display);
    const auto fail = [&](std::wstring message) { return Operation{std::move(live.snapshot), std::move(message)}; };
    if (autoRun_) return fail(L"Waiting for the driver to confirm the previous Auto Tuning run.");
    if (!live.gpu || !live.autoTuning || !canStartAutoTuning(live.snapshot, index) ||
        !sameTuningState(expected, live.snapshot))
        return fail(L"Auto Tuning requires the selected GPU to have verified factory settings and support for this mode.");
    const auto device = std::ranges::find(live.snapshot.devices, live.snapshot.gpu, &Device::key);
    const auto recovery = device != live.snapshot.devices.end() ? recoveryFile(data_, device->recoveryKey) : fs::path{};
    const auto pending = savePendingRecovery(recovery, tuningProfile(live.snapshot));
    if (pending.empty()) return fail(L"Could not save the factory recovery profile. Auto Tuning was not started.");
    auto target = inspect(expected.gpu, expected.display);
    if (!target.autoTuning || !canStartAutoTuning(target.snapshot, index) || !sameTuningState(live.snapshot, target.snapshot)) {
        DeleteFileW(pending.c_str());
        return {std::move(target.snapshot), L"The selected GPU or tuning state changed before Auto Tuning started."};
    }
    autoListeners_.push_back(std::make_unique<AutoTuningListener>());
    auto* listener = autoListeners_.back().get();
    const auto result = std::invoke(start[index], target.autoTuning.GetPtr(), listener);
    const bool rejected = result == ADLX_RESET_NEEDED || result == ADLX_NOT_SUPPORTED ||
        result == ADLX_INVALID_ARGS || result == ADLX_GPU_INACTIVE || result == ADLX_GPU_IN_USE;
    const auto completion = listener->completion.waitFor(rejected ? 0s : 90s);
    auto updated = inspect(expected.gpu, expected.display).snapshot;
    bool stableReadback = false;
    if (completion && (*completion)[index]) {
        // The notification can arrive before all getters reflect the new mode.
        stableReadback = pollAutoTuningReadback(live.snapshot, updated, index, completion, [&] {
            std::this_thread::sleep_for(250ms);
            updated = inspect(expected.gpu, expected.display).snapshot;
            return updated;
        });
    }
    const bool modeVerified = autoTuningModeVerified(live.snapshot, updated, index, completion);
    if (modeVerified && result == ADLX_OK && stableReadback) {
        autoFactoryBaselines_.insert_or_assign(updated.gpu, AutoTuningRestore{live.snapshot, updated});
        const bool saved = MoveFileExW(pending.c_str(), recovery.c_str(),
                                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        return {std::move(updated), saved ? L"Auto Tuning completed. Active mode and readable values verified."
            : L"Auto Tuning completed and verified. The factory recovery snapshot remains in a separate file.", true};
    }
    if ((rejected || (completion && std::ranges::none_of(*completion, std::identity{}))) &&
        sameTuningState(live.snapshot, updated)) {
        DeleteFileW(pending.c_str());
        const auto message = result == ADLX_OK ? L"The driver did not complete the requested Auto Tuning mode."
            : L"Auto Tuning was rejected by the driver (ADLX " + std::to_wstring(result) + L").";
        return {std::move(updated), message + L" Original factory tuning values verified."};
    }
    autoRun_ = AutoTuningRun{std::move(live.snapshot), index, listener, pending, recovery, result == ADLX_OK, modeVerified};
    updated.autoTuningPending = updated.tuningWriteBlocked = true;
    updated.autoTuningResetAvailable = canResetPendingAutoTuning(autoRun_->baseline, updated, index, modeVerified);
    const auto failure = result == ADLX_OK ? L"Auto Tuning completion could not be verified."
        : L"Auto Tuning status is uncertain (ADLX " + std::to_wstring(result) + L").";
    const auto guidance = updated.autoTuningResetAvailable ? L"Refresh to verify the values, or use Reset to Factory to restore the saved baseline." :
        L"Tuning changes are paused until the driver reports the result. Refresh to check again.";
    return {std::move(updated), failure + L" " + guidance};
}

Operation Driver::Impl::restoreAutoTuning(const Snapshot& expected, const Snapshot& factory) {
    const auto run = autoFactoryBaselines_.find(expected.gpu);
    if (autoRun_ && expected.autoTuningResetAvailable && sameTuningState(factory, autoRun_->baseline))
        return resetPendingAutoTuning(expected);
    if (run == autoFactoryBaselines_.end() || !sameTuningState(expected, run->second.completed) ||
        !sameTuningState(factory, run->second.factory))
        return {expected, L"The completed Auto Tuning run or original factory settings could not be verified."};
    return setPreset(expected, -1);
}

Operation Driver::Impl::changeCustomResolution(const Snapshot& expected, const CustomResolution& mode, bool add) {
    auto live = inspect(expected.gpu, expected.display);
    const auto fail = [&](std::wstring message) { return Operation{std::move(live.snapshot), std::move(message)}; };
    if (!sameActiveSignal(expected, live.snapshot) || live.snapshot.customResolutions != expected.customResolutions)
        return fail(L"The selected display, active signal, or saved resolutions changed. Review before retrying.");
    if (!live.snapshot.customResolutionsSupported || !live.customResolution || !live.snapshot.currentResolution)
        return fail(L"Custom resolutions are unavailable on the selected display.");
    if (sameActiveResolution(*live.snapshot.currentResolution, mode))
        return fail(L"The active mode cannot be added or removed.");
    const auto baseline = live.snapshot.customResolutions;
    auto intended = baseline;
    IADLXDisplayResolutionPtr entry;
    if (add) {
        if (std::ranges::any_of(baseline, [&](const auto& saved) { return sameResolutionMode(saved, mode); }))
            return fail(L"A custom resolution with those dimensions and refresh rate already exists.");
    } else {
        const auto found = std::ranges::find(intended, mode);
        if (found == intended.end()) return fail(L"The selected custom resolution was not found.");
        intended.erase(found);
        if (resolutionList(live.customResolution, std::addressof(entry), &mode) != baseline || !entry)
            return fail(L"The driver could not verify the exact mode to remove.");
    }

    const auto preflight = inspect(expected.gpu, expected.display).snapshot;
    if (!sameActiveSignal(expected, preflight) || !preflight.customResolutionsSupported ||
        preflight.customResolutions != baseline)
        return {preflight, L"The display changed before the driver write. Review the current state."};
    const auto result = add ? createResolution(live.customResolution, mode) : live.customResolution->DeleteResolution(entry);
    auto after = inspect(expected.gpu, expected.display);
    const auto verified = [&] {
        if (!sameActiveSignal(expected, after.snapshot) || !after.snapshot.customResolutionsSupported) return false;
        if (!add) return after.snapshot.customResolutions == intended;
        const auto extra = addedResolution(baseline, after.snapshot.customResolutions);
        return extra && sameResolutionMode(*extra, mode);
    };
    for (int attempt = 0; attempt < 4 && !verified(); ++attempt) {
        Sleep(100);
        after = inspect(expected.gpu, expected.display);
    }
    if (ok(result) && verified())
        return {std::move(after.snapshot), add ? L"Custom resolution added and verified. Select it in Windows or in the game." :
                L"Custom resolution removed and verified.", true};
    const auto failure = ok(result) ? L"The driver did not verify the requested change." :
        L"The driver rejected the custom resolution change (ADLX " + std::to_wstring(result) + L").";
    if (sameActiveSignal(expected, after.snapshot) && after.snapshot.customResolutionsSupported) {
        if (after.snapshot.customResolutions == baseline)
            return {std::move(after.snapshot), failure + L" The previous mode list and signal were verified."};
        if (add) {
            const auto extra = addedResolution(baseline, after.snapshot.customResolutions);
            IADLXDisplayResolutionPtr added;
            if (extra && sameActiveResolution(*extra, mode) &&
                resolutionList(after.customResolution, std::addressof(added), &*extra) == after.snapshot.customResolutions && added)
                after.customResolution->DeleteResolution(added);
        } else if (after.snapshot.customResolutions == intended) {
            createResolution(after.customResolution, mode);
        }
        after = inspect(expected.gpu, expected.display);
        if (sameActiveSignal(expected, after.snapshot) && after.snapshot.customResolutionsSupported &&
            after.snapshot.customResolutions == baseline)
            return {std::move(after.snapshot), failure + L" The previous mode list and signal were restored and verified."};
    }
    return {std::move(after.snapshot), failure + L" The previous mode list and signal could not be verified."};
}

Operation Driver::Impl::changeDisplayGamma(const Snapshot& expected, const DisplayGamma& desired) {
    auto live = inspect(expected.gpu, expected.display);
    const auto fail = [&](std::wstring message) { return Operation{std::move(live.snapshot), std::move(message)}; };
    if (!sameGammaSignal(expected, live.snapshot) || expected.displayGamma != live.snapshot.displayGamma)
        return fail(L"The display signal or gamma changed. Review the current state before retrying.");
    if (!live.snapshot.displayGamma || !live.gamma)
        return fail(L"Display gamma is unavailable or its previous state cannot be restored.");
    if (desired == *live.snapshot.displayGamma) return fail(L"That gamma is already active.");
    const auto baseline = *live.snapshot.displayGamma;
    auto preflight = inspect(expected.gpu, expected.display);
    if (!sameGammaSignal(expected, preflight.snapshot) || preflight.snapshot.displayGamma != baseline || !preflight.gamma ||
        !stillWindowsSdr(selectedDisplay(preflight.snapshot)->colorTarget))
        return {std::move(preflight.snapshot), L"The display changed before the gamma write. Review the current state."};
    const auto result = writeDisplayGamma(preflight.gamma, desired);
    auto after = inspect(expected.gpu, expected.display);
    const auto verify = [&](const DisplayGamma& state) {
        return sameGammaSignal(expected, after.snapshot) && after.snapshot.displayGamma == state;
    };
    for (int attempt = 0; attempt < 4 && !verify(desired); ++attempt) {
        Sleep(50);
        after = inspect(expected.gpu, expected.display);
    }
    if (ok(result) && verify(desired)) return {std::move(after.snapshot), L"Display gamma applied and verified.", true};
    const auto failure = ok(result) ? L"The driver did not verify the requested gamma." :
        L"The driver rejected the gamma change (ADLX " + std::to_wstring(result) + L").";
    if (!verify(baseline) && sameGammaSignal(expected, after.snapshot) && after.gamma &&
        stillWindowsSdr(selectedDisplay(after.snapshot)->colorTarget)) {
        writeDisplayGamma(after.gamma, baseline);
        after = inspect(expected.gpu, expected.display);
        for (int attempt = 0; attempt < 4 && !verify(baseline); ++attempt) {
            Sleep(50);
            after = inspect(expected.gpu, expected.display);
        }
    }
    if (verify(baseline)) return {std::move(after.snapshot), failure + L" The previous gamma was verified."};
    return {std::move(after.snapshot), failure + L" The previous gamma could not be verified."};
}

Operation Driver::Impl::previewPixelFormat(const Snapshot& expected, int format, const std::function<bool()>& confirm) {
    auto live = inspect(expected.gpu, expected.display);
    const auto* original = selectedDisplay(expected);
    const auto fail = [&](std::wstring message) { return Operation{std::move(live.snapshot), std::move(message)}; };
    if (!original || original->identity.empty() || original->identity.ends_with(L'|') || !original->pixelFormatValue ||
        !original->bitsPerChannel || original->refresh <= 0 || original->width <= 0 || original->height <= 0 ||
        original->desktopWidth <= 0 || original->desktopHeight <= 0 ||
        !confirm || !sameActiveSignal(expected, live.snapshot))
        return fail(L"The current display signal could not be verified. Refresh before testing a pixel format.");
    const auto baseline = *original->pixelFormatValue;
    const auto exactMonitor = [&](const Snapshot& snapshot) -> const Display* {
        const auto* selected = selectedDisplay(snapshot);
        if (!selected || snapshot.gpu != expected.gpu || selected->key != original->key ||
            selected->gpu != original->gpu || selected->identity != original->identity ||
            std::ranges::count(snapshot.displays, original->identity, &Display::identity) != 1) return nullptr;
        return selected;
    };
    Display signal = *original;
    signal.pixelFormat.clear();
    const auto matches = [&](const Snapshot& snapshot, int value) {
        const auto* selected = exactMonitor(snapshot);
        return selected && selected->active() && selected->pixelFormatValue == value &&
            sameDisplayOutput(signal, *selected) && selected->bitsPerChannel == original->bitsPerChannel &&
            selected->width == original->width && selected->height == original->height &&
            selected->orientation == original->orientation &&
            (!expected.currentResolution || expected.currentResolution == snapshot.currentResolution);
    };
    const auto* target = exactMonitor(live.snapshot);
    if (!target || !live.pixelFormat || !matches(live.snapshot, baseline))
        return fail(L"The selected display or pixel format changed. Refresh before retrying.");
    const auto supported = [&](int value) {
        return std::ranges::find(target->supportedPixelFormatValues, value) != target->supportedPixelFormatValues.end();
    };
    if (format == baseline || !supported(format) || !supported(baseline))
        return fail(L"The requested format or its restore value is unavailable on the current connection.");

    const auto result = live.pixelFormat->SetValue(static_cast<ADLX_PIXEL_FORMAT>(format));
    const auto settle = [&](int value) {
        auto current = inspect(expected.gpu, expected.display);
        for (int attempt = 0; attempt < 8 && !matches(current.snapshot, value); ++attempt) {
            Sleep(100);
            current = inspect(expected.gpu, expected.display);
        }
        return current;
    };
    auto after = settle(ok(result) ? format : baseline);
    std::wstring failure;
    if (ok(result) && matches(after.snapshot, format)) {
        bool keep = false;
        try { keep = confirm(); }
        catch (...) { /* A confirmation failure must still restore the display. */ }
        after = inspect(expected.gpu, expected.display);
        if (keep && matches(after.snapshot, format))
            return {std::move(after.snapshot), L"Pixel format kept and verified.", true};
        failure = keep ? L"The preview signal changed before confirmation." : L"Pixel format preview ended.";
    } else {
        failure = ok(result) ? L"The driver did not verify the preview signal." :
            L"The driver rejected the pixel format (ADLX " + std::to_wstring(result) + L").";
    }

    for (int attempt = 0; attempt < 9; ++attempt) {
        if (matches(after.snapshot, baseline))
            return {std::move(after.snapshot), failure + L" Original pixel format and signal verified."};
        const auto* restoreTarget = exactMonitor(after.snapshot);
        if (restoreTarget && restoreTarget->pixelFormatValue &&
            restoreTarget->pixelFormatValue != format && restoreTarget->pixelFormatValue != baseline)
            break;
        if (restoreTarget && after.pixelFormat && restoreTarget->pixelFormatValue != baseline) {
            after.pixelFormat->SetValue(static_cast<ADLX_PIXEL_FORMAT>(baseline));
            after = settle(baseline);
            if (matches(after.snapshot, baseline))
                return {std::move(after.snapshot), failure + L" Original pixel format restored and verified."};
            break;
        }
        if (attempt < 8) {
            Sleep(100);
            after = inspect(expected.gpu, expected.display);
        }
    }
    return {std::move(after.snapshot), failure + L" The original pixel format or signal could not be verified."};
}

Driver::Driver(bool disabled, fs::path data, std::function<void()> settingsChanged)
    : impl_(std::make_unique<Impl>(disabled, std::move(data), std::move(settingsChanged))) {}
Driver::~Driver() = default;
Snapshot Driver::refresh(const std::wstring& gpu, const std::wstring& display, bool reconnect, const std::wstring& preferredInstance) {
    return impl_->inspect(gpu, display, reconnect, preferredInstance).snapshot;
}
void Driver::setTelemetryTracking(bool enabled) { impl_->setTelemetryTracking(enabled); }
Metrics Driver::sample(const std::wstring& gpu) { return impl_->sample(gpu); }
Operation Driver::apply(const Edits& edits) { return impl_->apply(edits); }
Operation Driver::resetShaderCache(const std::wstring& gpu, const std::wstring& display) {
    return impl_->resetShaderCache(gpu, display);
}
Operation Driver::setPreset(const Snapshot& expected, int preset) {
    return impl_->setPreset(expected, preset);
}
Operation Driver::startAutoTuning(const Snapshot& expected, AutoTuningMode mode) {
    return impl_->startAutoTuning(expected, mode);
}
Operation Driver::restoreAutoTuning(const Snapshot& expected, const Snapshot& factory) {
    return impl_->restoreAutoTuning(expected, factory);
}

Operation Driver::createCustomResolution(const Snapshot& expected, int width, int height, int refresh) {
    const auto mode = customResolution(width, height, refresh);
    if (!mode) return {expected, L"Use width and height up to 9999 pixels, width divisible by 8, 1–200 Hz, and a pixel clock within the ADLX limit."};
    return impl_->changeCustomResolution(expected, *mode, true);
}

Operation Driver::deleteCustomResolution(const Snapshot& expected, const CustomResolution& mode) {
    return impl_->changeCustomResolution(expected, mode, false);
}

Operation Driver::setDisplayGamma(const Snapshot& expected, int exponentMilli) {
    if (exponentMilli < 1600 || exponentMilli > 2800)
        return {expected, L"Enter an SDR gamma between 1.600 and 2.800."};
    using Mode = DisplayGamma::Mode;
    DisplayGamma desired;
    desired.mode = Mode::coefficient;
    if (expected.displayGamma) switch (expected.displayGamma->mode) {
    case Mode::sRGB: desired.coefficients = {31308, 12920, 55, 55, 2400}; break;
    case Mode::bt709: desired.coefficients = {180000, 4500, 99, 99, 2200}; break;
    case Mode::coefficient: desired.coefficients = expected.displayGamma->coefficients; break;
    default: break;
    }
    desired.coefficients.back() = exponentMilli;
    return impl_->changeDisplayGamma(expected, desired);
}

Operation Driver::restoreDisplayGamma(const Snapshot& expected, const DisplayGamma& original) {
    return impl_->changeDisplayGamma(expected, original);
}

Operation Driver::previewPixelFormat(const Snapshot& expected, int format, const std::function<bool()>& confirm) {
    return impl_->previewPixelFormat(expected, format, confirm);
}

} // namespace at
