#pragma once

#include "driver.h"
#include "storage.h"

#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <thread>
#include <variant>

namespace at {

constexpr UINT workerMessage = WM_APP + 1;
constexpr UINT monitorTimer = 1;
constexpr UINT hardwareRefreshTimer = 2;
constexpr UINT gameExitTimer = 3;
enum class Page { home, gaming, performance, smart, settings };
enum class Face { body, secondary, label, title, section, metric, brand };
enum class Style { normal, list, accent, nav, selected, tab, activeTab, toggle, toggleOn, iconButton, includeValue, clearValue };
enum class Glyph {
    none, home, gamepad, gauge, chip, sliders, chevronDown,
    refresh, play, plus, minus, close, check, search, folder, monitor, copy, trash, importFile, exportFile
};

struct ThemePalette {
    COLORREF background, sidebar, panel, raised, line, controlBorder, disabledFill;
    COLORREF text, muted, subtle, accent, fill, green;
    COLORREF accentText, selectedText, switchFill, switchThumb, sliderRail;
    COLORREF heroFill, heroBorder, menuHover;
};

inline constexpr ThemePalette darkPalette{
    RGB(17, 18, 22), RGB(23, 24, 29), RGB(27, 28, 34), RGB(34, 36, 44), RGB(49, 51, 60), RGB(49, 51, 60), RGB(27, 28, 34),
    RGB(244, 244, 247), RGB(169, 172, 183), RGB(132, 138, 152), RGB(250, 96, 87), RGB(70, 37, 42), RGB(126, 201, 168),
    RGB(17, 18, 22), RGB(255, 162, 150), RGB(70, 37, 42), RGB(250, 96, 87), RGB(49, 51, 60),
    RGB(31, 23, 31), RGB(77, 42, 48), RGB(34, 36, 44)
};
inline constexpr ThemePalette lightPalette{
    RGB(243, 244, 246), RGB(249, 249, 251), RGB(255, 255, 255), RGB(247, 248, 250), RGB(220, 222, 226), RGB(184, 188, 195), RGB(235, 237, 240),
    RGB(32, 34, 40), RGB(79, 84, 95), RGB(104, 110, 122), RGB(196, 50, 45), RGB(251, 233, 231), RGB(17, 113, 67),
    RGB(255, 255, 255), RGB(167, 41, 36), RGB(196, 50, 45), RGB(255, 255, 255), RGB(200, 203, 210),
    RGB(255, 245, 244), RGB(235, 204, 201), RGB(240, 241, 244)
};
// RedOverDrive has a single UI thread and one application window per process.
inline const ThemePalette* colors = &darkPalette;

struct Canvas {
    HDC dc{};
    UINT dpi{96};
    int scale(int value) const { return MulDiv(value, dpi, 96); }
    RECT rect(int x, int y, int w, int h) const;
    void box(int x, int y, int w, int h, COLORREF fill) const;
    void panel(int x, int y, int w, int h, COLORREF fill = colors->panel, COLORREF border = colors->line, int radius = 12) const;
    void line(int x1, int y1, int x2, int y2, COLORREF color, int weight = 1) const;
    void circle(int x, int y, int diameter, COLORREF fill) const;
    void text(std::wstring_view value, int x, int y, int w, int h, Face face = Face::body,
              COLORREF color = colors->text, UINT align = DT_LEFT) const;
    void paragraph(std::wstring_view value, int x, int y, int w, int h, Face face, COLORREF color,
                   bool centerVertically = false) const;
    void icon(Glyph glyph, int x, int y, int size, COLORREF color) const;
    const std::array<HFONT, 7>* fonts{};
};

using WorkerResult = std::variant<Snapshot, Metrics, Operation, GameScanResult>;

class Worker {
public:
    using Task = std::function<WorkerResult(Driver&)>;
    using Callback = std::function<void(WorkerResult)>;
    Worker(HWND receiver, bool disabled, fs::path data);
    ~Worker();
    void run(Task task, Callback callback);
    void dispatch();
    void acknowledgeSettingsChange() { settingsChangeQueued_ = false; }
private:
    void loop(bool disabled, const fs::path& data);
    HWND receiver_{};
    std::mutex mutex_;
    std::condition_variable signal_;
    std::deque<std::pair<Task, Callback>> jobs_;
    std::deque<std::pair<WorkerResult, Callback>> ready_;
    bool stop_{};
    std::atomic_bool settingsChangeQueued_{};
    std::thread thread_;
};

class App {
public:
    App(HINSTANCE instance, bool disabled, fs::path data);
    ~App();
    int show(int command);
    static LRESULT CALLBACK windowProc(HWND window, UINT msg, WPARAM w, LPARAM l);
    static LRESULT CALLBACK contentProc(HWND window, UINT msg, WPARAM w, LPARAM l);
private:
    struct Control {
        HWND hwnd{};
        std::function<void()> action;
        std::optional<std::wstring> originalText;
        RECT bounds{};
        Style style{};
        bool seen{};
        Glyph glyph{};
    };
    struct GameId {
        std::wstring target;
        bool steam{};
    };
    struct GameGraphicsPlan {
        Edits edits;
        std::set<std::wstring> requiredParents;
        std::wstring error;
        bool inactive{};
    };
    enum class DisplayEdit { none, settings, gamma };
    enum class DisplaySection { controls, resolutions };
    static constexpr std::wstring_view gameGraphicsPrefix = L"game-gfx/";
    static constexpr auto graphicsDraftMode = L"game-gfx-mode";
    static constexpr int presetActionSize = 32, presetActionInset = 16, presetActionColumn = presetActionSize + 12;
    void setup();
    void applyTheme();
    void fonts();
    void windowIcons();
    void render(HWND window, bool shell);
    void drawShell(const Canvas* canvas);
    void drawEditBar(const Canvas* canvas);
    void updateEditBar();
    bool hasEditBar() const;
    bool canSubmitEdits() const;
    void layout(const Canvas* canvas);
    void sync(bool shell = true, bool scrollingList = false);
    void moveScroll(int value);
    void jumpToSection(int y);
    void scroll(int value);
    void wheelScroll(int delta);
    void drawScrollFrame();
    void scheduleScrollFrame(std::chrono::steady_clock::time_point frameStart);
    void stopScrollAnimation();
    int scrollLimit() const { return std::max(0, totalHeight_ - viewportHeight_); }
    int listScrollStart() const { return scroll_ / 96 * 96; }
    int thumbSize() const;
    int thumbY() const;
    void dragScrollbar(int y);
    void notify(std::wstring message);
    void drawButton(DRAWITEMSTRUCT& item);
    void drawMenuItem(const DRAWITEMSTRUCT& item);
    void measureMenuItem(MEASUREITEMSTRUCT& item) const;
    LRESULT drawTrackbar(NMHDR& item);
    static LRESULT CALLBACK editProc(HWND window, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data);
    void command(HWND sender, int code);
    void button(std::wstring key, std::wstring label, int x, int y, int w, int h,
                std::function<void()> action, Style style = Style::normal, bool enabled = true, Glyph glyph = Glyph::none);
    void setButtonTooltip(HWND button, bool add) const;
    HWND edit(std::wstring key, std::wstring accessibleLabel, std::wstring value, int x, int y, int w,
              std::optional<std::wstring> originalText = {}, bool enabled = true);
    void slider(const Field& field, const std::wstring& key, const std::wstring& value, std::optional<int> original,
                int x, int y, int w, bool enabled);
    HWND control(std::wstring key, const wchar_t* type, DWORD style, int x, int y, int w, int h);
    void choose(HWND anchor, const std::vector<std::wstring>& items, int current, std::function<void(size_t)> change);
    void navigate(Page page, int tab = 0, DisplaySection section = DisplaySection::controls);
    bool leaveDraft();
    void refresh(bool reconnect = false, std::wstring gpu = {}, std::wstring display = {}, bool automatic = false);
    bool hardwareRefreshReady() const;
    void updateHardwareRefreshTimer();
    void refreshAfterSettingsChange();
    void refreshAfterHardwareChange();
    void measure();
    void updateTimer();
    void accept(Snapshot snapshot, bool keepDraft = false);
    void work(Worker::Task task, std::function<void(Operation&)> onComplete = {}, DisplayEdit displayEdit = DisplayEdit::none);
    void apply();
    void preset(int value);
    void startAutoTuning(AutoTuningMode mode);
    std::vector<std::pair<std::wstring, std::map<std::wstring, std::wstring>>> graphicsProfiles() const;
    void stageProfile(const fs::path& file);
    void exportProfile();
    void exportSettings(Group group);
    void importSettings(Group group);
    void exportMetrics();
    void toggleMetricsLog();
    bool saveMetricsLog();
    void discard();

