#include "driver.h"
#include "storage.h"
#include "transaction.h"

#include <windows.h>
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
#include <set>
#include <utility>

namespace at {
namespace {
using namespace adlx;

bool ok(ADLX_RESULT result) { return ADLX_SUCCEEDED(result); }
int resultCode(ADLX_RESULT result) { return ok(result) ? 0 : static_cast<int>(result); }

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

std::optional<bool> windowsDisplaysSdr() {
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
    if (result != ERROR_SUCCESS || !pathCount || pathCount > paths.size()) return {};

    bool unknown = false;
    for (UINT32 i = 0; i < pathCount; ++i) {
        const auto& target = paths[i].targetInfo;
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 color2{};
        color2.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, sizeof(color2), target.adapterId, target.id};
        std::optional<bool> sdr;
        if (DisplayConfigGetDeviceInfo(&color2.header) == ERROR_SUCCESS) {
            sdr = color2.activeColorMode == DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR && !color2.advancedColorActive;
        } else {
            DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO color{};
            color.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, sizeof(color), target.adapterId, target.id};
            if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS) sdr = !color.advancedColorEnabled;
        }
        if (sdr == false) return false;
        if (!sdr) unknown = true;
    }
    return unknown ? std::nullopt : std::optional<bool>(true);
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
    std::optional<bool> enhancedSyncSupported, rsrSupported, integerScalingSupported;
    IADLXGPUPresetTuningPtr preset;
    IADLXManualFanTuningPtr fan;
    IADLXGPUPtr gpu;
    IADLXDisplayCustomResolutionPtr customResolution;
    IADLXDisplayGammaPtr gamma;
};

std::wstring keyFor(IADLXGPU* gpu) {
    if (!gpu) return {};
    const auto id = read<IADLXGPU, adlx_int>(gpu, &IADLXGPU::UniqueId);
    const auto pnp = stringFrom(gpu, &IADLXGPU::PNPString);
    return id ? pnp + L"#" + std::to_wstring(*id) : L"";
}

std::wstring displayIdentity(IADLXDisplay* display, const std::wstring& name, const std::wstring& gpu) {
    if (!display || gpu.empty()) return {};
    const auto maker = read<IADLXDisplay, adlx_uint>(display, &IADLXDisplay::ManufacturerID);
    const auto port = read<IADLXDisplay, ADLX_DISPLAY_CONNECTOR_TYPE>(display, &IADLXDisplay::ConnectorType);
    const auto edid = stringFrom(display, &IADLXDisplay::EDID);
    if (!maker || !port || (edid.empty() && name.empty())) return {};
    return gpu + L"|" + name + L"|" + std::to_wstring(*maker) + L"|" + std::to_wstring(*port) + L"|" + edid;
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
        found != snapshot.displays.end() && found->canConfigure() && found->identity == edits.displayIdentity;
}

const Display* selectedDisplay(const Snapshot& snapshot) {
    const auto found = std::ranges::find(snapshot.displays, snapshot.display, &Display::key);
    return found == snapshot.displays.end() ? nullptr : &*found;
}

bool sameDisplayTarget(const Snapshot& baseline, const Snapshot& current) {
    const auto* expected = selectedDisplay(baseline);
    const auto* found = selectedDisplay(current);
    return expected && found && expected->canConfigure() && found->canConfigure() &&
        expected->key == found->key && expected->identity == found->identity && baseline.gpu == current.gpu;
}

bool sameActiveSignal(const Snapshot& baseline, const Snapshot& current) {
    if (!sameDisplayTarget(baseline, current)) return false;
    const auto& expected = *selectedDisplay(baseline);
    const auto& found = *selectedDisplay(current);
    return sameDisplayOutput(expected, found) && expected.bitsPerChannel == found.bitsPerChannel &&
        (!baseline.currentResolution || baseline.currentResolution == current.currentResolution);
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

} // namespace

