#include "ui.h"
#include "auto_tuning.h"
#include "app_identity.h"

#include <dbt.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <shobjidl.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <ranges>
#include <utility>

namespace at {
namespace {

constexpr int sidebarWidth = 222, headerHeight = 68, footerHeight = 30, editBarHeight = 54;
constexpr int scrollbarWidth = 16, scrollPadding = 6;
constexpr std::array<const wchar_t*, 5> pageNames{L"Home", L"Gaming", L"Performance",
                                                 L"Smart Technology", L"System / Settings"};
constexpr std::array<Glyph, 5> pageIcons{Glyph::home, Glyph::gamepad, Glyph::gauge, Glyph::chip, Glyph::sliders};
constexpr wchar_t bodyClass[] = REDOVERDRIVE_NAME_W L".Content";
constexpr UINT ensureVisible = WM_APP + 2;
constexpr UINT pixelFormatReady = WM_APP + 3;
constexpr UINT driverSettingsChanged = WM_APP + 4;
constexpr UINT_PTR pixelFormatTimer = 4;

LRESULT CALLBACK trackMouse(HWND window, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR wheelScrollsPage) {
    if (wheelScrollsPage && (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL))
        return SendMessageW(GetParent(window), msg, w, l);

    if (msg == WM_ERASEBKGND) {
        RECT area{};
        GetClientRect(window, &area);
        const auto dc = reinterpret_cast<HDC>(w);
        SetDCBrushColor(dc, colors->panel);
        FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        return 1;
    }
    if (msg == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
        TrackMouseEvent(&tracking);
        InvalidateRect(window, nullptr, FALSE);
    } else if (msg == WM_MOUSELEAVE || msg == WM_ENABLE || msg == WM_SETTEXT) {
        InvalidateRect(window, nullptr, FALSE);
    } else if (msg == WM_SETFOCUS && GetParent(window)) {
        PostMessageW(GetParent(window), ensureVisible, 0, reinterpret_cast<LPARAM>(window));
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(window, trackMouse, id);
    }
    return DefSubclassProc(window, msg, w, l);
}

std::wstring windowText(HWND window) {
    const int size = GetWindowTextLengthW(window);
    std::wstring result(size + 1, L'\0');
    result.resize(GetWindowTextW(window, result.data(), size + 1));
    return result;
}

COLORREF blend(COLORREF a, COLORREF b, int percent) {
    auto shift = [&](int left, int right) { return (left * (100 - percent) + right * percent) / 100; };
    return RGB(shift(GetRValue(a), GetRValue(b)), shift(GetGValue(a), GetGValue(b)), shift(GetBValue(a), GetBValue(b)));
}

bool isPresetAction(Style style) {
    return style == Style::includeValue || style == Style::clearValue;
}

bool hasButtonTooltip(Style style, std::wstring_view label) {
    return isPresetAction(style) || (style == Style::iconButton && label.size() > 1);
}

class PaintBuffer {
public:
    PaintBuffer(HDC target, int width, int height) : target_(target) {
        memory_ = CreateCompatibleDC(target);
        if (memory_) bitmap_ = CreateCompatibleBitmap(target, width, height);
        if (bitmap_) {
            const auto previous = SelectObject(memory_, bitmap_);
            if (previous != HGDI_ERROR) previous_ = previous;
        }
    }
    PaintBuffer(const PaintBuffer&) = delete;
    PaintBuffer& operator=(const PaintBuffer&) = delete;
    ~PaintBuffer() {
        if (previous_) SelectObject(memory_, previous_);
        if (bitmap_) DeleteObject(bitmap_);
        if (memory_) DeleteDC(memory_);
    }
    HDC dc() const { return previous_ ? memory_ : target_; }
    void present(const RECT& region) const {
        if (previous_)
            BitBlt(target_, region.left, region.top, region.right - region.left, region.bottom - region.top,
                   memory_, region.left, region.top, SRCCOPY);
    }

private:
    HDC target_{}, memory_{};
    HBITMAP bitmap_{};
    HGDIOBJ previous_{};
};

Gdiplus::Color smoothColor(COLORREF color) {
    return {255, GetRValue(color), GetGValue(color), GetBValue(color)};
}

void drawKeyboardFocus(HDC dc, RECT area, int inset, int stroke) {
    InflateRect(&area, -inset, -inset);
    if (IsRectEmpty(&area)) return;
    const auto pen = CreatePen(PS_SOLID, stroke, colors->text);
    if (!pen) return;
    const auto previousPen = SelectObject(dc, pen);
    const auto previousBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, area.left, area.top, area.right, area.bottom, inset * 3, inset * 3);
    SelectObject(dc, previousBrush);
    SelectObject(dc, previousPen);
    DeleteObject(pen);
}

void smoothSwitch(HDC dc, int width, int height, int diameter, bool active, COLORREF fill, COLORREF outline, COLORREF thumb) {
    using namespace Gdiplus;
    Graphics graphics(dc);
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    const REAL left = 2, top = static_cast<REAL>(height - diameter) / 2;
    const REAL size = static_cast<REAL>(diameter);
    const REAL right = static_cast<REAL>(width) - left;
    GraphicsPath shape;
    shape.AddArc(left, top, size, size, 90, 180);
    shape.AddArc(right - size, top, size, size, 270, 180);
    shape.CloseFigure();
    SolidBrush background(smoothColor(fill)), knob(smoothColor(thumb));
    Pen border(smoothColor(outline));
    graphics.FillPath(&background, &shape);
    graphics.DrawPath(&border, &shape);
    const REAL gap = size / 6, knobSize = size - 2 * gap;
    graphics.FillEllipse(&knob, active ? right - size + gap : left + gap, top + gap, knobSize, knobSize);
}

} // namespace

RECT Canvas::rect(int x, int y, int w, int h) const { return {scale(x), scale(y), scale(x + w), scale(y + h)}; }

void Canvas::box(int x, int y, int w, int h, COLORREF color) const {
    RECT r = rect(x, y, w, h);
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
}

void Canvas::panel(int x, int y, int w, int h, COLORREF fill, COLORREF border, int radius) const {
    const auto brush = CreateSolidBrush(fill);
    const auto pen = CreatePen(PS_SOLID, std::max(1, scale(1)), border);
    const auto oldBrush = SelectObject(dc, brush);
    const auto oldPen = SelectObject(dc, pen);
    RoundRect(dc, scale(x), scale(y), scale(x + w), scale(y + h), scale(radius), scale(radius));
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void Canvas::line(int x1, int y1, int x2, int y2, COLORREF color, int weight) const {
    auto pen = CreatePen(PS_SOLID, std::max(1, scale(weight)), color);
    auto old = SelectObject(dc, pen);
    MoveToEx(dc, scale(x1), scale(y1), nullptr);
    LineTo(dc, scale(x2), scale(y2));
    SelectObject(dc, old);
    DeleteObject(pen);
}

void Canvas::circle(int x, int y, int diameter, COLORREF color) const {
    const auto brush = CreateSolidBrush(color);
    const auto oldBrush = SelectObject(dc, brush);
    const auto oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, scale(x), scale(y), scale(x + diameter), scale(y + diameter));
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(brush);
}

void Canvas::text(std::wstring_view value, int x, int y, int w, int h, Face face, COLORREF color, UINT align) const {
    if (value.empty() || w <= 0 || h <= 0) return;
    RECT area = rect(x, y, w, h);
    const auto old = SelectObject(dc, (*fonts)[static_cast<size_t>(face)]);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    const UINT ellipsis = align & DT_PATH_ELLIPSIS ? 0 : DT_END_ELLIPSIS;
    DrawTextW(dc, value.data(), static_cast<int>(value.size()), &area, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | ellipsis | align);
    SelectObject(dc, old);
}

void Canvas::paragraph(std::wstring_view value, int x, int y, int w, int h, Face face, COLORREF color,
                       bool centerVertically) const {
    if (value.empty() || w <= 0 || h <= 0) return;
    RECT area = rect(x, y, w, h);
    const auto old = SelectObject(dc, (*fonts)[static_cast<size_t>(face)]);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    constexpr UINT flags = DT_WORDBREAK | DT_NOPREFIX;
    const auto length = static_cast<int>(value.size());
    if (centerVertically) {
        RECT measured = area;
        const int textHeight = DrawTextW(dc, value.data(), length, &measured, flags | DT_CALCRECT);
        area.top += std::max(0L, (area.bottom - area.top - textHeight) / 2);
    }
    DrawTextW(dc, value.data(), length, &area, flags | DT_END_ELLIPSIS);
    SelectObject(dc, old);
}

Worker::Worker(HWND receiver, bool disabled, fs::path data) : receiver_(receiver),
    thread_([this, disabled, data = std::move(data)] { loop(disabled, data); }) {}

Worker::~Worker() {
    {
        std::scoped_lock lock(mutex_);
        stop_ = true;
        jobs_.clear();
    }
    signal_.notify_one();
    thread_.join();
}

void Worker::run(Task task, Callback callback) {
    {
        std::scoped_lock lock(mutex_);
        jobs_.emplace_back(std::move(task), std::move(callback));
    }
    signal_.notify_one();
}

void Worker::dispatch() {
    decltype(ready_) completed;
    {
        std::scoped_lock lock(mutex_);
        completed.swap(ready_);
    }
    for (auto& [result, callback] : completed) callback(std::move(result));
}