    void discoverGames(bool allStores = false);
    void resetShaderCache();
    void addGame();
    std::optional<size_t> findGame(const GameId& id) const;
    void showGameProfile(GameId id);
    void launchGame(const GameId& id);
    std::wstring requestGameLaunch(const Game& game, bool& launched, HANDLE* process = nullptr);
    static GameGraphicsPlan planGameGraphics(const Snapshot& snapshot, const GameGraphicsProfile& graphics,
                                            const std::wstring& gpu);
    static Operation applyGameGraphics(Driver& driver, const GameGraphicsProfile& graphics,
                                       const std::wstring& gpu, const std::wstring& display,
                                       std::vector<Edits>& applied);
    static Operation restoreGameGraphics(Driver& driver, std::vector<Edits>& applied);
    void restorePreviousGameGraphics(bool automatic = false);
    void stopTrackingGameProcess();
    void checkGameProcess();
    void saveGame(const GameId& id);
    void removeGame(const GameId& id);
    void stageGameGraphics(const GameId& id);
    void captureGameGraphics(const GameId& id);
    void changeGameExecutable(const GameId& id);
    void copyGamePath(const std::wstring& path);
    static bool canEditGameGraphics(const Field& field);
    static std::optional<GameGraphicsProfile> currentGameGraphics(const Snapshot& snapshot);
    void updateGameGraphicsActions();
    static std::wstring gameValueActionLabel(std::wstring_view field, bool included);
    void updateGameValueButton(const std::wstring& key, std::wstring_view field, bool included);
    enum class GameValueGroup { unchanged, include, exclude };
    bool hasSavedGameOptions(std::wstring_view parent, const std::map<std::wstring, int>& profile) const;
    bool gameGroupEdited(std::wstring_view parent) const;
    GameValueGroup gameValueGroup(const Field& field, const std::map<std::wstring, int>& profile) const;
    std::wstring gameGraphicsValue(const Field& field, const std::map<std::wstring, int>& profile) const;
    std::wstring stageGameValue(const Field& field, const std::wstring& original, std::wstring next,
                                bool explicitSelection = false);
    void clearGameGraphicsDraft();
    std::optional<GameGraphicsProfile> gameGraphicsBase(const Game& game) const;
    int gameProfile(const Canvas* canvas, const Game& game, int y, int width);
    void savePreferences(bool reset = false);
    void saveWindowState();
    void openPath(const fs::path& path);
    void settingRow(const Canvas* canvas, const Field& field, int x, int y, int w,
                    const std::map<std::wstring, int>* profile, bool compactOption, bool repeatedRequirement);
    int fieldRows(const Canvas* canvas, Group group, int y, int width);
    int settingRows(const Canvas* canvas, std::span<const Field* const> fields, int y, int width,
                    const std::map<std::wstring, int>* profile = nullptr);
    int graphicsRows(const Canvas* canvas, int y, int width, const std::map<std::wstring, int>* profile = nullptr);
    void quickProfilesButton(int x, int y, int width, bool fromHome);
    int title(const Canvas* c, std::wstring_view name, int width);
    int tabs(const Canvas* c, const std::vector<std::wstring>& labels, int y, int width);
    int home(const Canvas* c, int w);
    int gaming(const Canvas* c, int w);
    int performance(const Canvas* c, int w);
    int smart(const Canvas* c, int w);
    int settings(const Canvas* c, int w);
    void displaySelector(const Display* display, int x, int y);
    int displayResolutions(const Canvas* c, int y, int w);
    int displayGamma(const Canvas* c, int y, int w);
    std::optional<CustomResolution> customResolutionDraft() const;
    void addCustomResolution();
    void removeCustomResolution(const CustomResolution& mode);
    void applyDisplayGamma();
    void undoDisplayGamma();
    void previewPixelFormat(int format);
    void answerPixelFormatPreview(bool keep);
    bool pixelFormatCanBeConfirmed() const;
    bool canApplyDisplayGamma() const;
    bool canUndoDisplayGamma() const;
    int metricCards(const Canvas* c, const std::vector<Metric>& keys, int x, int y, int w);
    void plot(const Canvas* c, Metric id, int x, int y, int w, int h);
    void fanPlot(const Canvas* c, int x, int y, int w, int h);
    std::optional<fs::path> fileDialog(bool save, const wchar_t* title, const wchar_t* extension, const wchar_t* filter,
                                       const wchar_t* suggestedName = nullptr);
    std::wstring input(std::wstring_view key) const;
    const Field* inactiveDependency(const Field& field, const std::map<std::wstring, int>* profile = nullptr) const;
    static std::wstring dependencyHint(const Field& field, const Field& parent);
    bool validEdits(Edits& edits, std::wstring& reason) const;
    const Device* device() const;
    std::wstring gpuLabel(const Device& gpu, bool details = false) const;
    const Display* display() const;
    bool tuningPage() const { return page_ == Page::performance && tab_ == 1; }
    bool displayPage() const { return page_ == Page::settings && tab_ == 1; }
    bool resolutionsPage() const { return displayPage() && displaySection_ == DisplaySection::resolutions; }
    bool gameProfilePage() const { return page_ == Page::gaming && tab_ == 2 && selectedGame_.has_value(); }
    bool telemetryPage() const { return (page_ == Page::home && prefs_.monitorHome) ||
                                      (page_ == Page::performance && tab_ == 0); }
    bool telemetryActive() const;
    fs::path localFile(const wchar_t* name) const { return local_.empty() ? fs::path{} : local_ / name; }
    int px(int logical) const { return MulDiv(logical, dpi_, 96); }
    int dp(int pixel) const { return MulDiv(pixel, 96, dpi_); }

