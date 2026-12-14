#include "ui.h"
#include "app_identity.h"

#include <shellapi.h>
#include <objbase.h>
#include <fstream>
#include <sstream>

namespace at {

int probe(const fs::path& file, bool disabled) {
    Driver driver(disabled);
    const auto snapshot = driver.refresh({}, {});
    const auto metrics = driver.sample(snapshot.gpu);
    std::wostringstream out;
    out << L"Status: " << snapshot.status << L"\nADLX: " << snapshot.version << L'\n';
    for (const auto& device : snapshot.devices)
        out << L"GPU: " << device.name << L", driver " << device.driver << L", " << device.memoryMb << L" MB\n";
    for (const auto& display : snapshot.displays)
        out << L"Display: " << display.name << L", " << display.width << L"x" << display.height << L", " << display.refresh << L" Hz, "
            << (display.active() ? L"active" : display.desktopAttached == false ? L"inactive" : L"attachment unavailable") << L'\n';
    out << L"Custom resolutions: ";
    if (snapshot.customResolutionsSupported) out << snapshot.customResolutions.size() << L" saved";
    else out << L"Unavailable. " << snapshot.customResolutionUnavailable;
    out << L'\n';
    if (snapshot.currentResolution) {
        const auto& mode = *snapshot.currentResolution;
        out << L"Current applied mode: " << mode.width << L"x" << mode.height << L" at " << mode.refresh << L" Hz\n";
    }
    out << L"Display gamma: ";
    if (snapshot.displayGamma) out << L"Available (mode " << static_cast<int>(snapshot.displayGamma->mode) << L")";
    else out << L"Unavailable. " << snapshot.displayGammaUnavailable;
    out << L'\n';
    for (const auto& field : snapshot.fields) {
        out << field.key << L": ";
        if (field.value) {
            out << *field.value << L" [";
            if (field.options.empty()) {
                out << field.range.minimum << L", " << field.range.maximum << L", step " << field.range.step;
            } else {
                for (size_t i = 0; i < field.options.size(); ++i)
                    out << (i ? L", " : L"") << field.options[i];
            }
            out << L"]";
            if (field.readOnly) out << L" (status only)";
        }
        else out << L"unavailable";
        out << L'\n';
    }
    out << L"Fan points: " << snapshot.curve.size() << L"\nPresets: " << snapshot.presets.size() << L'\n';
    constexpr const wchar_t* names[] = {L"Usage (%)", L"Temperature (C)", L"Hotspot (C)", L"GPU clock (MHz)",
        L"VRAM clock (MHz)", L"Board power (W)", L"Chip power (W)", L"Fan (RPM)", L"VRAM used (MB)", L"Voltage (mV)"};
    for (size_t i = 0; i < metrics.values.size(); ++i)
        if (metrics.values[i]) out << names[i] << L": " << *metrics.values[i] << L'\n';
    const auto report = out.str();
    const auto length = static_cast<int>(report.size());
    const auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, report.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return 2;
    std::string bytes(static_cast<size_t>(size), '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, report.data(), length, bytes.data(), size, nullptr, nullptr)) return 2;
    std::ofstream output(file, std::ios::binary);
    if (!output.write(bytes.data(), size)) return 2;
    output.close();
    return output ? 0 : 2;
}

} // namespace at

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int command) {
    int count{};
    PWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    bool disabled = false, portable = false;
    at::fs::path output;
    if (args) {
        for (int i = 1; i < count; ++i) {
            std::wstring_view arg = args[i];
            if (arg == L"--no-driver") disabled = true;
            else if (arg == L"--portable") portable = true;
            else if (arg == L"--probe" && i + 1 < count) output = args[++i];
        }
        LocalFree(args);
    }
    if (!output.empty()) return at::probe(output, disabled);
    at::fs::path data;
    if (portable) {
        std::wstring module(32768, L'\0');
        const auto size = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
        if (!size || size >= module.size()) return 2;
        module.resize(size);
        data = at::fs::path(module).parent_path() / L"Data";
    } else data = at::dataFolder();
    // Earlier builds use this lock and can share the same saved data.
    HANDLE instanceLock = CreateMutexW(nullptr, FALSE, L"Local\\AdrenalinTuner.UI.1");
    if (!instanceLock) return 2;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND previous = FindWindowW(at::mainWindowClass, nullptr);
        if (!previous) previous = FindWindowW(L"RDNATuner.Main", nullptr);
        if (!previous) previous = FindWindowW(L"AdrenalinTuner.Main", nullptr);
        if (previous) {
            if (IsIconic(previous)) ShowWindow(previous, SW_RESTORE);
            SetForegroundWindow(previous);
        }
        CloseHandle(instanceLock);
        return 0;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&init);
    int result{};
    {
        at::App app(instance, disabled, std::move(data));
        result = app.show(command);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    CloseHandle(instanceLock);
    return result;
}