class Driver::Impl {
public:
    Impl(bool disabled, fs::path data) : disabled_(disabled), data_(std::move(data)) {}
    ~Impl() { close(); }
    Live inspect(const std::wstring& gpuKey, const std::wstring& displayKey, bool reconnect = false);
    Metrics sample(const std::wstring& gpu);
    Operation apply(const Edits& edits);
    Operation setPreset(const Snapshot& expected, int preset);
    Operation changeCustomResolution(const Snapshot& expected, const CustomResolution& mode, bool add);
    Operation changeDisplayGamma(const Snapshot& expected, const DisplayGamma& desired);

private:
    void open();
    void close();
    void inspectTuning(Live& live);
    void inspectGraphics(Live& live);
    void inspectDisplays(Live& live, const std::wstring& key);
    bool disabled_{}, tried_{}, retry_{};
    fs::path data_;
    HMODULE library_{};
    IADLXSystem* system_{};
    ADLXTerminate_Fn terminate_{};
    IADLXGPUTuningServicesPtr tuning_;
    IADLX3DSettingsServicesPtr graphics_;
    IADLXDisplayServicesPtr displays_;
    IADLXDesktopServicesPtr desktops_;
    IADLXPerformanceMonitoringServicesPtr perf_;
    IADLXGPUMetricsSupportPtr metricSupport_;
    IADLXGPUPtr metricGpu_;
    std::wstring metricKey_, version_, error_;
    unsigned sampleFailures_{};
};

void Driver::Impl::open() {
    if (tried_) return;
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
}

void Driver::Impl::close() {
    metricSupport_.Release();
    metricGpu_.Release();
    metricKey_.clear();
    sampleFailures_ = 0;
    perf_.Release();
    displays_.Release();
    desktops_.Release();
    graphics_.Release();
    tuning_.Release();
    if (system_ && terminate_) terminate_();
    system_ = nullptr;
    terminate_ = nullptr;
    if (library_) FreeLibrary(library_);
    library_ = nullptr;
    tried_ = retry_ = false;
    version_.clear();
    error_.clear();
}