    HINSTANCE instance_{};
    ULONG_PTR drawingToken_{};
    HWND hwnd_{}, viewport_{}, tooltip_{};
    HICON windowIcon_{}, captionIcon_{};
    HANDLE scrollTimer_{};
    UINT dpi_{96};
    int scroll_{}, totalHeight_{}, viewportHeight_{}, layoutWidth_{}, scrollDrag_{-1}, scrollFrom_{};
    double scrollTarget_{};
    bool scrollFramePending_{};
    bool keyboardFocus_{};
    std::chrono::steady_clock::time_point scrollStarted_{};
    std::chrono::microseconds scrollInterval_{};
    bool shellLayout_{}, building_{}, settingText_{}, disabled_{}, busy_{}, samplePending_{}, searchingGames_{},
         scanned_{}, preferencesUnreadable_{}, libraryUnreadable_{}, metricsWarning_{}, lastMaximized_{};
    bool hardwareRefreshPending_{}, settingsRefreshPending_{}, hardwareRefreshArmed_{}, choosing_{};
    std::optional<GameId> selectedGame_;
    struct GammaUndo {
        std::wstring display, identity, colorTarget;
        DisplayGamma original, applied;
    };
    std::optional<GammaUndo> gammaUndo_;
    struct PixelFormatPreview {
        std::mutex mutex;
        std::condition_variable changed;
        std::optional<bool> keep;
        std::chrono::steady_clock::time_point deadline{};
    };
    std::shared_ptr<PixelFormatPreview> pixelFormatPreview_;
    std::chrono::steady_clock::time_point pixelFormatDeadline_{};
    Page page_{Page::home};
    int tab_{};
    DisplaySection displaySection_{DisplaySection::controls};
    std::unique_ptr<Worker> worker_;
    std::array<HFONT, 7> fonts_{};
    HBRUSH editBackground_{};
    std::map<std::wstring, Control> controls_;
    std::map<std::wstring, std::wstring> draft_;
    std::set<std::wstring> explicitlyIncludedGameValues_;
    void clearDraft() { draft_.clear(); explicitlyIncludedGameValues_.clear(); }
    Snapshot snapshot_;
    std::wstring selectedGpuKey_;
    Metrics metrics_;
    std::deque<Metrics> history_, recordedMetrics_;
    std::wstring recordingGpu_;
    bool trackingRequested_{};
    std::wstring notice_, gameSearch_;
    fs::path local_;
    Preferences prefs_;
    std::vector<Game> games_;
    std::vector<Edits> gameGraphicsRestore_;
    HANDLE trackedGameProcess_{};
    struct LauncherGameTracking {
        fs::path executable;
        FILETIME requested{};
        std::chrono::steady_clock::time_point deadline;
        std::optional<std::chrono::steady_clock::time_point> exited;
    };
    std::optional<LauncherGameTracking> launcherGameTracking_;
};

int probe(const fs::path& file, bool disabled);

} // namespace at
