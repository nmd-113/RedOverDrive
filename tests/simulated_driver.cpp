#include "driver.h"

#include <windows.h>
#include <atomic>
#include <chrono>
#include <fstream>
#include <thread>

namespace at {
#ifdef REDOVERDRIVE_TEST_GAME_PROTOCOLS
bool launchTestGameProtocol(std::wstring_view uri) {
    std::wstring module(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!length || length >= module.size()) return false;
    module.resize(length);
    const auto directory = std::filesystem::path(module).parent_path();
    const auto launcher = directory / L"TestLauncher.exe";
    auto command = L"\"" + launcher.wstring() + L"\" \"" + std::wstring(uri) + L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(launcher.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, directory.c_str(), &startup, &process)) return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}
#endif

namespace {
constexpr std::wstring_view firstGpu = L"fixture";
constexpr std::wstring_view secondGpu = L"fixture-b";

struct GraphicsState {
    int mode{}, level{1};
    int chill{1}, boost{}, boostResolution{50};
};
}

class Driver::Impl {
public:
    std::filesystem::path data;
    GraphicsState first, second;
    std::wstring secondKey{secondGpu};
    bool multiGpu{};
    int pixelFormat{1};
    std::atomic_int externalChill{1};
    int observedChill{1};
    std::jthread settingsEvents;
};
Driver::Driver(bool disabled, std::filesystem::path data, std::function<void()> settingsChanged)
    : impl_(std::make_unique<Impl>()) {
    impl_->data = std::move(data);
    impl_->multiGpu = std::filesystem::exists(impl_->data / L"multi-gpu");
    if (impl_->multiGpu) {
        impl_->first.chill = 0;
        impl_->second.level = 2;
        if (std::filesystem::exists(impl_->data / L"change-fixture-b-runtime-key")) impl_->secondKey += L"-next";
    }
    const auto source = impl_->data / L"external-chill.txt";
    if (!disabled && settingsChanged && std::filesystem::exists(source)) {
        impl_->settingsEvents = std::jthread([state = impl_.get(), source, notify = std::move(settingsChanged)]
                                             (std::stop_token stop) {
            while (!stop.stop_requested()) {
                int value{};
                if (std::ifstream(source) >> value && (value == 0 || value == 1) &&
                    state->externalChill.exchange(value) != value &&
                    !std::filesystem::exists(source.parent_path() / L"silent-settings-events")) {
                    for (int i = 0; i < 64; ++i) notify();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
            }
        });
    }
}
Driver::~Driver() = default;
Snapshot Driver::refresh(const std::wstring& key, const std::wstring&, bool reconnect,
                         const std::wstring& preferredInstance) {
    if (impl_->settingsEvents.joinable()) {
        const int chill = impl_->externalChill;
        if (impl_->observedChill != chill) impl_->first.chill = impl_->observedChill = chill;
        std::ofstream(impl_->data / L"settings-reads.txt", std::ios::app) << (reconnect ? "reconnect\n" : "read\n");
    }
    Snapshot snapshot;
    snapshot.status = L"Simulated driver";
    Device first{std::wstring(firstGpu), L"fixture-model", L"Fixture GPU"};
    first.instance = L"PCI\\VEN_1002&DEV_0001\\FIXTURE-A";
    first.location = L"PCI bus 3, device 0, function 0";
    first.kind = GpuKind::discrete;
    snapshot.devices.push_back(std::move(first));
    if (impl_->multiGpu && !std::filesystem::exists(impl_->data / L"remove-fixture-b")) {
        Device second{impl_->secondKey, L"fixture-model", L"Fixture GPU"};
        second.instance = L"PCI\\VEN_1002&DEV_0001\\FIXTURE-B";
        second.location = L"PCI bus 7, device 0, function 0";
        second.kind = GpuKind::discrete;
        snapshot.devices.push_back(std::move(second));
    }
    const auto selected = !key.empty() ? std::ranges::find(snapshot.devices, key, &Device::key) :
        !preferredInstance.empty() ? std::ranges::find(snapshot.devices, preferredInstance, &Device::instance) :
        snapshot.devices.size() == 1 ? snapshot.devices.begin() : snapshot.devices.end();
    if (selected == snapshot.devices.end()) return snapshot;
    snapshot.gpu = selected->key;
    snapshot.shaderCache.discoveryResult = 0;
    snapshot.shaderCache.supportResult = 0;
    snapshot.shaderCache.supported = std::filesystem::exists(impl_->data / L"shader-cache-supported");
    const auto& graphics = snapshot.gpu == impl_->secondKey ? impl_->second : impl_->first;
    snapshot.display = L"fixture-display";
    Display screen{snapshot.display, L"Fixture Monitor", snapshot.gpu, L"fixture|edid"};
    screen.desktopAttached = true;
    screen.bitsPerChannel = 8;
    screen.refresh = 144;
    screen.width = screen.desktopWidth = 2560;
    screen.height = screen.desktopHeight = 1440;
    screen.pixelFormatValue = impl_->pixelFormat;
    screen.pixelFormat = impl_->pixelFormat == 1 ? L"RGB 4:4:4 Full" : L"RGB 4:4:4 Limited";
    screen.supportedPixelFormatValues = {1, 4};
    screen.supportedPixelFormats = {L"RGB 4:4:4 Full", L"RGB 4:4:4 Limited"};
    snapshot.displays.push_back(std::move(screen));
    Field mode{L"aa-mode", L"Anti-aliasing mode", L"", Group::graphics, {0, 1, 1}, graphics.mode};
    Field level{L"aa-level", L"Anti-aliasing level", L"", Group::graphics, {1, 4, 1}};
    level.dependency = {L"aa-mode", 1};
    if (graphics.mode) level.value = graphics.level;
    else level.readAfterParentChange = true;
    Field chill{L"chill", L"Radeon Chill", L"", Group::graphics, {0, 1, 1}, graphics.chill, true};
    Field boost{L"boost", L"Radeon Boost", L"", Group::graphics, {0, 1, 1}, graphics.boost, true};
    Field resolution{L"boost-resolution", L"Boost resolution", L"%", Group::graphics, {50, 100, 1}};
    resolution.dependency = {L"boost", 1};
    if (graphics.boost) resolution.value = graphics.boostResolution;
    else resolution.readAfterParentChange = true;
    snapshot.fields = {mode, level, chill, boost, resolution};
    return snapshot;
}
Metrics Driver::sample(const std::wstring& key) {
    Metrics sample{key};
    sample.timeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    sample.values[cpuUsage] = 15.0;
    return sample;
}
void Driver::setTelemetryTracking(bool) {}
Operation Driver::apply(const Edits& edits) {
    auto snapshot = refresh(edits.gpu, edits.display);
    if (edits.gpu.empty() || edits.gpu != snapshot.gpu) return {snapshot, L"Fixture rejected a different GPU."};
    auto& graphics = snapshot.gpu == impl_->secondKey ? impl_->second : impl_->first;
    const auto desired = [&](std::wstring_view key, int baseline) {
        const auto change = std::ranges::find(edits.fields, key, &Change::key);
        return change == edits.fields.end() ? baseline : change->value;
    };
    if (desired(L"chill", graphics.chill) && desired(L"boost", graphics.boost))
        return {snapshot, L"Fixture detected conflicting Chill and Boost."};
    for (const auto& change : edits.fields) {
        const auto field = std::ranges::find(snapshot.fields, change.key, &Field::key);
        if (field == snapshot.fields.end() || field->value != change.expected || !field->accepts(change.value))
            return {snapshot, L"Fixture rejected the baseline or setting."};
    }
    std::wofstream trace(impl_->data / L"writes.txt", std::ios::app);
    for (const auto& change : edits.fields) {
        if (change.value == change.expected) continue;
        if (impl_->multiGpu) trace << edits.gpu << L" ";
        if (change.key == L"aa-mode") graphics.mode = change.value;
        else if (change.key == L"chill") graphics.chill = change.value;
        else if (change.key == L"boost") graphics.boost = change.value;
        else if (change.key == L"boost-resolution") graphics.boostResolution = change.value;
        else if (change.key == L"aa-level" && change.value == 4) {
            trace << L"rejected aa-level 4\n";
            return {refresh(edits.gpu, edits.display), L"Fixture driver rejected the level."};
        } else graphics.level = change.value;
        trace << change.key << L" " << change.value << L"\n";
    }
    // Simulate an executable disappearing after the app checked it and applied the preset.
    if (graphics.mode == 1 && std::filesystem::exists(impl_->data / L"remove-game-before-launch")) {
        std::error_code error;
        std::filesystem::remove(impl_->data.parent_path() / L"TestGame.exe", error);
    }
    return {refresh(edits.gpu, edits.display), L"Changes applied and verified.", true};
}
Operation Driver::setPreset(const Snapshot& snapshot, int) { return {snapshot}; }
Operation Driver::startAutoTuning(const Snapshot& snapshot, AutoTuningMode) { return {snapshot}; }
Operation Driver::resetShaderCache(const std::wstring& gpu, const std::wstring& display) {
    auto snapshot = refresh(gpu, display);
    if (gpu.empty() || snapshot.gpu != gpu || snapshot.shaderCache.supported != true)
        return {std::move(snapshot), L"Reset Shader Cache is unavailable."};
    std::ofstream trace(impl_->data / L"shader-cache-reset.txt", std::ios::app);
    trace << "reset\n";
    trace.close();
    if (!trace) return {std::move(snapshot), L"The simulated reset could not be recorded."};
    return {std::move(snapshot), L"The simulated shader cache was reset.", true};
}
Operation Driver::createCustomResolution(const Snapshot& snapshot, int, int, int) { return {snapshot}; }
Operation Driver::deleteCustomResolution(const Snapshot& snapshot, const CustomResolution&) { return {snapshot}; }
Operation Driver::setDisplayGamma(const Snapshot& snapshot, int) { return {snapshot}; }
Operation Driver::restoreDisplayGamma(const Snapshot& snapshot, const DisplayGamma&) { return {snapshot}; }
Operation Driver::previewPixelFormat(const Snapshot&, int format, const std::function<bool()>& confirm) {
    const int original = impl_->pixelFormat;
    impl_->pixelFormat = format;
    const auto trace = impl_->data / L"pixel-format.txt";
    std::wofstream(trace) << format << L"\n";
    if (confirm()) return {refresh({}, {}), L"Fixture kept the format.", true};
    impl_->pixelFormat = original;
    std::wofstream(trace, std::ios::app) << original << L"\n";
    return {refresh({}, {}), L"Fixture restored the format."};
}
}