Live Driver::Impl::inspect(const std::wstring& gpuKey, const std::wstring& displayKey, bool reconnect) {
    if (reconnect && (!system_ || retry_ || !perf_ || !displays_ || !desktops_ || !tuning_ || !graphics_)) close();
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
    IADLXGPUListPtr list;
    if (ok(system_->GetGPUs(&list)) && list) {
        for (adlx_uint i = list->Begin(); i < list->End(); ++i) {
            IADLXGPUPtr device;
            if (!ok(list->At(i, &device)) || !device) continue;
            Device info;
            info.key = keyFor(device);
            if (info.key.empty() || std::ranges::any_of(snapshot.devices, [&](const Device& d) { return d.key == info.key; }))
                continue;
            info.name = stringFrom(device.GetPtr(), &IADLXGPU::Name);
            const auto pnp = stringFrom(device.GetPtr(), &IADLXGPU::PNPString);
            info.modelKey = gpuModel(pnp);
            info.memoryType = stringFrom(device.GetPtr(), &IADLXGPU::VRAMType);
            info.memoryMb = read<IADLXGPU, adlx_uint>(device, &IADLXGPU::TotalVRAM).value_or(0);
            auto gpu2 = query<IADLXGPU2>(device);
            if (gpu2) {
                info.driver = stringFrom(gpu2.GetPtr(), &IADLXGPU2::AMDWindowsDriverVersion);
                info.software = stringFrom(gpu2.GetPtr(), &IADLXGPU2::AMDSoftwareVersion);
            }
            if (!live.gpu || info.key == gpuKey) {
                live.gpu = device;
                snapshot.gpu = info.key;
            }
            snapshot.devices.push_back(std::move(info));
        }
    } else {
        retry_ = true;
    }
    snapshot.systemRamMb = read<IADLXSystem, adlx_uint>(system_, &IADLXSystem::TotalSystemRAM);
    inspectDisplays(live, displayKey);
    if (live.gpu) {
        inspectGraphics(live);
        inspectTuning(live);
        snapshot.status = L"AMD driver connected";
    } else {
        snapshot.status = L"No compatible AMD GPU detected.";
    }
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
        antiLagResult = graphics_->GetAntiLag(gpu, &antiLag);
        chillResult = graphics_->GetChill(gpu, &chill);
        boostResult = graphics_->GetBoost(gpu, &boost);
        graphics_->GetEnhancedSync(gpu, &sync);
        graphics_->GetImageSharpening(gpu, &sharpening);
        graphics_->GetFrameRateTargetControl(gpu, &frameLimit);
        if (graphics_->GetRadeonSuperResolution(&rsr) == ADLX_NOT_SUPPORTED) live.rsrSupported = false;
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
    toggle(live.fields, L"rsr", L"Radeon Super Resolution (system-wide)", Group::graphics, rsr);
    if (rsr) live.rsrSupported = read<IADLX3DRadeonSuperResolution, adlx_bool>(rsr, &IADLX3DRadeonSuperResolution::IsSupported);
    // RSR can change other GPUs' graphics settings and displays' Integer Scaling.
    live.fields.back().field.readOnly = true;
    live.fields.back().set = {};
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
    auto& snapshot = live.snapshot;
    snapshot.customResolutionUnavailable = L"Select an active, identified AMD display.";
    snapshot.displayGammaUnavailable = snapshot.customResolutionUnavailable;
    if (displays_ && ok(displays_->GetDisplays(&list)) && list) {
        for (adlx_uint i = list->Begin(); i < list->End(); ++i) {
            IADLXDisplayPtr display;
            if (!ok(list->At(i, &display)) || !display) continue;
            const auto id = read<IADLXDisplay, adlx_size>(display, &IADLXDisplay::UniqueId);
            if (!id) continue;
            Display info;
            info.key = std::to_wstring(*id);
            if (std::ranges::any_of(snapshot.displays, [&](const Display& d) { return d.key == info.key; })) continue;
            info.name = stringFrom(display.GetPtr(), &IADLXDisplay::Name);
            if (const auto port = read<IADLXDisplay, ADLX_DISPLAY_CONNECTOR_TYPE>(display, &IADLXDisplay::ConnectorType))
                info.connector = connectorName(*port);
            if (!ok(display->NativeResolution(&info.width, &info.height))) info.width = info.height = 0;
            info.refresh = read<IADLXDisplay, adlx_double>(display, &IADLXDisplay::RefreshRate).value_or(0);
            if (!std::isfinite(info.refresh) || info.refresh < 0) info.refresh = 0;
            IADLXGPUPtr owner;
            if (ok(display->GetGPU(&owner)) && owner) info.gpu = keyFor(owner);
            info.identity = displayIdentity(display, info.name, info.gpu);
            if (info.name.empty()) info.name = L"Display " + std::to_wstring(i + 1);
            snapshot.displays.push_back(std::move(info));
            handles.push_back(display);
        }
    }
    IADLXDesktopListPtr desktopList;
    if (desktops_ && ok(desktops_->GetDesktops(&desktopList)) && desktopList) {
        bool complete = true;
        std::set<std::wstring> found;
        for (adlx_uint i = desktopList->Begin(); i < desktopList->End(); ++i) {
            IADLXDesktopPtr desktop;
            IADLXDisplayListPtr attached;
            if (!ok(desktopList->At(i, &desktop)) || !desktop || !ok(desktop->GetDisplays(&attached)) || !attached) {
                complete = false;
                continue;
            }
            int width{}, height{};
            if (!ok(desktop->Size(&width, &height))) width = height = 0;
            const auto rotation = read<IADLXDesktop, ADLX_ORIENTATION>(desktop, &IADLXDesktop::Orientation);
            for (adlx_uint j = attached->Begin(); j < attached->End(); ++j) {
                IADLXDisplayPtr monitor;
                if (!ok(attached->At(j, &monitor)) || !monitor) { complete = false; continue; }
                const auto id = read<IADLXDisplay, adlx_size>(monitor, &IADLXDisplay::UniqueId);
                if (!id) { complete = false; continue; }
                const auto keyForMonitor = std::to_wstring(*id);
                const auto match = std::ranges::find(snapshot.displays, keyForMonitor, &Display::key);
                if (match == snapshot.displays.end()) continue;
                match->desktopAttached = true;
                if (!found.insert(keyForMonitor).second) continue;
                match->desktopWidth = width;
                match->desktopHeight = height;
                if (rotation == ORIENTATION_LANDSCAPE) match->orientation = L"Landscape";
                else if (rotation == ORIENTATION_PORTRAIT) match->orientation = L"Portrait";
                else if (rotation == ORIENTATION_LANDSCAPE_FLIPPED) match->orientation = L"Landscape (flipped)";
                else if (rotation == ORIENTATION_PORTRAIT_FLIPPED) match->orientation = L"Portrait (flipped)";
            }
        }
        if (complete) for (auto& monitor : snapshot.displays)
            if (!monitor.desktopAttached) monitor.desktopAttached = false;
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
            v3->GetDynamicRefreshRateControl(chosen, &dynamicRefresh);
            v3->GetFreeSyncColorAccuracy(chosen, &freesyncColor);
        }

        IADLXDisplayPixelFormatPtr format;
        IADLXDisplayHDCPPtr hdcp;
        displays_->GetColorDepth(chosen, &depth);
        displays_->GetPixelFormat(chosen, &format);
        displays_->GetHDCP(chosen, &hdcp);
        if (const auto value = read<IADLXDisplayPixelFormat, ADLX_PIXEL_FORMAT>(format, &IADLXDisplayPixelFormat::GetValue);
            value && *value >= RGB_444_FULL && *value <= YCBCR_420) {
            constexpr const wchar_t* labels[]{L"RGB 4:4:4 Full", L"YCbCr 4:4:4", L"YCbCr 4:2:2", L"RGB 4:4:4 Limited", L"YCbCr 4:2:0"};
            selected->pixelFormat = labels[*value - RGB_444_FULL];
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
            snapshot.displayGammaUnavailable = L"The driver does not expose gamma for this display.";
            if (ok(displays_->GetGamma(chosen, &live.gamma)) && live.gamma) {
                const auto sdr = windowsDisplaysSdr();
                if (sdr != true) {
                    snapshot.displayGammaUnavailable = sdr == false ? L"Gamma adjustment requires all active displays to use SDR." :
                        L"Windows could not confirm SDR for every active display.";
                } else {
                    snapshot.displayGammaUnavailable = L"The driver could not identify a restorable gamma state.";
                    snapshot.displayGamma = readDisplayGamma(live.gamma);
                    if (snapshot.displayGamma) snapshot.displayGammaUnavailable.clear();
                }
            }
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
    if (dynamicRefresh) toggle(live.fields, L"dynamic-refresh", L"Dynamic Refresh Rate Control", Group::display, dynamicRefresh);
    if (freesyncColor) toggle(live.fields, L"freesync-color", L"FreeSync HDR color accuracy", Group::display, freesyncColor);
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
    auto get = [&](auto supports, auto getter) {
        IADLXInterfacePtr object;
        if (tuning_) {
            adlx_bool supported{};
            if (ok(std::invoke(supports, tuning_.GetPtr(), gpu, &supported)) && supported)
                std::invoke(getter, tuning_.GetPtr(), gpu, &object);
        }
        return object;
    };
    using T = IADLXGPUTuningServices;
    auto gfx = get(&T::IsSupportedManualGFXTuning, &T::GetManualGFXTuning);
    auto vram = get(&T::IsSupportedManualVRAMTuning, &T::GetManualVRAMTuning);
    auto fan = get(&T::IsSupportedManualFanTuning, &T::GetManualFanTuning);
    auto power = get(&T::IsSupportedManualPowerTuning, &T::GetManualPowerTuning);
    auto preset = get(&T::IsSupportedPresetTuning, &T::GetPresetTuning);
    auto autoBase = get(&T::IsSupportedAutoTuning, &T::GetAutoTuning);
    using A = IADLXGPUAutoTuning;
    if (auto automatic = query<A>(autoBase); automatic) {
        snapshot.automaticMode = 0;
        const std::array modes{
            std::pair{&A::IsSupportedUndervoltGPU, &A::IsCurrentUndervoltGPU},
            std::pair{&A::IsSupportedOverclockGPU, &A::IsCurrentOverclockGPU},
            std::pair{&A::IsSupportedOverclockVRAM, &A::IsCurrentOverclockVRAM}
        };
        for (size_t i = 0; i < modes.size(); ++i) {
            const auto supported = read<A, adlx_bool>(automatic, modes[i].first);
            if (!supported) { snapshot.automaticMode.reset(); break; }
            if (!*supported) continue;
            const auto active = read<A, adlx_bool>(automatic, modes[i].second);
            if (!active) { snapshot.automaticMode.reset(); break; }
            if (*active) snapshot.automaticMode = static_cast<int>(i + 1);
        }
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
    if (live.preset) {
        for (size_t i = 0; i < std::size(presets); ++i) {
            using PresetInterface = IADLXGPUPresetTuning;
            const auto& presetInfo = presets[i];
            if (read<PresetInterface, adlx_bool>(live.preset, presetInfo.support).value_or(false)) {
                snapshot.presets.emplace_back(static_cast<int>(i), presetInfo.name);
                if (read<PresetInterface, adlx_bool>(live.preset, presetInfo.current).value_or(false))
                    snapshot.currentPreset = static_cast<int>(i);
            }
        }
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
        IADLXGPUListPtr list;
        if (ok(system_->GetGPUs(&list)) && list)
            for (adlx_uint i = list->Begin(); i < list->End(); ++i) {
                IADLXGPUPtr gpu;
                if (ok(list->At(i, &gpu)) && gpu && keyFor(gpu) == key) {
                    metricGpu_ = gpu;
                    break;
                }
            }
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
        return metrics;
    }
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
    return metrics;
}

Operation Driver::Impl::apply(const Edits& edits) {
    auto live = inspect(edits.gpu, edits.display);
    auto fail = [&](std::wstring message) { return Operation{std::move(live.snapshot), std::move(message)}; };
    if (!live.gpu || live.snapshot.gpu != edits.gpu)
        return fail(L"The selected GPU is no longer available.");
    const bool curveChanged = edits.curve != edits.oldCurve;
    bool tuningChanged = curveChanged, graphicsChanged = false, displayChanged = false;
    bool scalingOffVerified = false;
    std::set<std::wstring> seen;
    std::vector<Write> writes;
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
            const auto rsr = value(L"rsr");
            if (rsr == 1) return fail(L"Radeon Super Resolution is active. Disable it in AMD Software before enabling this feature.");
            if (!rsr && live.rsrSupported != false) return fail(L"Radeon Super Resolution could not be read. Refresh before applying.");
        }
        if (targets.contains(L"vsync") && value(L"vsync") != WFVR_ALWAYS_OFF &&
            live.enhancedSyncSupported != false && value(L"enhanced-sync") != 0)
            return fail(L"Turn off Enhanced Sync before changing vertical refresh, or refresh its status when unavailable.");
    }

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
    fs::path pending;
    if (tuningChanged) {
        if (edits.factory != live.snapshot.factory || edits.preset != live.snapshot.currentPreset ||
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
        pending = savePendingRecovery(recoveryFile(data_, edits.gpu), tuningProfile(live.snapshot));
        if (pending.empty())
            return fail(L"Could not save the recovery profile. Tuning was not applied.");
    }
    bool firstCheck = true;
    Snapshot updated;
    auto matches = [&](const Snapshot& current, bool applied, bool preflight = false) {
        if (!sameTarget(current, edits, displayChanged)) return false;
        if (targets.contains(L"color-depth")) {
            const auto before = std::ranges::find(live.snapshot.displays, edits.display, &Display::key);
            const auto after = std::ranges::find(current.displays, edits.display, &Display::key);
            if (before == live.snapshot.displays.end() || after == current.displays.end() || !sameDisplayOutput(*before, *after))
                return false;
        }
        if (tuningChanged && current.curve != (applied && curveChanged ? edits.curve : live.snapshot.curve)) return false;
        if (!applied && tuningChanged && (current.factory != live.snapshot.factory ||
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
    if (!pending.empty()) {
        if (result.applied) {
            if (!MoveFileExW(pending.c_str(), recoveryFile(data_, edits.gpu).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                result.message += L" The recovery snapshot remains in a separate file.";
        } else if (!result.attempted || result.restored) {
            DeleteFileW(pending.c_str());
        } else {
            result.message += L" A separate recovery snapshot was saved.";
        }
    }
    return {std::move(updated), std::move(result.message), result.applied};
}

Operation Driver::Impl::setPreset(const Snapshot& expected, int preset) {
    const auto& gpu = expected.gpu;
    const auto& display = expected.display;
    auto live = inspect(gpu, display);
    auto fail = [&](std::wstring text) { return Operation{std::move(live.snapshot), std::move(text)}; };
    if (!live.gpu || live.snapshot.gpu != gpu || !tuning_) return fail(L"The selected GPU is unavailable.");
    if (preset < -1 || (preset == -1 && !live.snapshot.factory) ||
        (preset >= 0 && (!live.preset || !std::ranges::any_of(live.snapshot.presets,
            [&](const auto& entry) { return entry.first == preset; }))))
        return fail(L"This tuning mode is unavailable.");
    if ((preset == -1 && live.snapshot.factory == true && !live.snapshot.currentPreset &&
         live.snapshot.automaticMode.value_or(0) == 0) || live.snapshot.currentPreset == preset)
        return fail(L"The requested tuning mode is already active.");
    const auto profile = tuningProfile(live.snapshot);
    if (profile != tuningProfile(expected) || live.snapshot.factory != expected.factory ||
        live.snapshot.currentPreset != expected.currentPreset || live.snapshot.automaticMode != expected.automaticMode)
        return fail(L"Tuning values or mode changed in the driver. Review them before continuing.");
    const auto recovery = recoveryFile(data_, gpu);
    const auto pending = savePendingRecovery(recovery, profile);
    if (pending.empty())
        return fail(L"Could not save the recovery profile. Tuning was not changed.");
    const auto current = inspect(gpu, display).snapshot;
    if (current.gpu != gpu || tuningProfile(current) != profile || current.factory != live.snapshot.factory ||
        current.currentPreset != live.snapshot.currentPreset || current.automaticMode != live.snapshot.automaticMode) {
        DeleteFileW(pending.c_str());
        return {current, L"The hardware or tuning state changed before Apply. Review the current values."};
    }
    const auto result = preset == -1 ? tuning_->ResetToFactory(live.gpu)
        : std::invoke(presets[preset].apply, live.preset.GetPtr());
    auto updated = inspect(gpu, display).snapshot;
    const bool verified = updated.gpu == gpu && (preset == -1
        ? updated.factory == true && !updated.currentPreset && updated.automaticMode.value_or(0) == 0
        : updated.currentPreset == preset);
    if (result == ADLX_RESET_NEEDED) return {std::move(updated),
        L"This preset requires an explicit factory reset before retrying. A separate recovery snapshot was saved."};
    if (!ok(result)) return {std::move(updated), L"Driver returned ADLX " + std::to_wstring(result) +
        L". Review the current values. A separate recovery snapshot was saved."};
    if (!verified) return {std::move(updated),
        L"The driver did not confirm the requested tuning mode. A separate recovery snapshot was saved."};
    const bool promoted = MoveFileExW(pending.c_str(), recovery.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    return {std::move(updated), promoted ? L"Tuning mode applied and verified. Recovery profile saved."
        : L"Tuning mode applied and verified. The recovery snapshot remains in a separate file.", true};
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
    if (!sameActiveSignal(expected, live.snapshot) || expected.displayGamma != live.snapshot.displayGamma)
        return fail(L"The display signal or gamma changed. Review the current state before retrying.");
    if (!live.snapshot.displayGamma || !live.gamma)
        return fail(L"Display gamma is unavailable or its previous state cannot be restored.");
    if (desired == *live.snapshot.displayGamma) return fail(L"That gamma is already active.");
    const auto baseline = *live.snapshot.displayGamma;
    const auto preflight = inspect(expected.gpu, expected.display).snapshot;
    if (!sameActiveSignal(expected, preflight) || preflight.displayGamma != baseline)
        return {preflight, L"The display changed before the gamma write. Review the current state."};
    const auto result = writeDisplayGamma(live.gamma, desired);
    auto after = inspect(expected.gpu, expected.display);
    const auto verify = [&](const DisplayGamma& state) {
        return sameActiveSignal(expected, after.snapshot) && after.snapshot.displayGamma == state;
    };
    for (int attempt = 0; attempt < 4 && !verify(desired); ++attempt) {
        Sleep(50);
        after = inspect(expected.gpu, expected.display);
    }
    if (ok(result) && verify(desired)) return {std::move(after.snapshot), L"Display gamma applied and verified.", true};
    const auto failure = ok(result) ? L"The driver did not verify the requested gamma." :
        L"The driver rejected the gamma change (ADLX " + std::to_wstring(result) + L").";
    if (!verify(baseline) && sameActiveSignal(expected, after.snapshot) && after.gamma &&
        windowsDisplaysSdr() == true) {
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

Driver::Driver(bool disabled, fs::path data) : impl_(std::make_unique<Impl>(disabled, std::move(data))) {}
Driver::~Driver() = default;
Snapshot Driver::refresh(const std::wstring& gpu, const std::wstring& display, bool reconnect) {
    return impl_->inspect(gpu, display, reconnect).snapshot;
}
Metrics Driver::sample(const std::wstring& gpu) { return impl_->sample(gpu); }
Operation Driver::apply(const Edits& edits) { return impl_->apply(edits); }
Operation Driver::setPreset(const Snapshot& expected, int preset) {
    return impl_->setPreset(expected, preset);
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

} // namespace at