void Worker::loop(bool disabled, const fs::path& data) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Driver driver(disabled, data, [this] {
            if (!settingsChangeQueued_.exchange(true) && !PostMessageW(receiver_, driverSettingsChanged, 0, 0))
                settingsChangeQueued_ = false;
        });
        for (;;) {
            std::pair<Task, Callback> job;
            {
                std::unique_lock lock(mutex_);
                signal_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
                if (stop_) break;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            auto result = job.first(driver);
            {
                std::scoped_lock lock(mutex_);
                if (stop_) break;
                ready_.emplace_back(std::move(result), std::move(job.second));
            }
            PostMessageW(receiver_, workerMessage, 0, 0);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

App::App(HINSTANCE instance, bool disabled, fs::path data) : instance_(instance), disabled_(disabled), local_(std::move(data)) {
    prefs_ = readPreferences(localFile(L"preferences.atdata"), &preferencesUnreadable_);
    lastMaximized_ = prefs_.maximize;
    const auto library = localFile(L"games.atdata");
    games_ = readLibrary(library, &libraryUnreadable_);
    scanned_ = libraryUnreadable_ || GetFileAttributesW(library.c_str()) != INVALID_FILE_ATTRIBUTES;
    switch (prefs_.startPage) {
    case StartPage::metrics: page_ = Page::performance; break;
    case StartPage::tuning: page_ = Page::performance; tab_ = 1; break;
    case StartPage::gaming: page_ = Page::gaming; break;
    case StartPage::settings: page_ = Page::settings; break;
    case StartPage::home: break;
    }
}

App::~App() {
    stopTrackingGameProcess();
    worker_.reset();
    if (scrollTimer_) CloseHandle(scrollTimer_);
    if (windowIcon_) DestroyIcon(windowIcon_);
    if (captionIcon_) DestroyIcon(captionIcon_);
    for (HFONT font : fonts_) if (font) DeleteObject(font);
    if (editBackground_) DeleteObject(editBackground_);
    if (drawingToken_) Gdiplus::GdiplusShutdown(drawingToken_);
}

int App::show(int command) {
    Gdiplus::GdiplusStartupInput drawing{};
    if (Gdiplus::GdiplusStartup(&drawingToken_, &drawing, nullptr) != Gdiplus::Ok) return 2;
    WNDCLASSEXW root{sizeof(root)};
    root.hInstance = instance_;
    root.lpszClassName = mainWindowClass;
    root.lpfnWndProc = windowProc;
    root.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    root.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(101));
    WNDCLASSEXW body = root;
    body.lpszClassName = bodyClass;
    body.lpfnWndProc = contentProc;
    if (!RegisterClassExW(&root) || !RegisterClassExW(&body)) return 2;
    const UINT initialDpi = GetDpiForSystem();
    dpi_ = initialDpi;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int width = std::min<LONG>(MulDiv(1320, initialDpi, 96), work.right - work.left);
    const int height = std::min<LONG>(MulDiv(890, initialDpi, 96), work.bottom - work.top);
    if (!CreateWindowExW(WS_EX_CONTROLPARENT, mainWindowClass, appName,
                         WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, work.left + (work.right - work.left - width) / 2,
                         work.top + (work.bottom - work.top - height) / 2, width, height,
                         nullptr, nullptr, instance_, this)) return 2;
    ShowWindow(hwnd_, prefs_.maximize && command != SW_SHOWMINIMIZED ? SW_SHOWMAXIMIZED : command);
    UpdateWindow(hwnd_);
    refresh();
    if (page_ == Page::gaming && prefs_.scanSteamOnOpen && !scanned_) discoverGames();
    MSG msg{};
    for (;;) {
        if (scrollFramePending_) {
            const DWORD ready = MsgWaitForMultipleObjectsEx(1, &scrollTimer_, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (ready == WAIT_OBJECT_0) {
                drawScrollFrame();
                continue;
            }
            if (ready != WAIT_OBJECT_0 + 1) {
                scroll(static_cast<int>(std::lround(scrollTarget_)));
                continue;
            }
            if (!PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) continue;
        } else if (GetMessageW(&msg, nullptr, 0, 0) == -1) return 2;
        if (msg.message == WM_QUIT) return static_cast<int>(msg.wParam);
        const bool keyboard = msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN;
        const bool pointer = msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN ||
            msg.message == WM_MBUTTONDOWN || msg.message == WM_XBUTTONDOWN;
        if ((keyboard || pointer) && keyboardFocus_ != keyboard && (msg.hwnd == hwnd_ || IsChild(hwnd_, msg.hwnd))) {
            keyboardFocus_ = keyboard;
            if (const HWND focused = GetFocus(); focused && IsChild(hwnd_, focused))
                InvalidateRect(focused, nullptr, FALSE);
        }
        if (scrollFramePending_ && (msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN ||
                                    msg.message == WM_MBUTTONDOWN || msg.message == WM_KEYDOWN))
            stopScrollAnimation();
        if (msg.message == WM_KEYDOWN && (msg.wParam == VK_PRIOR || msg.wParam == VK_NEXT) &&
            (msg.hwnd == hwnd_ || IsChild(hwnd_, msg.hwnd))) {
            wchar_t name[32]{};
            if (!GetClassNameW(msg.hwnd, name, static_cast<int>(std::size(name))) ||
                std::wstring_view(name) != TRACKBAR_CLASSW) {
                scroll(scroll_ + (msg.wParam == VK_PRIOR ? -viewportHeight_ : viewportHeight_));
                continue;
            }
        }
        if (!IsDialogMessageW(hwnd_, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

void App::setup() {
    dpi_ = GetDpiForWindow(hwnd_);
    windowIcons();
    scrollTimer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                        TIMER_MODIFY_STATE | SYNCHRONIZE);
    if (!scrollTimer_)
        scrollTimer_ = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_MODIFY_STATE | SYNCHRONIZE);
    fonts();
    viewport_ = CreateWindowExW(WS_EX_CONTROLPARENT, bodyClass, L"Page content",
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0, 0, hwnd_, nullptr, instance_, this);
    tooltip_ = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd_, nullptr, instance_, nullptr);
    if (tooltip_) {
        SetWindowTheme(tooltip_, L"", L"");
        SendMessageW(tooltip_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_[0]), FALSE);
    }
    applyTheme();
    notice_ = L"Connecting to the AMD driver…";
    worker_ = std::make_unique<Worker>(hwnd_, disabled_, local_);
}

void App::applyTheme() {
    const auto* next = prefs_.lightTheme ? &lightPalette : &darkPalette;
    if (editBackground_ && colors == next) return;
    const auto brush = CreateSolidBrush(next->raised);
    if (!brush) return;
    const auto previous = std::exchange(editBackground_, brush);
    colors = next;
    if (previous) DeleteObject(previous);

    const BOOL dark = next == &darkPalette;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd_, DWMWA_CAPTION_COLOR, &colors->sidebar, sizeof(COLORREF));
    DwmSetWindowAttribute(hwnd_, DWMWA_TEXT_COLOR, &colors->text, sizeof(COLORREF));
    if (tooltip_) {
        SendMessageW(tooltip_, TTM_POP, 0, 0);
        SendMessageW(tooltip_, TTM_SETTIPBKCOLOR, colors->raised, 0);
        SendMessageW(tooltip_, TTM_SETTIPTEXTCOLOR, colors->text, 0);
    }
    // Include native edit borders and the caption in the repaint when changing theme.
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN | RDW_NOERASE);
}

void App::windowIcons() {
    const auto setIcon = [&](HICON& current, WPARAM kind, int width, int height) {
        const auto next = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(101), IMAGE_ICON,
            GetSystemMetricsForDpi(width, dpi_), GetSystemMetricsForDpi(height, dpi_), 0));
        if (!next) return;
        const auto previous = std::exchange(current, next);
        SendMessageW(hwnd_, WM_SETICON, kind, reinterpret_cast<LPARAM>(next));
        if (previous) DestroyIcon(previous);
    };
    setIcon(windowIcon_, ICON_BIG, SM_CXICON, SM_CYICON);
    setIcon(captionIcon_, ICON_SMALL, SM_CXSMICON, SM_CYSMICON);
}

void App::fonts() {
    constexpr int sizes[]{13, 11, 12, 28, 18, 28, 16};
    constexpr int weights[]{FW_NORMAL, FW_NORMAL, FW_SEMIBOLD, FW_SEMIBOLD, FW_SEMIBOLD, FW_SEMIBOLD, FW_BOLD};
    std::array<HFONT, 7> before = fonts_;
    for (size_t i = 0; i < fonts_.size(); ++i)
        fonts_[i] = CreateFontW(-px(sizes[i]), 0, 0, 0, weights[i], FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    for (const auto& [key, c] : controls_) SendMessageW(c.hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_[0]), FALSE);
    if (tooltip_) SendMessageW(tooltip_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_[0]), FALSE);
    for (HFONT old : before) if (old) DeleteObject(old);
}

LRESULT CALLBACK App::windowProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto* app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        app->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!app) return DefWindowProcW(hwnd, msg, w, l);
    switch (msg) {
    case WM_CREATE:
        app->setup();
        return app->viewport_ ? 0 : -1;
    case WM_PAINT: app->render(hwnd, true); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(l);
        const UINT dpi = app->dpi_;
        limits->ptMinTrackSize = {MulDiv(880, dpi, 96), MulDiv(580, dpi, 96)};
        MONITORINFO monitor{sizeof(monitor)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
            limits->ptMinTrackSize.y = std::min(limits->ptMinTrackSize.y, monitor.rcWork.bottom - monitor.rcWork.top);
        return 0;
    }
    case WM_SIZE:
        app->stopScrollAnimation();
        if (w != SIZE_MINIMIZED && app->viewport_) {
            if (IsWindowVisible(hwnd)) app->lastMaximized_ = IsZoomed(hwnd) != FALSE;
            app->sync();
        }
        app->updateTimer();
        app->updateHardwareRefreshTimer();
        return 0;
#ifdef REDOVERDRIVE_TEST_GAME_PROTOCOLS
    case WM_APP + 42: {
        // Exercise the real DPI change handler in the simulated-driver UI tests.
        RECT suggested{};
        GetWindowRect(hwnd, &suggested);
        suggested.right = suggested.left + LOWORD(l);
        suggested.bottom = suggested.top + HIWORD(l);
        SendMessageW(hwnd, WM_DPICHANGED, MAKELONG(w, w), reinterpret_cast<LPARAM>(&suggested));
        return 1;
    }
#endif
    case WM_DPICHANGED: {
        app->dpi_ = HIWORD(w);
        app->fonts();
        app->windowIcons();
        const auto* r = reinterpret_cast<RECT*>(l);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        app->sync();
        return 0;
    }
    case WM_DEVICECHANGE:
        if (w != DBT_DEVNODES_CHANGED) return DefWindowProcW(hwnd, msg, w, l);
        app->refreshAfterHardwareChange();
        return TRUE;
    case WM_DISPLAYCHANGE:
        app->refreshAfterHardwareChange();
        return 0;
    case WM_POWERBROADCAST:
        if (w != PBT_APMRESUMEAUTOMATIC) return DefWindowProcW(hwnd, msg, w, l);
        app->refreshAfterHardwareChange();
        return TRUE;
    case WM_ENABLE:
        app->updateHardwareRefreshTimer();
        return 0;
    case WM_MOUSEWHEEL: return SendMessageW(app->viewport_, msg, w, l);
    case WM_COMMAND: app->command(reinterpret_cast<HWND>(l), HIWORD(w)); return 0;
    case WM_NOTIFY: {
        const auto& header = *reinterpret_cast<NMHDR*>(l);
        if (header.hwndFrom == app->tooltip_ && header.code == TTN_GETDISPINFOW) {
            auto& tip = *reinterpret_cast<NMTTDISPINFOW*>(l);
            const auto label = windowText(reinterpret_cast<HWND>(header.idFrom));
            wcsncpy_s(tip.szText, label.c_str(), _TRUNCATE);
            return 0;
        }
        break;
    }
    case WM_MEASUREITEM: {
        auto& item = *reinterpret_cast<MEASUREITEMSTRUCT*>(l);
        if (item.CtlType != ODT_MENU) break;
        app->measureMenuItem(item);
        return TRUE;
    }
    case WM_DRAWITEM: {
        auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(l);
        if (item.CtlType == ODT_MENU) app->drawMenuItem(item);
        else app->drawButton(item);
        return TRUE;
    }
    case WM_CTLCOLORBTN: {
        const auto dc = reinterpret_cast<HDC>(w);
        SetBkColor(dc, colors->sidebar);
        SetDCBrushColor(dc, colors->sidebar);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case workerMessage: app->worker_->dispatch(); return 0;
    case driverSettingsChanged:
        app->worker_->acknowledgeSettingsChange();
        app->refreshAfterSettingsChange();
        return 0;
    case WM_ENDSESSION:
        if (w) {
            app->answerPixelFormatPreview(false);
            app->saveWindowState();
        }
        return 0;
    case pixelFormatReady:
        if (app->pixelFormatPreview_) {
            {
                std::scoped_lock lock(app->pixelFormatPreview_->mutex);
                app->pixelFormatDeadline_ = app->pixelFormatPreview_->deadline;
            }
            if (app->pixelFormatCanBeConfirmed()) {
                SetTimer(hwnd, pixelFormatTimer, 200, nullptr);
                app->notify(L"Keep the pixel format if the image looks correct.");
                app->sync(false);
            }
        }
        return 0;
    case WM_ACTIVATEAPP:
        if (!w) app->stopScrollAnimation();
        // Some driver installations do not send events for changes made by another application.
        if (w && app->device()) app->refreshAfterSettingsChange();
        app->updateTimer();
        if (w) app->measure();
        return 0;
    case WM_TIMER:
        if (w == pixelFormatTimer) {
            if (!app->pixelFormatCanBeConfirmed()) KillTimer(hwnd, pixelFormatTimer);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (w == monitorTimer) app->measure();
        if (w == gameExitTimer) app->checkGameProcess();
        if (w == hardwareRefreshTimer && app->hardwareRefreshArmed_) {
            if (GetCapture()) return 0;
            KillTimer(hwnd, hardwareRefreshTimer);
            app->hardwareRefreshArmed_ = false;
            if (app->hardwareRefreshReady()) app->refresh(app->hardwareRefreshPending_, {}, {}, true);
        }
        return 0;
    case WM_CLOSE:
        if (app->pixelFormatPreview_) {
            app->answerPixelFormatPreview(false);
            return 0;
        }
        if (app->busy_) { app->notify(L"Wait for the current hardware operation to finish."); return 0; }
        if (!app->leaveDraft()) return 0;
        if (!app->gameGraphicsRestore_.empty() && MessageBoxW(hwnd,
            L"Closing keeps the current game graphics settings and ends restoration for this session. Close RedOverDrive?",
            appName, MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES) return 0;
        if (!app->recordedMetrics_.empty()) {
            const auto response = MessageBoxW(hwnd, L"Save the recorded metrics before closing?", appName,
                                              MB_ICONQUESTION | MB_YESNOCANCEL | MB_DEFBUTTON1);
            if (response == IDCANCEL || (response == IDYES && !app->saveMetricsLog())) return 0;
        }
        app->saveWindowState();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        app->stopScrollAnimation();
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

LRESULT CALLBACK App::contentProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!app) return DefWindowProcW(window, msg, w, l);
    switch (msg) {
    case WM_PAINT: app->render(window, false); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_COMMAND: app->command(reinterpret_cast<HWND>(l), HIWORD(w)); return 0;
    case WM_DRAWITEM: app->drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(l)); return TRUE;
    case WM_NOTIFY: return app->drawTrackbar(*reinterpret_cast<NMHDR*>(l));
    case WM_HSCROLL: app->command(reinterpret_cast<HWND>(l), BN_CLICKED); return 0;
    case WM_CTLCOLORBTN: {
        const auto dc = reinterpret_cast<HDC>(w);
        SetBkColor(dc, colors->panel);
        SetDCBrushColor(dc, colors->panel);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        SetTextColor(reinterpret_cast<HDC>(w), IsWindowEnabled(reinterpret_cast<HWND>(l)) ? colors->text : colors->subtle);
        SetBkColor(reinterpret_cast<HDC>(w), colors->raised);
        return reinterpret_cast<LRESULT>(app->editBackground_);
    case WM_MOUSEWHEEL:
        app->wheelScroll(GET_WHEEL_DELTA_WPARAM(w));
        return 0;
    case WM_VSCROLL:
        switch (LOWORD(w)) {
        case SB_LINEUP: app->scroll(app->scroll_ - 28); break;
        case SB_LINEDOWN: app->scroll(app->scroll_ + 28); break;
        case SB_PAGEUP: app->scroll(app->scroll_ - app->viewportHeight_); break;
        case SB_PAGEDOWN: app->scroll(app->scroll_ + app->viewportHeight_); break;
        case SB_TOP: app->scroll(0); break;
        case SB_BOTTOM: app->scroll(app->totalHeight_); break;
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (app->totalHeight_ > app->viewportHeight_ && app->dp(GET_X_LPARAM(l)) >= app->layoutWidth_) {
            const int y = app->dp(GET_Y_LPARAM(l)), thumb = app->thumbY();
            app->scrollDrag_ = (y >= thumb && y < thumb + app->thumbSize()) ? y - thumb : app->thumbSize() / 2;
            SetCapture(window);
            app->dragScrollbar(y);
            return 0;
        }
        break;
    case WM_MOUSEMOVE:
        if (app->scrollDrag_ >= 0) { app->dragScrollbar(app->dp(GET_Y_LPARAM(l))); return 0; }
        break;
    case WM_LBUTTONUP:
        if (app->scrollDrag_ >= 0) {
            app->dragScrollbar(app->dp(GET_Y_LPARAM(l)));
            app->scrollDrag_ = -1;
            ReleaseCapture();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED: app->scrollDrag_ = -1; return 0;
    case ensureVisible: {
        HWND child = reinterpret_cast<HWND>(l);
        RECT r{};
        if (GetFocus() != child || !GetWindowRect(child, &r)) return 0;
        MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&r), 2);
        if (r.top < 0) app->scroll(app->scroll_ + app->dp(r.top) - 8);
        else if (r.bottom > app->px(app->viewportHeight_))
            app->scroll(app->scroll_ + app->dp(r.bottom) - app->viewportHeight_ + 8);
        return 0;
    }
    default: break;
    }
    return DefWindowProcW(window, msg, w, l);
}

void App::render(HWND window, bool shell) {
    PAINTSTRUCT paint{};
    HDC target = BeginPaint(window, &paint);
    RECT r{};
    GetClientRect(window, &r);
    if (target && r.right > 0 && r.bottom > 0) {
        const PaintBuffer buffer(target, r.right, r.bottom);
        Canvas canvas{buffer.dc(), dpi_, &fonts_};
        canvas.box(0, 0, dp(r.right) + 1, dp(r.bottom) + 1, colors->background);
        if (shell) drawShell(&canvas);
        else {
            layout(&canvas);
            if (totalHeight_ > viewportHeight_) {
                canvas.panel(layoutWidth_ + 3, scrollPadding, 5, viewportHeight_ - scrollPadding * 2,
                             colors->panel, colors->panel, 5);
                canvas.panel(layoutWidth_ + 2, thumbY(), 7, thumbSize(), colors->subtle, colors->subtle, 6);
            }
        }
        buffer.present(paint.rcPaint);
    }
    EndPaint(window, &paint);
}

void App::drawShell(const Canvas* c) {
    RECT r{};
    GetClientRect(hwnd_, &r);
    const int w = dp(r.right), h = dp(r.bottom);
    if (c) {
        c->box(0, 0, sidebarWidth, h, colors->sidebar);
        c->box(sidebarWidth, 0, w - sidebarWidth, headerHeight, colors->sidebar);
        c->line(sidebarWidth - 1, 0, sidebarWidth - 1, h, colors->line);
        c->line(sidebarWidth, headerHeight - 1, w, headerHeight - 1, colors->line);
        if (windowIcon_) DrawIconEx(c->dc, c->scale(18), c->scale((headerHeight - 32) / 2), windowIcon_,
                                    c->scale(32), c->scale(32), 0, nullptr, DI_NORMAL);
        c->text(appName, 60, 0, 151, headerHeight, Face::brand);
        c->text(L"Selected GPU", w - 461, 16, 104, 36, Face::label, colors->muted, DT_RIGHT);
        const int footerY = h - footerHeight;
        constexpr int versionWidth = 90, sidePadding = 24;
        c->line(0, footerY, w, footerY, colors->line);
        c->box(0, footerY + 1, w, footerHeight - 1, colors->sidebar);
        if (!notice_.empty() || !device()) {
            const auto& message = notice_.empty() ? snapshot_.status : notice_;
            c->paragraph(message, sidePadding, footerY + 1, w - versionWidth - sidePadding * 2 - 12,
                         footerHeight - 2, Face::secondary, colors->muted, true);
        }
        c->text(L"v" REDOVERDRIVE_VERSION_W, w - sidePadding - versionWidth, footerY + 1, versionWidth,
                footerHeight - 1, Face::secondary, colors->muted, DT_RIGHT);
        if (hasEditBar()) drawEditBar(c);
    }
    for (size_t i = 0; i < pageNames.size(); ++i) {
        const auto page = static_cast<Page>(i);
        button(L"nav" + std::to_wstring(i), pageNames[i], 11, 88 + 48 * static_cast<int>(i), 199, 42,
               [this, page] { navigate(page); }, page_ == page ? Style::selected : Style::nav, true, pageIcons[i]);
    }
    const auto* current = device();
    const auto gpuCaption = current ? gpuLabel(*current) : snapshot_.devices.empty() ?
        (busy_ ? L"Detecting GPU…" : L"No AMD GPU") : L"Select GPU";
    button(L"gpu", gpuCaption, w - 344, 16, 224, 36, [this] {
        std::vector<std::wstring> names;
        int selected = -1;
        for (const auto& gpu : snapshot_.devices) {
            if (gpu.key == snapshot_.gpu) selected = static_cast<int>(names.size());
            names.push_back(gpuLabel(gpu, true));
        }
        choose(controls_.at(L"gpu").hwnd, names, selected, [this](size_t i) {
            if (snapshot_.devices[i].key != snapshot_.gpu && leaveDraft())
                refresh(false, snapshot_.devices[i].key);
        });
    }, Style::normal, !busy_ && !snapshot_.devices.empty() && (!current || snapshot_.devices.size() > 1),
       !snapshot_.devices.empty() && (!current || snapshot_.devices.size() > 1) ? Glyph::chevronDown : Glyph::chip);
    button(L"refresh", L"Refresh", w - 110, 16, 86, 36,
        [this] { if (leaveDraft()) refresh(true); }, Style::normal, !busy_, Glyph::refresh);
}

bool App::hasEditBar() const {
    return tuningPage() || gameProfilePage() || (page_ == Page::gaming && tab_ == 1) || displayPage();
}

bool App::canSubmitEdits() const {
    if (busy_ || draft_.empty()) return false;
    if (gameProfilePage()) return !libraryUnreadable_;
    if (page_ != Page::settings) return device() != nullptr;
    const auto* screen = display();
    if (!screen || !screen->canConfigure()) return false;
    if (resolutionsPage()) return snapshot_.customResolutionsSupported && customResolutionDraft().has_value();
    return device() && std::ranges::any_of(draft_, [](const auto& entry) { return entry.first.starts_with(L"value/"); });
}

void App::drawEditBar(const Canvas* c) {
    RECT r{};
    GetClientRect(hwnd_, &r);
    const int w = dp(r.right), y = dp(r.bottom) - footerHeight - editBarHeight;
    if (c) {
        c->box(sidebarWidth, y, w - sidebarWidth, editBarHeight, colors->sidebar);
        c->line(sidebarWidth, y, w, y, colors->line);
        const auto now = std::chrono::steady_clock::now();
        const auto status = pixelFormatDeadline_ > now ?
            L"Reverting in " + std::to_wstring(std::chrono::ceil<std::chrono::seconds>(pixelFormatDeadline_ - now).count()) + L" s" :
            pixelFormatPreview_ ? L"Checking pixel format…" :
            busy_ ? L"Working…" : draft_.empty() ? L"No pending changes" :
            gameProfilePage() ? L"Unsaved profile changes" :
            settingsRefreshPending_ ? L"Refresh pending · edits kept" :
            displayPage() && draft_.size() == 1 && draft_.contains(L"display-gamma") ? L"Gamma change pending" : L"Unapplied changes";
        c->text(status, sidebarWidth + 26, y, w - sidebarWidth - 277, editBarHeight, Face::label,
                draft_.empty() ? colors->muted : colors->accent);
        return;
    }
    if (pixelFormatPreview_) {
        const bool available = pixelFormatCanBeConfirmed();
        button(L"editbar-pixel-revert", L"Revert Format", w - 266, y + 9, 118, 36,
            [this] { answerPixelFormatPreview(false); }, Style::normal, available);
        button(L"editbar-pixel-keep", L"Keep Format", w - 146, y + 9, 122, 36,
            [this] { answerPixelFormatPreview(true); }, Style::accent, available, Glyph::check);
        return;
    }
    button(L"editbar-discard", L"Discard", w - 252, y + 9, 96, 36, [this] { discard(); },
           Style::normal, !busy_ && !draft_.empty());
    const wchar_t* submit = gameProfilePage() ? L"Save Profile" : resolutionsPage() ? L"Add Mode" : L"Apply";
    button(L"editbar-submit", submit, w - 146, y + 9, 122, 36, [this] {
        if (gameProfilePage()) saveGame(*selectedGame_);
        else if (resolutionsPage()) addCustomResolution();
        else apply();
    }, Style::accent, canSubmitEdits(), resolutionsPage() ? Glyph::plus : Glyph::check);
}

void App::updateEditBar() {
    const auto submit = controls_.find(L"editbar-submit");
    if (submit == controls_.end()) return;
    EnableWindow(controls_.at(L"editbar-discard").hwnd, !busy_ && !draft_.empty());
    EnableWindow(submit->second.hwnd, canSubmitEdits());
    if (const auto gamma = controls_.find(L"apply-gamma"); gamma != controls_.end())
        EnableWindow(gamma->second.hwnd, canApplyDisplayGamma());
    updateGameGraphicsActions();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::layout(const Canvas* canvas) {
    const int width = layoutWidth_;
    int total{};
    const int saved = canvas ? SaveDC(canvas->dc) : 0;
    if (canvas) SetViewportOrgEx(canvas->dc, 0, -px(scroll_), nullptr);
    switch (page_) {
    case Page::home: total = home(canvas, width); break;
    case Page::gaming: total = gaming(canvas, width); break;
    case Page::performance: total = performance(canvas, width); break;
    case Page::smart: total = smart(canvas, width); break;
    case Page::settings: total = settings(canvas, width); break;
    }
    if (saved) RestoreDC(canvas->dc, saved);
    if (building_) totalHeight_ = total;
}

void App::sync(bool shell, bool scrollingList) {
    if (!viewport_ || building_) return;
    for (auto& [key, c] : controls_)
        c.seen = !shell && GetParent(c.hwnd) == hwnd_ && (scrollingList || !key.starts_with(L"editbar-"));
    building_ = true;
    shellLayout_ = true;
    if (shell) drawShell(nullptr);
    shellLayout_ = false;
    RECT r{}, body{};
    GetClientRect(hwnd_, &r);
    GetWindowRect(viewport_, &body);
    MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&body), 2);
    const LONG width = std::max(0L, r.right - px(sidebarWidth));
    const LONG height = std::max(0L, r.bottom - px(headerHeight + footerHeight + (hasEditBar() ? editBarHeight : 0)));
    if (body.left != px(sidebarWidth) || body.top != px(headerHeight) ||
        width != body.right - body.left || height != body.bottom - body.top)
        SetWindowPos(viewport_, HWND_BOTTOM, px(sidebarWidth), px(headerHeight), width, height,
                     SWP_NOACTIVATE | SWP_NOREDRAW | SWP_NOCOPYBITS);
    GetClientRect(viewport_, &r);
    viewportHeight_ = dp(r.bottom);
    layoutWidth_ = std::max(dp(r.right) - scrollbarWidth, 360);
    layout(nullptr);
    const int clamped = std::clamp(scroll_, 0, scrollLimit());
    if (clamped != scroll_) {
        scroll_ = clamped;
        stopScrollAnimation();
        for (auto& [key, c] : controls_)
            if (GetParent(c.hwnd) == viewport_) c.seen = false;
        layout(nullptr);
    }
    shellLayout_ = true;
    if (!scrollingList && hasEditBar()) drawEditBar(nullptr);
    shellLayout_ = building_ = false;
    for (auto it = controls_.begin(); it != controls_.end();) {
        if (!it->second.seen) {
            if (hasButtonTooltip(it->second.style, windowText(it->second.hwnd))) setButtonTooltip(it->second.hwnd, false);
            DestroyWindow(it->second.hwnd);
            it = controls_.erase(it);
        } else ++it;
    }
    if (!scrollingList) {
        updateEditBar();
        updateHardwareRefreshTimer();
    }
    RedrawWindow(scrollingList ? viewport_ : hwnd_, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_NOERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void App::scroll(int value) {
    moveScroll(value);
    stopScrollAnimation();
}

void App::jumpToSection(int y) {
    scroll(y - 12);
    if (!keyboardFocus_) {
        // Release focus from the shortcut so its queued visibility check cannot undo this jump.
        SetFocus(viewport_);
        return;
    }
    const Control* first = nullptr;
    for (const auto& [key, control] : controls_) {
        const auto& bounds = control.bounds;
        if (GetParent(control.hwnd) != viewport_ || !IsWindowEnabled(control.hwnd) ||
            bounds.top < y || bounds.bottom > scroll_ + viewportHeight_) continue;
        if (!first || std::pair{bounds.top, bounds.left} < std::pair{first->bounds.top, first->bounds.left})
            first = &control;
    }
    SetFocus(first ? first->hwnd : viewport_);
}

void App::wheelScroll(int delta) {
    if (scrollDrag_ >= 0) return;
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    const double amount = lines == WHEEL_PAGESCROLL ? viewportHeight_ : 20.0 * lines;
    const double target = std::clamp(scrollTarget_ - delta * amount / WHEEL_DELTA, 0.0, static_cast<double>(scrollLimit()));
    if (target == scrollTarget_) return;
    scrollTarget_ = target;
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    if (!animate || !scrollTimer_) {
        // Keep the fractional remainder for high-resolution wheels.
        stopScrollAnimation();
        moveScroll(static_cast<int>(std::lround(target)));
        scrollTarget_ = target;
        return;
    }
    scrollFrom_ = scroll_;
    scrollStarted_ = std::chrono::steady_clock::now();
    if (!scrollFramePending_) {
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof(monitor);
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        const auto output = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        const DWORD refresh = GetMonitorInfoW(output, &monitor) && EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) &&
            mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 60;
        scrollInterval_ = std::chrono::microseconds(1'000'000 / std::clamp(refresh, 30UL, 240UL));
        scheduleScrollFrame(scrollStarted_);
    }
}

void App::drawScrollFrame() {
    const auto now = std::chrono::steady_clock::now();
    constexpr auto duration = std::chrono::milliseconds(125);
    const double progress = std::clamp(std::chrono::duration<double>(now - scrollStarted_) / duration, 0.0, 1.0);
    const double remaining = 1.0 - progress;
    const double position = scrollTarget_ + (scrollFrom_ - scrollTarget_) * remaining * remaining * remaining;
    moveScroll(static_cast<int>(std::lround(position)));
    if (progress < 1.0 && scroll_ != std::lround(scrollTarget_)) scheduleScrollFrame(now);
    else scrollFramePending_ = false;
}

void App::scheduleScrollFrame(std::chrono::steady_clock::time_point frameStart) {
    using namespace std::chrono;
    const auto delay = std::max(microseconds(500), duration_cast<microseconds>(frameStart + scrollInterval_ - steady_clock::now()));
    LARGE_INTEGER due{};
    due.QuadPart = -delay.count() * 10;
    scrollFramePending_ = SetWaitableTimer(scrollTimer_, &due, 0, nullptr, nullptr, FALSE) != FALSE;
    if (!scrollFramePending_) moveScroll(static_cast<int>(std::lround(scrollTarget_)));
}

void App::stopScrollAnimation() {
    if (scrollFramePending_) CancelWaitableTimer(scrollTimer_);
    scrollFramePending_ = false;
    scrollTarget_ = scroll_;
}

void App::moveScroll(int value) {
    const int next = std::clamp(value, 0, scrollLimit());
    if (next == scroll_) return;
    if (tooltip_ && IsWindowVisible(tooltip_)) SendMessageW(tooltip_, TTM_POP, 0, 0);
    const int oldListStart = listScrollStart();
    scroll_ = next;
    // Both virtual lists mount a buffer beyond the viewport for the next few frames.
    if (listScrollStart() != oldListStart && ((page_ == Page::gaming && tab_ == 0) || resolutionsPage())) {
        sync(false, true);
        return;
    }
    const int offset = px(scroll_);
    auto shift = [&](HDWP batch) {
        constexpr UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW | SWP_NOCOPYBITS;
        for (const auto& [key, c] : controls_) {
            if (GetParent(c.hwnd) != viewport_) continue;
            const int left = px(c.bounds.left);
            const int top = px(c.bounds.top) - offset;
            const int width = px(c.bounds.right) - left;
            const int height = px(c.bounds.bottom) - px(c.bounds.top);
            if (batch) {
                batch = DeferWindowPos(batch, c.hwnd, nullptr, left, top, width, height, flags);
                if (!batch) return false;
            } else {
                SetWindowPos(c.hwnd, nullptr, left, top, width, height, flags);
            }
        }
        return !batch || EndDeferWindowPos(batch) != FALSE;
    };
    const auto batch = BeginDeferWindowPos(static_cast<int>(controls_.size()));
    if (!shift(batch)) shift(nullptr);
    RedrawWindow(viewport_, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

int App::thumbSize() const {
    const int track = std::max(1, viewportHeight_ - scrollPadding * 2);
    return std::min(track, std::max(30, MulDiv(track, viewportHeight_, std::max(totalHeight_, 1))));
}

int App::thumbY() const {
    return scrollPadding + MulDiv(scroll_, std::max(0, viewportHeight_ - scrollPadding * 2 - thumbSize()),
                                  std::max(1, totalHeight_ - viewportHeight_));
}

void App::dragScrollbar(int y) {
    const int span = std::max(1, viewportHeight_ - scrollPadding * 2 - thumbSize());
    scroll(MulDiv(std::clamp(y - scrollDrag_ - scrollPadding, 0, span), totalHeight_ - viewportHeight_, span));
}

void App::notify(std::wstring message) {
    notice_ = std::move(message);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

HWND App::control(std::wstring key, const wchar_t* type, DWORD style, int x, int y, int w, int h) {
    HWND parent = shellLayout_ ? hwnd_ : viewport_;
    auto [it, inserted] = controls_.try_emplace(std::move(key));
    auto& c = it->second;
    if (inserted) {
        c.hwnd = CreateWindowExW(0, type, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 0, 0,
                               parent, nullptr, instance_, nullptr);
        if (!c.hwnd) { controls_.erase(it); return nullptr; }
        SendMessageW(c.hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_[0]), FALSE);
        const bool isSlider = std::wstring_view(type) == TRACKBAR_CLASSW;
        SetWindowSubclass(c.hwnd, trackMouse, 1, isSlider);
    }
    c.seen = true;
    c.bounds = {x, y, x + w, y + h};
    const int top = px(y) - (shellLayout_ ? 0 : px(scroll_));
    SetWindowPos(c.hwnd, HWND_BOTTOM, px(x), top, std::max(1, px(x + w) - px(x)), std::max(1, px(y + h) - px(y)),
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW | SWP_NOCOPYBITS);
    return c.hwnd;
}

void App::button(std::wstring key, std::wstring label, int x, int y, int w, int h,
                 std::function<void()> action, Style style, bool enabled, Glyph glyph) {
    if (!building_) return;
    if (HWND window = control(key, L"BUTTON", BS_OWNERDRAW, x, y, w, h)) {
        auto& c = controls_.at(key);
        const auto previousLabel = windowText(window);
        const bool tooltip = hasButtonTooltip(style, label);
        if (hasButtonTooltip(c.style, previousLabel) != tooltip) setButtonTooltip(window, tooltip);
        c.action = std::move(action);
        c.style = style;
        c.glyph = glyph;
        if (previousLabel != label) SetWindowTextW(window, label.c_str());
        EnableWindow(window, enabled);
        InvalidateRect(window, nullptr, FALSE);
    }
}

void App::setButtonTooltip(HWND button, bool add) const {
    if (!tooltip_) return;
    TOOLINFOW tool{};
    tool.cbSize = sizeof(tool);
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = hwnd_;
    tool.uId = reinterpret_cast<UINT_PTR>(button);
    tool.lpszText = LPSTR_TEXTCALLBACKW;
    SendMessageW(tooltip_, add ? TTM_ADDTOOLW : TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
}

HWND App::edit(std::wstring key, std::wstring accessibleLabel, std::wstring value, int x, int y, int w,
               std::optional<std::wstring> originalText, bool enabled) {
    if (!building_) return nullptr;
    if (HWND window = control(key, L"EDIT", ES_AUTOHSCROLL, x, y, w, 30)) {
        controls_.at(key).originalText = std::move(originalText);
        DWORD_PTR editData{};
        if (!GetWindowSubclass(window, editProc, 2, &editData)) {
            SetWindowSubclass(window, editProc, 2, reinterpret_cast<DWORD_PTR>(this));
            SetWindowPos(window, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_NOREDRAW);
        }
        SendMessageW(window, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(accessibleLabel.c_str()));
        SendMessageW(window, EM_SETLIMITTEXT, 240, 0);
        SendMessageW(window, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(8), px(8)));
        if (windowText(window) != value) {
            settingText_ = true;
            SetWindowTextW(window, value.c_str());
            settingText_ = false;
        }
        EnableWindow(window, !busy_ && enabled);
        return window;
    }
    return nullptr;
}

LRESULT CALLBACK App::editProc(HWND window, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto& app = *reinterpret_cast<App*>(data);
    if (msg == WM_ERASEBKGND) {
        RECT r{};
        GetClientRect(window, &r);
        FillRect(reinterpret_cast<HDC>(w), &r, app.editBackground_);
        return 1;
    }
    if (msg == WM_NCCALCSIZE) {
        RECT& r = w ? reinterpret_cast<NCCALCSIZE_PARAMS*>(l)->rgrc[0] : *reinterpret_cast<RECT*>(l);
        const LONG pad = std::max(1L, (r.bottom - r.top - app.px(18)) / 2);
        r.top += pad;
        r.bottom -= pad;
        ++r.left;
        --r.right;
        return 0;
    }
    if (msg == WM_NCPAINT) {
        RECT frame{}, client{};
        GetWindowRect(window, &frame);
        GetClientRect(window, &client);
        MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
        OffsetRect(&client, -frame.left, -frame.top);
        OffsetRect(&frame, -frame.left, -frame.top);
        if (HDC dc = GetWindowDC(window)) {
            ExcludeClipRect(dc, client.left, client.top, client.right, client.bottom);
            FillRect(dc, &frame, app.editBackground_);
            HBRUSH border = CreateSolidBrush(GetFocus() == window ? colors->accent : colors->controlBorder);
            FrameRect(dc, &frame, border);
            DeleteObject(border);
            ReleaseDC(window, dc);
        }
        return 0;
    }
    if ((msg == WM_PAINT || msg == WM_PRINTCLIENT) && !GetWindowTextLengthW(window) && GetFocus() != window) {
        wchar_t cue[256]{};
        SendMessageW(window, EM_GETCUEBANNER, reinterpret_cast<WPARAM>(cue), std::size(cue));
        PAINTSTRUCT paint{};
        HDC dc = msg == WM_PAINT ? BeginPaint(window, &paint) : reinterpret_cast<HDC>(w);
        if (dc) {
            RECT r{};
            GetClientRect(window, &r);
            FillRect(dc, &r, app.editBackground_);
            r.left += app.px(8);
            r.right -= app.px(8);
            const auto before = SelectObject(dc, app.fonts_[static_cast<size_t>(Face::secondary)]);
            SetTextColor(dc, colors->subtle);
            SetBkMode(dc, TRANSPARENT);
            DrawTextW(dc, cue, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(dc, before);
        }
        if (msg == WM_PAINT) EndPaint(window, &paint);
        return 0;
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_ENABLE) {
        const auto result = DefSubclassProc(window, msg, w, l);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        return result;
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(window, editProc, id);
    return DefSubclassProc(window, msg, w, l);
}

void App::slider(const Field& field, const std::wstring& key, const std::wstring& value, std::optional<int> original,
                 int x, int y, int w, bool enabled) {
    if (!building_) return;
    const auto& range = field.range;
    const auto steps = (static_cast<std::int64_t>(range.maximum) - range.minimum) / range.step;
    if (steps <= 0 || steps > INT_MAX) return;
    const auto sliderKey = L"slider/" + field.key;
    HWND track = control(sliderKey, TRACKBAR_CLASSW, TBS_HORZ | TBS_NOTICKS | TBS_FIXEDLENGTH, x, y, w, 30);
    if (!track) return;
    SetWindowTextW(track, field.name.c_str());
    SendMessageW(track, TBM_SETTHUMBLENGTH, px(21), 0);
    SendMessageW(track, TBM_SETRANGEMAX, FALSE, static_cast<LPARAM>(steps));
    SendMessageW(track, TBM_SETPAGESIZE, 0, std::max<LPARAM>(1, static_cast<LPARAM>(steps / 10)));
    wchar_t* end{};
    const long long current = wcstoll(value.c_str(), &end, 10);
    const auto position = std::clamp(end != value.c_str() && !*end &&
        current >= range.minimum && current <= range.maximum ? current : static_cast<long long>(*field.value),
        static_cast<long long>(range.minimum), static_cast<long long>(range.maximum));
    // The native thumb rectangle also drives custom painting and pointer hit testing.
    SendMessageW(track, TBM_SETPOS, TRUE, static_cast<LPARAM>((position - range.minimum) / range.step));
    EnableWindow(track, !busy_ && enabled);
    controls_.at(sliderKey).action = [this, key, track, range, original, field] {
        if (busy_ || !IsWindowEnabled(track)) return;
        const auto pos = SendMessageW(track, TBM_GETPOS, 0, 0);
        const auto next = range.minimum + static_cast<std::int64_t>(pos) * range.step;
        const bool preset = key.starts_with(gameGraphicsPrefix);
        if (preset && next == *field.value && input(key).empty()) return;
        auto text = std::to_wstring(next);
        InvalidateRect(track, nullptr, FALSE);
        if (preset) {
            text = stageGameValue(field, original ? std::to_wstring(*original) : L"", std::move(text));
        } else if (original && next == *original) draft_.erase(key);
        else draft_[key] = text;
        if (const auto found = controls_.find(key); found != controls_.end()) {
            settingText_ = true;
            const auto visible = preset && text.empty() && GetFocus() == found->second.hwnd ? std::to_wstring(next) : text;
            SetWindowTextW(found->second.hwnd, visible.c_str());
            settingText_ = false;
        }
        if (preset) updateGameValueButton(key, field.name, !text.empty());
        InvalidateRect(viewport_, nullptr, FALSE);
        updateEditBar();
        updateHardwareRefreshTimer();
    };
}

LRESULT App::drawTrackbar(NMHDR& header) {
    if (header.code != NM_CUSTOMDRAW) return 0;
    auto& draw = reinterpret_cast<NMCUSTOMDRAW&>(header);
    if (draw.dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    const HWND track = header.hwndFrom;
    RECT r{}, channel{}, thumb{};
    GetClientRect(track, &r);
    SendMessageW(track, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
    SendMessageW(track, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
    const PaintBuffer buffer(draw.hdc, r.right, r.bottom);
    Canvas canvas{buffer.dc(), dpi_, &fonts_};
    canvas.box(0, 0, dp(r.right) + 1, dp(r.bottom) + 1, colors->panel);
    const int position = (thumb.left + thumb.right) / 2, y = r.bottom / 2;
    const bool enabled = IsWindowEnabled(track) != FALSE;
    {
        using namespace Gdiplus;
        Graphics graphics(buffer.dc());
        graphics.SetSmoothingMode(SmoothingModeAntiAlias);
        Pen rail(smoothColor(colors->sliderRail), static_cast<REAL>(px(4)));
        rail.SetStartCap(LineCapRound);
        rail.SetEndCap(LineCapRound);
        graphics.DrawLine(&rail, channel.left + 1, y, channel.right - 1, y);
        if (enabled) {
            rail.SetColor(smoothColor(colors->accent));
            graphics.DrawLine(&rail, channel.left + 1, y, position, y);
        }
        const int radius = px(8);
        SolidBrush handle(smoothColor(enabled ? colors->accent : colors->subtle));
        graphics.FillEllipse(&handle, position - radius, y - radius, 2 * radius, 2 * radius);
    }
    if (enabled && keyboardFocus_ && GetFocus() == track)
        drawKeyboardFocus(buffer.dc(), r, px(3), px(2));
    buffer.present(r);
    return CDRF_SKIPDEFAULT;
}

void App::choose(HWND anchor, std::vector<std::wstring> items, int current, std::function<void(size_t)> change) {
    if (choosing_ || items.empty()) return;
#ifdef REDOVERDRIVE_TEST_GAME_PROTOCOLS
    // Let the simulated driver fixture select a value without competing for the user's mouse or keyboard.
    const auto testSelection = reinterpret_cast<UINT_PTR>(RemovePropW(anchor, L"RedOverDrive.Test.MenuChoice"));
    if (testSelection) {
        if (testSelection <= items.size()) change(testSelection - 1);
        return;
    }
#endif
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    HBRUSH background = CreateSolidBrush(colors->panel);
    MENUINFO menuInfo{sizeof(menuInfo)};
    menuInfo.fMask = MIM_BACKGROUND | MIM_STYLE;
    menuInfo.hbrBack = background;
    menuInfo.dwStyle = MNS_NOCHECK;
    SetMenuInfo(menu, &menuInfo);
    for (size_t i = 0; i < items.size(); ++i) {
        MENUITEMINFOW item{sizeof(item)};
        item.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE | MIIM_STRING | MIIM_DATA;
        item.fType = MFT_OWNERDRAW;
        item.fState = static_cast<int>(i) == current ? MFS_CHECKED : MFS_UNCHECKED;
        item.wID = static_cast<UINT>(i + 1);
        item.dwTypeData = const_cast<wchar_t*>(items[i].c_str());
        item.dwItemData = reinterpret_cast<ULONG_PTR>(&items[i]);
        InsertMenuItemW(menu, static_cast<UINT>(i), TRUE, &item);
    }
    RECT r{};
    GetWindowRect(anchor, &r);
    choosing_ = true;
    updateHardwareRefreshTimer();
    const UINT pick = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, r.left, r.bottom + px(4), 0, hwnd_, nullptr);
    DestroyMenu(menu);
    DeleteObject(background);
    choosing_ = false;
    if (pick && pick <= items.size()) change(pick - 1);
    updateHardwareRefreshTimer();
}

void App::measureMenuItem(MEASUREITEMSTRUCT& item) const {
    const auto* text = reinterpret_cast<const std::wstring*>(item.itemData);
    SIZE size{};
    HDC dc = text ? GetDC(hwnd_) : nullptr;
    if (dc) {
        const auto previous = SelectObject(dc, fonts_[static_cast<size_t>(Face::label)]);
        GetTextExtentPoint32W(dc, text->data(), static_cast<int>(text->size()), &size);
        SelectObject(dc, previous);
        ReleaseDC(hwnd_, dc);
    }
    item.itemWidth = std::clamp(size.cx + px(52), static_cast<LONG>(px(176)), static_cast<LONG>(px(620)));
    item.itemHeight = px(34);
}

void App::drawMenuItem(const DRAWITEMSTRUCT& item) {
    const auto& rect = item.rcItem;
    const int x = dp(rect.left), y = dp(rect.top), w = dp(rect.right) - x, h = dp(rect.bottom) - y;
    const Canvas canvas{item.hDC, dpi_, &fonts_};
    const bool highlighted = (item.itemState & ODS_SELECTED) != 0;
    canvas.box(x, y, w, h, highlighted ? colors->menuHover : colors->panel);
    if (item.itemState & ODS_CHECKED) canvas.icon(Glyph::check, x + 11, y + (h - 17) / 2, 17, colors->accent);
    if (const auto* text = reinterpret_cast<const std::wstring*>(item.itemData))
        canvas.text(*text, x + 36, y, w - 45, h, Face::label, colors->text);
}

void App::drawButton(DRAWITEMSTRUCT& item) {
    const auto found = std::ranges::find_if(controls_, [&](const auto& entry) { return entry.second.hwnd == item.hwndItem; });
    if (found == controls_.end()) return;
    const auto& c = found->second;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool selected = c.style == Style::selected || c.style == Style::activeTab;
    const bool nav = c.style == Style::nav || c.style == Style::selected;
    const bool tab = c.style == Style::tab || c.style == Style::activeTab;
    const bool toggle = c.style == Style::toggle || c.style == Style::toggleOn;
    const bool active = c.style == Style::toggleOn;
    const COLORREF bg = GetParent(c.hwnd) == hwnd_ ? colors->sidebar : colors->panel;
    POINT cursor{};
    GetCursorPos(&cursor);
    ScreenToClient(c.hwnd, &cursor);
    const bool over = !disabled && PtInRect(&item.rcItem, cursor);
    const int w = dp(item.rcItem.right), h = dp(item.rcItem.bottom);
    const PaintBuffer buffer(item.hDC, item.rcItem.right, item.rcItem.bottom);
    Canvas paint{buffer.dc(), dpi_, &fonts_};
    paint.box(0, 0, w + 1, h + 1, nav ? bg : (tab ? colors->background : bg));
    COLORREF fill = disabled ? colors->disabledFill : colors->raised;
    COLORREF fg = disabled ? colors->subtle : colors->text;
    if (c.style == Style::accent && !disabled) {
        fill = colors->accent;
        fg = colors->accentText;
    }
    if (nav || tab) {
        fill = selected ? colors->fill : (nav ? colors->sidebar : colors->background);
        fg = selected ? colors->selectedText : colors->muted;
    }
    if (over) fill = blend(fill, colors->text, pressed ? 3 : 10);
    if (toggle) {
        const bool accented = active && !disabled;
        const auto knob = accented ? colors->switchThumb : (over ? colors->text : colors->muted);
        smoothSwitch(buffer.dc(), item.rcItem.right, item.rcItem.bottom, px(24), active,
                     accented ? colors->switchFill : fill, accented ? colors->accent : colors->controlBorder, knob);
    } else if (isPresetAction(c.style)) {
        if (over) {
            const auto hover = blend(bg, colors->text, pressed ? 6 : 12);
            paint.panel(1, 1, w - 2, h - 2, hover, hover, 8);
        }
        constexpr int size = 18;
        paint.icon(c.style == Style::clearValue ? Glyph::close : Glyph::plus,
                   (w - size) / 2, (h - size) / 2, size, over ? colors->text : disabled ? colors->subtle : colors->muted);
    } else {
        paint.panel(0, 0, w, h, fill, nav || tab || c.style == Style::accent ? fill : colors->controlBorder, nav ? 12 : 9);
        if (selected && nav) paint.box(0, 10, 3, h - 20, colors->accent);
        const auto label = windowText(c.hwnd);
        const int padding = w < 40 ? 4 : w < 100 ? 8 : 10;
        const int size = nav ? 20 : w < 100 ? 14 : 16;
        const int iconY = (h - size) / 2;
        if (nav) {
            paint.icon(c.glyph, 13, iconY, size, fg);
            paint.text(label, 44, 0, w - 54, h, Face::label, fg);
        } else if (c.style == Style::iconButton) {
            paint.icon(c.glyph, (w - size) / 2, iconY, size, fg);
        } else if (c.glyph == Glyph::chevronDown) {
            paint.icon(c.glyph, w - padding - size, iconY, size, fg);
            paint.text(label, padding, 0, w - padding * 2 - size - 6, h, Face::label, fg);
        } else if (c.glyph != Glyph::none) {
            constexpr int gap = 6;
            const auto prior = SelectObject(buffer.dc(), fonts_[static_cast<size_t>(Face::label)]);
            SIZE measured{};
            GetTextExtentPoint32W(buffer.dc(), label.c_str(), static_cast<int>(label.size()), &measured);
            SelectObject(buffer.dc(), prior);
            const int textWidth = dp(measured.cx) + 1;
            const int available = w - padding * 2;
            const int withIcon = available - size - gap;
            if (textWidth > withIcon && textWidth <= available) {
                paint.text(label, padding, 0, available, h, Face::label, fg,
                           c.style == Style::list ? DT_LEFT : DT_CENTER);
            } else {
                const int start = c.style == Style::list ? padding : (w - size - gap - std::min(textWidth, withIcon)) / 2;
                paint.icon(c.glyph, start, iconY, size, fg);
                const int labelX = start + size + gap;
                paint.text(label, labelX, 0, w - labelX - padding, h, Face::label, fg);
            }
        } else {
            paint.text(label, padding, 0, w - padding * 2, h, Face::label, fg,
                       c.style == Style::list ? DT_LEFT : DT_CENTER);
        }
    }
    if (!disabled && keyboardFocus_ && (item.itemState & ODS_FOCUS))
        drawKeyboardFocus(buffer.dc(), item.rcItem, px(3), px(2));
    buffer.present(item.rcItem);
}

std::wstring App::gameValueActionLabel(std::wstring_view field, bool included) {
    return (included ? L"Clear " : L"Include ") + std::wstring(field) +
        (included ? L" from preset" : L" in preset");
}

void App::updateGameValueButton(const std::wstring& key, std::wstring_view field, bool included) {
    const auto button = controls_.find(L"preset-value/" + key);
    const auto style = included ? Style::clearValue : Style::includeValue;
    if (button == controls_.end() || button->second.style == style) return;
    button->second.style = style;
    if (tooltip_ && IsWindowVisible(tooltip_)) SendMessageW(tooltip_, TTM_POP, 0, 0);
    SetWindowTextW(button->second.hwnd, gameValueActionLabel(field, included).c_str());
    InvalidateRect(button->second.hwnd, nullptr, FALSE);
}

void App::command(HWND sender, int code) {
    const auto found = std::ranges::find_if(controls_, [&](const auto& entry) { return entry.second.hwnd == sender; });
    if (found == controls_.end() || !IsWindowEnabled(sender)) return;
    if (code == BN_CLICKED && found->second.action) {
        const auto action = found->second.action;
        action();
    } else if (code == EN_CHANGE && !settingText_ && !building_ && found->first == L"game-search") {
        gameSearch_ = windowText(sender);
        sync(false);
    } else if (code == EN_KILLFOCUS && !settingText_ && !building_ &&
               (found->first.starts_with(gameGraphicsPrefix) || found->first == L"display-gamma") &&
               found->second.originalText && !draft_.contains(found->first) &&
               (found->second.originalText->empty() || windowText(sender).empty())) {
        // Keep typing uninterrupted. Restore the inherited cue or included value when editing finishes.
        settingText_ = true;
        SetWindowTextW(sender, found->second.originalText->c_str());
        settingText_ = false;
    } else if (code == EN_CHANGE && !settingText_ && !busy_ && !building_ &&
               (found->first.starts_with(L"value/") || found->first.starts_with(L"fan/") ||
                found->first.starts_with(L"game-edit/") || found->first.starts_with(gameGraphicsPrefix) ||
                found->first.starts_with(L"display-mode/") || found->first == L"display-gamma")) {
        const auto typed = windowText(sender);
        const bool preset = found->first.starts_with(gameGraphicsPrefix);
        if (!preset) {
            if (found->second.originalText == typed) draft_.erase(found->first);
            else draft_[found->first] = typed;
        }
        if (found->first.starts_with(L"fan/") && found->second.originalText) {
            wchar_t* end{};
            errno = 0;
            const long value = wcstol(typed.c_str(), &end, 10);
            if (!errno && end != typed.c_str() && !*end && std::to_wstring(value) == *found->second.originalText)
                draft_.erase(found->first);
        }
        if (found->first == L"display-gamma" && snapshot_.displayGamma &&
            snapshot_.displayGamma->mode == DisplayGamma::Mode::coefficient) {
            wchar_t* end{};
            const double value = wcstod(typed.c_str(), &end);
            if (end != typed.c_str() && !*end && std::isfinite(value) && value >= 1.6 && value <= 2.8 &&
                std::abs(value * 1000 - snapshot_.displayGamma->coefficients.back()) < 0.00001)
                draft_.erase(found->first);
        }
        if (preset || found->first.starts_with(L"value/")) {
            const auto fieldKey = found->first.substr(preset ? gameGraphicsPrefix.size() : 6);
            const auto field = std::ranges::find(snapshot_.fields, fieldKey, &Field::key);
            const auto track = controls_.find(L"slider/" + fieldKey);
            if (field != snapshot_.fields.end()) {
                wchar_t* end{};
                errno = 0;
                const int parsed = wcstol(typed.c_str(), &end, 10);
                auto value = preset && typed.empty() ? field->value :
                    !errno && end != typed.c_str() && !*end ? std::optional(parsed) : std::nullopt;
                if (preset && field->value) {
                    const auto next = !typed.empty() && value && field->accepts(*value) ? std::to_wstring(*value) : typed;
                    const auto staged = stageGameValue(*field, found->second.originalText.value_or(L""), next);
                    updateGameValueButton(found->first, field->name, !staged.empty());
                    if (typed.empty() && !staged.empty() && !field->dependency.parent.empty())
                        value = std::stoi(staged);
                }
                if (value && field->range.accepts(*value)) {
                    if (track != controls_.end()) {
                        SendMessageW(track->second.hwnd, TBM_SETPOS, TRUE,
                                     (static_cast<std::int64_t>(*value) - field->range.minimum) / field->range.step);
                        InvalidateRect(track->second.hwnd, nullptr, FALSE);
                    }
                    if (!preset && field->value == value) draft_.erase(found->first);
                }
            }
        }
        InvalidateRect(viewport_, nullptr, FALSE);
        updateEditBar();
        updateHardwareRefreshTimer();
    }
}

std::wstring App::input(std::wstring_view key) const {
    const auto it = controls_.find(std::wstring(key));
    return it != controls_.end() ? windowText(it->second.hwnd) : L"";
}

const Field* App::inactiveDependency(const Field& field, const std::map<std::wstring, int>* profile) const {
    const auto& dependency = field.dependency;
    if (dependency.parent.empty()) return nullptr;
    const auto parent = std::ranges::find(snapshot_.fields, dependency.parent, &Field::key);
    if (parent == snapshot_.fields.end()) return nullptr;
    const auto staged = draft_.find(profile ? std::wstring(gameGraphicsPrefix) + parent->key : L"value/" + parent->key);
    if (staged != draft_.end() && !staged->second.empty()) {
        const auto& value = staged->second;
        const bool active = value == std::to_wstring(dependency.required) ||
            (dependency.alternate && value == std::to_wstring(*dependency.alternate));
        return active ? nullptr : &*parent;
    }
    if (profile && staged == draft_.end()) {
        const auto saved = profile->find(parent->key);
        if (saved != profile->end()) return dependency.allows(saved->second) ? nullptr : &*parent;
    }
    return dependency.allows(parent->value) ? nullptr : &*parent;
}

std::wstring App::dependencyHint(const Field& field, const Field& parent) {
    if (parent.toggle) return L"Turn on " + parent.name;
    if (field.dependency.alternate) return L"Choose Enhance or Override in " + parent.name;
    const auto option = parent.optionIndex(field.dependency.required);
    if (!option) return L"Change " + parent.name;
    const auto& choice = parent.options[*option];
    return L"Choose " + (choice == L"Override application settings" || choice == L"Override application tessellation" ? L"Override" : choice) + L" in " + parent.name;
}

const Device* App::device() const {
    const auto found = std::ranges::find(snapshot_.devices, snapshot_.gpu, &Device::key);
    return found == snapshot_.devices.end() ? nullptr : &*found;
}

std::wstring App::gpuLabel(const Device& gpu, bool details) const {
    std::wstring name = gpu.name.empty() ? L"AMD GPU" : gpu.name;
    if (snapshot_.devices.size() > 1) {
        const auto position = std::ranges::find(snapshot_.devices, gpu.key, &Device::key) - snapshot_.devices.begin();
        name = L"GPU " + std::to_wstring(position + 1) + L" · " + name;
    }
    if (details) {
        if (gpu.external) name += L" · External";
        else if (gpu.kind == GpuKind::integrated) name += L" · Integrated";
        else if (gpu.kind == GpuKind::discrete) name += L" · Discrete";
        if (!gpu.location.empty()) name += L" · " + gpu.location;
    }
    return name;
}

const Display* App::display() const {
    const auto found = std::ranges::find(snapshot_.displays, snapshot_.display, &Display::key);
    return found == snapshot_.displays.end() ? nullptr : &*found;
}

bool App::leaveDraft() {
    if (!draft_.empty() &&
        MessageBoxW(hwnd_, L"Discard the edits on this page?", appName, MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES)
        return false;
    clearDraft();
    return true;
}

void App::navigate(Page page, int tab, DisplaySection section) {
    if (pixelFormatPreview_) return;
    if (page == page_ && tab == tab_ && section == displaySection_) return;
    if (!leaveDraft()) return;
    page_ = page;
    tab_ = tab;
    displaySection_ = section;
    scroll_ = 0;
    stopScrollAnimation();
    notify(L"");
    sync();
    updateTimer();
    if (page == Page::gaming && tab == 0 && prefs_.scanSteamOnOpen && !scanned_) discoverGames();
    if (telemetryPage()) measure();
}

bool App::telemetryActive() const {
    if (!hwnd_ || busy_ || snapshot_.gpu.empty()) return false;
    if (recordingGpu_ == snapshot_.gpu) return true;
    if (!IsWindowVisible(hwnd_) || IsIconic(hwnd_) || !telemetryPage()) return false;
    if (!prefs_.pauseInBackground) return true;
    DWORD process{};
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

void App::updateTimer() {
    if (!hwnd_) return;
    KillTimer(hwnd_, monitorTimer);
    const bool active = telemetryActive();
    if (active) SetTimer(hwnd_, monitorTimer, prefs_.intervalMs, nullptr);
    if (worker_ && active != trackingRequested_) {
        trackingRequested_ = active;
        worker_->run([active](Driver& driver) -> WorkerResult {
            driver.setTelemetryTracking(active);
            return Metrics{};
        }, [](WorkerResult) {});
    }
}

void App::measure() {
    if (samplePending_ || !telemetryActive()) return;
    samplePending_ = true;
    worker_->run([gpu = snapshot_.gpu](Driver& driver) -> WorkerResult { return driver.sample(gpu); },
        [this](WorkerResult result) {
            samplePending_ = false;
            auto sample = std::get<Metrics>(std::move(result));
            if (sample.gpu != snapshot_.gpu || !telemetryActive()) return;
            metrics_ = std::move(sample);
            history_.push_back(metrics_);
            const auto timeWindow = static_cast<std::uint64_t>(60 * prefs_.intervalMs);
            while (history_.size() > 60 || metrics_.timeMs - history_.front().timeMs > timeWindow) history_.pop_front();
            if (recordingGpu_ == metrics_.gpu) {
                recordedMetrics_.push_back(metrics_);
                if (recordedMetrics_.size() >= 1800) {
                    recordingGpu_.clear();
                    notify(L"Session log stopped at 1,800 samples. Open Metrics to save it.");
                    updateTimer();
                    sync(false);
                }
            }
            if (const auto exportButton = controls_.find(L"export-metrics"); exportButton != controls_.end())
                EnableWindow(exportButton->second.hwnd, TRUE);
            const auto empty = [](const Metrics& m) {
                return std::none_of(m.values.begin(), m.values.begin() + cpuUsage, [](auto v) { return v.has_value(); });
            };
            const std::wstring warning = L"Live metrics unavailable. Use Refresh to reconnect.";
            if (!empty(metrics_) && metricsWarning_) {
                metricsWarning_ = false;
                if (notice_ == warning) notify(L"");
            } else if (history_.size() >= 3 && std::ranges::all_of(history_ | std::views::reverse | std::views::take(3), empty) &&
                       (notice_.empty() || notice_ == warning)) {
                metricsWarning_ = true;
                notify(warning);
            }
            InvalidateRect(viewport_, nullptr, FALSE);
        });
}

void App::accept(Snapshot snapshot, bool keepDraft) {
    if (selectedGpuKey_.empty() && !snapshot.gpu.empty()) selectedGpuKey_ = snapshot.gpu;
    if (snapshot.gpu != snapshot_.gpu) { metrics_ = {}; history_.clear(); metricsWarning_ = false; }
    if (!recordingGpu_.empty() && recordingGpu_ != snapshot.gpu) {
        recordingGpu_.clear();
        notify(L"Session log stopped because the GPU changed. Open Metrics to save it.");
    }
    snapshot_ = std::move(snapshot);
    if (!keepDraft) clearDraft();
    busy_ = false;
    sync();
    updateTimer();
    measure();
}

void App::refresh(bool reconnect, std::wstring gpu, std::wstring display, bool automatic) {
    if (busy_) return;
    const bool choosingGpu = !gpu.empty();
    if (choosingGpu) selectedGpuKey_ = gpu;
    else {
        gpu = selectedGpuKey_;
        if (display.empty()) display = snapshot_.display;
    }
    if (reconnect) hardwareRefreshPending_ = false;
    settingsRefreshPending_ = false;
    busy_ = true;
    if (!automatic) notify(L"Reading AMD devices and capabilities…");
    sync();
    updateTimer();
    worker_->run([gpu = std::move(gpu), display = std::move(display), reconnect,
                  preferred = prefs_.preferredGpu](Driver& driver) -> WorkerResult {
        return driver.refresh(gpu, display, reconnect, preferred);
    }, [this, automatic, choosingGpu](WorkerResult result) {
        auto current = std::get<Snapshot>(std::move(result));
        if (!automatic || current.gpu != snapshot_.gpu || current.display != snapshot_.display ||
            current.status != snapshot_.status) notify(L"");
        if (choosingGpu && current.gpu == selectedGpuKey_) {
            const auto gpu = std::ranges::find(current.devices, current.gpu, &Device::key);
            if (gpu != current.devices.end()) {
                const auto preferred = !gpu->instance.empty() && std::ranges::count(current.devices, gpu->instance, &Device::instance) == 1
                    ? gpu->instance : std::wstring{};
                if (prefs_.preferredGpu != preferred) {
                    prefs_.preferredGpu = preferred;
                    if (preferencesUnreadable_ || !writePreferences(localFile(L"preferences.atdata"), prefs_))
                        notify(L"GPU selected for this session. The preference could not be saved.");
                }
            }
        }
        accept(std::move(current));
    });
}

void App::refreshAfterHardwareChange() {
    if (disabled_) return;
    hardwareRefreshPending_ = true;
    updateHardwareRefreshTimer();
}

void App::refreshAfterSettingsChange() {
    if (settingsRefreshPending_) return;
    settingsRefreshPending_ = true;
    updateHardwareRefreshTimer();
    if (!draft_.empty()) InvalidateRect(hwnd_, nullptr, FALSE);
}

bool App::hardwareRefreshReady() const {
    return (hardwareRefreshPending_ || settingsRefreshPending_) && !busy_ && draft_.empty() && !choosing_ &&
        IsWindowEnabled(hwnd_) && IsWindowVisible(hwnd_) && !IsIconic(hwnd_);
}

void App::updateHardwareRefreshTimer() {
    if (!viewport_) return;
    const bool ready = hardwareRefreshReady();
    if (ready && !hardwareRefreshArmed_)
        hardwareRefreshArmed_ = SetTimer(hwnd_, hardwareRefreshTimer, 650, nullptr) != 0;
    else if (!ready && hardwareRefreshArmed_) {
        KillTimer(hwnd_, hardwareRefreshTimer);
        hardwareRefreshArmed_ = false;
    }
}

void App::work(Worker::Task task, std::function<void(Operation&)> onComplete, DisplayEdit displayEdit) {
    if (busy_) return;
    busy_ = true;
    notify(L"Waiting for the driver…");
    sync();
    updateTimer();
    worker_->run(std::move(task), [this, onComplete = std::move(onComplete), displayEdit](WorkerResult result) {
        auto operation = std::get<Operation>(std::move(result));
        const auto& updated = operation.snapshot;
        const auto oldDisplay = display();
        const auto newDisplay = std::ranges::find(updated.displays, updated.display, &Display::key);
        const bool sameDisplay = oldDisplay ? newDisplay != updated.displays.end() &&
            oldDisplay->identity == newDisplay->identity && oldDisplay->desktopAttached == newDisplay->desktopAttached &&
            sameDisplayOutput(*oldDisplay, *newDisplay)
            : newDisplay == updated.displays.end();
        const bool sameTarget = sameDisplay && updated.gpu == snapshot_.gpu && updated.display == snapshot_.display;
        bool keepDraft = !operation.applied && !draft_.empty() && sameTarget &&
            updated.fields == snapshot_.fields &&
            updated.curve == snapshot_.curve && updated.factory == snapshot_.factory &&
            updated.presetModeKnown == snapshot_.presetModeKnown &&
            updated.currentPreset == snapshot_.currentPreset && updated.automaticMode == snapshot_.automaticMode &&
            updated.displayGamma == snapshot_.displayGamma && updated.currentResolution == snapshot_.currentResolution &&
            updated.customResolutions == snapshot_.customResolutions;
        if (operation.applied && displayEdit != DisplayEdit::none && displayPage() && !resolutionsPage()) {
            std::erase_if(draft_, [displayEdit](const auto& entry) {
                return (entry.first == L"display-gamma") == (displayEdit == DisplayEdit::gamma);
            });
            keepDraft = sameTarget && (displayEdit == DisplayEdit::gamma ? updated.fields == snapshot_.fields :
                                      updated.displayGamma == snapshot_.displayGamma);
        }
        if ((!operation.applied || displayEdit != DisplayEdit::none) && !draft_.empty() && !keepDraft)
            operation.message += L" Pending edits were cleared because the driver state changed.";
        if (onComplete) onComplete(operation);
        notify(std::move(operation.message));
        accept(std::move(operation.snapshot), keepDraft);
    });
}

void App::discard() {
    clearDraft();
    notify(L"Pending edits discarded.");
    sync(false);
}

bool App::pixelFormatCanBeConfirmed() const {
    return pixelFormatPreview_ && pixelFormatDeadline_ > std::chrono::steady_clock::now();
}

void App::answerPixelFormatPreview(bool keep) {
    if (!pixelFormatPreview_) return;
    {
        std::scoped_lock lock(pixelFormatPreview_->mutex);
        if (pixelFormatPreview_->keep.has_value()) return;
        pixelFormatPreview_->keep = keep && pixelFormatCanBeConfirmed();
    }
    pixelFormatPreview_->changed.notify_one();
    KillTimer(hwnd_, pixelFormatTimer);
    pixelFormatDeadline_ = {};
    notify(keep ? L"Verifying the selected pixel format…" : L"Restoring the previous pixel format…");
    sync(false);
}

void App::previewPixelFormat(int format) {
    if (busy_ || !displayPage() || resolutionsPage()) return;
    if (!draft_.empty()) {
        notify(L"Apply or discard your pending display edits before testing a pixel format.");
        return;
    }
    pixelFormatPreview_ = std::make_shared<PixelFormatPreview>();
    work([expected = snapshot_, format, preview = pixelFormatPreview_, window = hwnd_](Driver& driver) -> WorkerResult {
        return driver.previewPixelFormat(expected, format, [preview, window] {
            using namespace std::chrono_literals;
            std::unique_lock lock(preview->mutex);
            if (preview->keep.has_value()) return false;
            preview->deadline = std::chrono::steady_clock::now() + 15s;
            if (!PostMessageW(window, pixelFormatReady, 0, 0)) return false;
            return preview->changed.wait_until(lock, preview->deadline, [&] { return preview->keep.has_value(); }) &&
                preview->keep == true;
        });
    }, [this](const Operation&) {
        KillTimer(hwnd_, pixelFormatTimer);
        pixelFormatDeadline_ = {};
        pixelFormatPreview_.reset();
    });
}

std::optional<CustomResolution> App::customResolutionDraft() const {
    const auto parse = [&](const wchar_t* key) -> int {
        const auto found = draft_.find(key);
        if (found == draft_.end()) return 0;
        const auto& text = found->second;
        wchar_t* end{};
        errno = 0;
        const long value = wcstol(text.c_str(), &end, 10);
        return !errno && end != text.c_str() && !*end && value > 0 ? static_cast<int>(value) : 0;
    };
    const CustomResolution mode{parse(L"display-mode/width"), parse(L"display-mode/height"), parse(L"display-mode/refresh")};
    if (!mode.width || !mode.height || !mode.refresh) return std::nullopt;
    return mode;
}

void App::addCustomResolution() {
    if (!resolutionsPage() || !canSubmitEdits()) return;
    const auto mode = *customResolutionDraft();
    work([expected = snapshot_, mode](Driver& driver) -> WorkerResult {
        return driver.createCustomResolution(expected, mode.width, mode.height, mode.refresh);
    });
}

void App::removeCustomResolution(const CustomResolution& mode) {
    if (busy_ || !snapshot_.customResolutionsSupported) return;
    if (!leaveDraft()) return;
    const auto question = L"Remove the saved " + std::to_wstring(mode.width) + L" × " +
        std::to_wstring(mode.height) + L" mode at " + std::to_wstring(mode.refresh) + L" Hz?";
    if (MessageBoxW(hwnd_, question.c_str(), L"Remove custom resolution", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
        sync(false);
        return;
    }
    work([expected = snapshot_, mode](Driver& driver) -> WorkerResult {
        return driver.deleteCustomResolution(expected, mode);
    });
}

bool App::canApplyDisplayGamma() const {
    const auto* screen = display();
    return displayPage() && !resolutionsPage() && !busy_ && screen && screen->canConfigure() &&
        snapshot_.displayGamma.has_value() && draft_.contains(L"display-gamma");
}

void App::applyDisplayGamma() {
    if (!canApplyDisplayGamma()) return;
    const auto text = input(L"display-gamma");
    wchar_t* end{};
    const double value = wcstod(text.c_str(), &end);
    if (end == text.c_str() || *end || !std::isfinite(value) || value < 1.6 || value > 2.8) {
        notify(L"Enter gamma between 1.600 and 2.800, for example 2.200.");
        return;
    }
    const int milli = static_cast<int>(std::lround(value * 1000));
    if (std::abs(value * 1000 - milli) > 0.00001) {
        notify(L"Use at most three decimal places for gamma.");
        return;
    }
    const auto* screen = display();
    const auto original = *snapshot_.displayGamma;
    const auto identity = screen->identity;
    work([expected = snapshot_, milli](Driver& driver) -> WorkerResult {
        return driver.setDisplayGamma(expected, milli);
    }, [this, key = screen->key, identity, colorTarget = screen->colorTarget, original](const Operation& operation) {
        if (!operation.applied || !operation.snapshot.displayGamma) return;
        const bool sameSession = gammaUndo_ && gammaUndo_->display == key && gammaUndo_->identity == identity &&
            gammaUndo_->colorTarget == colorTarget && gammaUndo_->applied == original;
        gammaUndo_ = GammaUndo{key, identity, colorTarget, sameSession ? gammaUndo_->original : original,
                               *operation.snapshot.displayGamma};
    }, DisplayEdit::gamma);
}

bool App::canUndoDisplayGamma() const {
    const auto* screen = display();
    return !busy_ && screen && gammaUndo_ && screen->key == gammaUndo_->display &&
        screen->identity == gammaUndo_->identity && screen->colorMode == DisplayColorMode::sdr &&
        screen->colorTarget == gammaUndo_->colorTarget && snapshot_.displayGamma == gammaUndo_->applied;
}

void App::undoDisplayGamma() {
    if (!displayPage() || resolutionsPage() || !canUndoDisplayGamma()) return;
    work([expected = snapshot_, original = gammaUndo_->original](Driver& driver) -> WorkerResult {
        return driver.restoreDisplayGamma(expected, original);
    }, [this](const Operation& operation) {
        if (operation.applied) gammaUndo_.reset();
    }, DisplayEdit::gamma);
}

bool App::validEdits(Edits& edits, std::wstring& reason) const {
    edits.gpu = snapshot_.gpu;
    edits.display = snapshot_.display;
    if (const auto* selected = display()) {
        edits.displayIdentity = selected->identity;
        edits.displayOutput = *selected;
    }
    edits.factory = snapshot_.factory;
    edits.preset = snapshot_.currentPreset;
    edits.presetModeKnown = snapshot_.presetModeKnown;
    edits.automaticMode = snapshot_.automaticMode;
    edits.oldCurve = edits.curve = snapshot_.curve;
    auto parse = [](const std::wstring& text) -> std::optional<int> {
        if (text.empty()) return std::nullopt;
        wchar_t* next{};
        errno = 0;
        const long value = wcstol(text.c_str(), &next, 10);
        if (errno == ERANGE || next == text.c_str() || *next != L'\0') return std::nullopt;
        return static_cast<int>(value);
    };
    for (const auto& field : snapshot_.fields) {
        const auto found = draft_.find(L"value/" + field.key);
        if (found == draft_.end()) continue;
        const auto value = parse(found->second);
        if (!value || !field.value || field.readOnly || !field.accepts(*value)) {
            reason = field.name + L" must match the displayed driver range and step.";
            return false;
        }
        if (value != field.value) {
            if (const auto* parent = field.needsParent(*value) ? inactiveDependency(field) : nullptr) {
                reason = dependencyHint(field, *parent) + L" before changing " + field.name + L".";
                return false;
            }
            edits.fields.push_back({field.key, *field.value, *value});
        }
    }
    for (size_t i = 0; i < edits.curve.size(); ++i) {
        const auto id = std::to_wstring(i);
        for (const auto* column : {L"t", L"s"}) {
            const auto found = draft_.find(L"fan/" + std::wstring(column) + id);
            if (found == draft_.end()) continue;
            const auto value = parse(found->second);
            if (!value) {
                reason = L"Enter whole numbers for the fan curve.";
                return false;
            }
            if (column[0] == L't') edits.curve[i].temperature = *value;
            else edits.curve[i].speed = *value;
        }
    }
    if (edits.curve != edits.oldCurve && !validCurve(edits.curve, snapshot_.fanTemperature, snapshot_.fanSpeed)) {
        reason = L"Use supported fan increments, rising temperatures, and nondecreasing fan speeds.";
        return false;
    }
    return true;
}

void App::apply() {
    Edits edits;
    std::wstring reason;
    if (!validEdits(edits, reason)) { notify(std::move(reason)); return; }
    if (edits.fields.empty() && edits.curve == edits.oldCurve) { notify(L"No pending changes."); return; }
    const auto rsr = std::ranges::find(snapshot_.fields, L"rsr", &Field::key);
    const bool rsrUnavailable = rsr == snapshot_.fields.end() || !rsr->value;
    const bool scalingEdit = std::ranges::any_of(edits.fields, [](const Change& change) {
        return change.key == L"gpu-scaling" || change.key == L"scaling-mode" ||
               (change.key == L"integer-scaling" && change.value == 1);
    });
    const bool warnAboutUnreadableRsr = displayPage() && scalingEdit && rsrUnavailable;
    if (tuningPage() && MessageBoxW(hwnd_,
        L"Apply these tuning values to the selected GPU? Clock, voltage, fan and power changes can affect stability.",
        L"Apply GPU tuning", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES) return;
    work([edits = std::move(edits), warnAboutUnreadableRsr](Driver& driver) -> WorkerResult {
        auto operation = driver.apply(edits);
        if (operation.applied && warnAboutUnreadableRsr)
            operation.message += L" Radeon Super Resolution status was unavailable, so its state could not be verified.";
        return operation;
    },
         {}, displayPage() ? DisplayEdit::settings : DisplayEdit::none);
}

void App::preset(int value) {
    const auto expected = snapshot_;
    std::wstring prompt = value < 0
        ? (expected.autoTuningResetAvailable ? L"Restore the verified factory baseline saved before Auto Tuning?" :
            L"Reset this GPU to AMD factory tuning? The current manual values will be saved as a recovery profile.")
        : L"Apply this AMD tuning preset to the selected GPU? It may replace manual tuning values.";
    if (!draft_.empty()) prompt += L" This also discards pending edits.";
    if (MessageBoxW(hwnd_, prompt.c_str(), L"Change GPU tuning mode", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES) return;
    clearDraft();
    work([value, expected](Driver& driver) -> WorkerResult { return driver.setPreset(expected, value); });
}

void App::startAutoTuning(AutoTuningMode mode) {
    const size_t index = static_cast<size_t>(static_cast<int>(mode)) - 1;
    if (busy_ || !canStartAutoTuning(snapshot_, index)) return;
    const auto expected = snapshot_;
    const std::wstring name = autoTuningNames[index];
    std::wstring prompt = L"Start " + name + L" on the selected GPU? AMD Auto Tuning can affect stability. "
        L"Wait for the driver to finish. You can use Reset to Factory afterward.";
    if (!draft_.empty()) prompt += L" This also discards pending edits.";
    if (MessageBoxW(hwnd_, prompt.c_str(), L"Start Auto Tuning", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
        return;
    clearDraft();
    work([mode, expected](Driver& driver) -> WorkerResult { return driver.startAutoTuning(expected, mode); });
    notify(L"Waiting for AMD Auto Tuning to finish…");
}

std::optional<fs::path> App::fileDialog(bool save, const wchar_t* title, const wchar_t* extension, const wchar_t* filter,
                                        const wchar_t* suggestedName) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileDialog> dialog;
    if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(&dialog)))) return std::nullopt;
    const COMDLG_FILTERSPEC spec{filter, extension};
    dialog->SetFileTypes(1, &spec);
    dialog->SetTitle(title);
    if (save && extension[0] == L'*') {
        dialog->SetDefaultExtension(extension + 2);
        if (suggestedName) dialog->SetFileName(suggestedName);
    }
    FILEOPENDIALOGOPTIONS options{};
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | (save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST));
    if (FAILED(dialog->Show(hwnd_))) return std::nullopt;
    ComPtr<IShellItem> item;
    PWSTR name{};
    if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) return std::nullopt;
    fs::path file(name);
    CoTaskMemFree(name);
    return file;
}

void App::stageProfile(const fs::path& file) {
    if (file.empty() || busy_) return;
    const auto profile = readProfile(file);
    const auto* gpu = device();
    if (!profile || !gpu || profile->gpu != gpu->modelKey) {
        notify(L"Profile is invalid or belongs to a different GPU model.");
        return;
    }
    std::map<std::wstring, std::wstring> next;
    for (const auto& [key, value] : profile->values) {
        const auto found = std::ranges::find(snapshot_.fields, key, &Field::key);
        if (found != snapshot_.fields.end() && tuning(found->group) && found->value == value) continue;
        if (found == snapshot_.fields.end() || !tuning(found->group) || !found->value || found->readOnly || !found->range.accepts(value)) {
            notify(L"The GPU driver does not support a value in this profile.");
            return;
        }
        if (found->value != value) next[L"value/" + key] = std::to_wstring(value);
    }
    if (!profile->curve.empty() && profile->curve != snapshot_.curve) {
        if (profile->curve.size() != snapshot_.curve.size() ||
            !validCurve(profile->curve, snapshot_.fanTemperature, snapshot_.fanSpeed)) {
            notify(L"The fan curve is incompatible with this GPU.");
            return;
        }
        for (size_t i = 0; i < profile->curve.size(); ++i) {
            if (profile->curve[i].temperature != snapshot_.curve[i].temperature)
                next[L"fan/t" + std::to_wstring(i)] = std::to_wstring(profile->curve[i].temperature);
            if (profile->curve[i].speed != snapshot_.curve[i].speed)
                next[L"fan/s" + std::to_wstring(i)] = std::to_wstring(profile->curve[i].speed);
        }
    }
    if (!leaveDraft()) return;
    navigate(Page::performance, 1);
    draft_ = std::move(next);
    notify(draft_.empty() ? L"The profile matches the current manual tuning values." : L"Profile staged. Review the values and select Apply.");
    sync(false);
}

void App::exportProfile() {
    const auto profile = tuningProfile(snapshot_);
    if (profile.gpu.empty() || (profile.values.empty() && profile.curve.empty())) { notify(L"No manual tuning values to export."); return; }
    const auto file = fileDialog(true, L"Export current tuning", L"*.atprofile", REDOVERDRIVE_NAME_W L" profile", L"Tuning.atprofile");
    if (file) notify(writeProfile(*file, profile) ? L"Current driver values exported." : L"Could not write the profile.");
}

void App::exportSettings(Group group) {
    const auto backup = captureSettings(snapshot_, group);
    if (!backup) {
        notify(L"No compatible settings are available to export.");
        return;
    }
    if (const auto file = fileDialog(true, L"Export current settings", L"*.atsettings", L"RedOverDrive settings",
                                     group == Group::display ? L"Display.atsettings" : L"Graphics.atsettings"))
        notify(writeSettingsBackup(*file, *backup) ? L"Current driver settings exported." : L"Could not write the settings backup.");
}

void App::importSettings(Group group) {
    if (busy_) return;
    if (!draft_.empty()) {
        notify(L"Apply or discard your pending edits before opening a backup.");
        return;
    }
    const auto file = fileDialog(false, L"Review settings backup", L"*.atsettings", L"RedOverDrive settings");
    if (!file) return;
    const auto backup = readSettingsBackup(*file);
    if (!backup) {
        notify(L"Could not read the settings backup.");
        return;
    }
    auto preview = previewSettingsRestore(snapshot_, group, *backup);
    if (!preview.error.empty()) {
        notify(std::move(preview.error));
        return;
    }
    draft_ = std::move(preview.draft);
    auto message = draft_.empty() ? std::wstring(L"No compatible changes to stage.") :
        std::to_wstring(draft_.size()) + L" changes staged. Review and select Apply.";
    if (preview.deferred) message = L"Apply the required settings, then review this backup again for newly readable values.";
    if (preview.unavailable) message += L" Unavailable: " + std::to_wstring(preview.unavailable) + L".";
    if (preview.inactive) message += L" Inactive: " + std::to_wstring(preview.inactive) + L".";
    notify(std::move(message));
    sync(false);
}

void App::exportMetrics() {
    const auto samples = history_;
    if (samples.empty()) { notify(L"No metric samples to export."); return; }
    if (const auto file = fileDialog(true, L"Export metric history", L"*.csv", L"CSV file", L"GPU-Metrics.csv"))
        notify(writeMetrics(*file, samples) ? L"Metric history exported." : L"Could not write metric history.");
}

void App::toggleMetricsLog() {
    if (busy_) return;
    if (!recordingGpu_.empty()) {
        recordingGpu_.clear();
        notify(recordedMetrics_.empty() ? L"Session log stopped before the first sample." :
            L"Session log stopped. Select Save Session to export the samples.");
    } else {
        if (!device() || !recordedMetrics_.empty()) return;
        recordingGpu_ = snapshot_.gpu;
        notify(L"Session log started. Open Metrics to stop recording.");
    }
    updateTimer();
    sync(false);
    measure();
}

bool App::saveMetricsLog() {
    if (recordedMetrics_.empty()) return true;
    const bool wasRecording = !recordingGpu_.empty();
    const auto file = fileDialog(true, L"Save metrics session", L"*.csv", L"CSV files", L"RedOverDrive-session.csv");
    if (!file) return false;
    if (!writeMetrics(*file, recordedMetrics_)) {
        notify(L"Could not save the session log. The samples are still available.");
        return false;
    }
    if (wasRecording) recordingGpu_.clear();
    recordedMetrics_.clear();
    notify(L"Session log saved.");
    updateTimer();
    sync(false);
    return true;
}

void App::savePreferences(bool reset) {
    if (preferencesUnreadable_ && !reset) {
        prefs_ = readPreferences(localFile(L"preferences.atdata"), &preferencesUnreadable_);
        notify(L"The preferences file could not be read. Reset Preferences can replace it.");
    } else if (writePreferences(localFile(L"preferences.atdata"), prefs_)) {
        preferencesUnreadable_ = false;
        notify(L"Preferences saved.");
    }
    else {
        prefs_ = readPreferences(localFile(L"preferences.atdata"), &preferencesUnreadable_);
        notify(L"Could not save preferences.");
    }
    applyTheme();
    updateTimer();
    sync(false);
}

void App::saveWindowState() {
    const bool maximized = IsIconic(hwnd_) ? lastMaximized_ : IsZoomed(hwnd_) != FALSE;
    if (!preferencesUnreadable_ && prefs_.maximize != maximized) {
        prefs_.maximize = maximized;
        writePreferences(localFile(L"preferences.atdata"), prefs_);
    }
}

void App::openPath(const fs::path& path) {
    if (path.empty() || reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        notify(L"Could not open this location.");
}

} // namespace at
