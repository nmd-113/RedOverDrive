#include "ui.h"

#include <shellapi.h>

#include <algorithm>
#include <cerrno>
#include <ctime>
#include <cwchar>

namespace at {
namespace {

constexpr int margin = 26;
bool sameTarget(const std::wstring& left, const std::wstring& right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

} // namespace

bool App::canEditGameGraphics(const Field& field) {
    return field.group == Group::graphics && field.value && !field.readOnly && !field.systemWide && field.accepts(*field.value);
}

std::optional<size_t> App::findGame(const GameId& id) const {
    const auto found = std::ranges::find_if(games_, [&](const Game& game) {
        return game.steam == id.steam && sameTarget(game.target, id.target);
    });
    if (found == games_.end()) return std::nullopt;
    return static_cast<size_t>(found - games_.begin());
}

void App::showGameProfile(GameId id) {
    if (!findGame(id) || !leaveDraft()) return;
    selectedGame_ = std::move(id);
    if (page_ != Page::gaming || tab_ != 2) {
        navigate(Page::gaming, 2);
    } else {
        scroll_ = 0;
        stopScrollAnimation();
        notify(L"");
        sync(false);
    }
}

std::optional<GameGraphicsProfile> App::gameGraphicsBase(const Game& game) const {
    const auto mode = draft_.find(graphicsDraftMode);
    if (mode == draft_.end()) return game.graphics;
    if (mode->second == L"clear") return std::nullopt;
    const auto* gpu = device();
    if (!gpu) return std::nullopt;
    GameGraphicsProfile captured{gpu->modelKey, gpu->name, {}};
    for (const auto& field : snapshot_.fields) {
        if (canEditGameGraphics(field) && (!field.needsParent(*field.value) || !inactiveDependency(field)))
            captured.values.emplace(field.key, *field.value);
    }
    return captured;
}

void App::stageGameGraphics(const GameId& id) {
    const auto index = findGame(id);
    if (!index || !games_[*index].graphics || busy_) return;
    if (!draft_.empty()) { notify(L"Save or discard the profile edits before staging its graphics settings."); return; }
    const auto& graphics = *games_[*index].graphics;
    const auto* gpu = device();
    if (!gpu || gpu->modelKey != graphics.gpuModel) {
        notify(L"Select the GPU model that this profile was saved for.");
        return;
    }
    std::map<std::wstring, std::wstring> values;
    bool inactive = false, unreadableUntilApplied = false;
    for (const auto& [key, value] : graphics.values) {
        const auto field = std::ranges::find(snapshot_.fields, key, &Field::key);
        if (field != snapshot_.fields.end() && field->needsParent(value) && inactiveDependency(*field, &graphics.values)) {
            inactive = true;
            continue;
        }
        if (field != snapshot_.fields.end() && field->readAfterParentChange && !field->systemWide && field->accepts(value)) {
            unreadableUntilApplied = true;
            continue;
        }
        if (field == snapshot_.fields.end() || !canEditGameGraphics(*field) || !field->accepts(value)) {
            const auto label = field == snapshot_.fields.end() ? key : field->name;
            notify(label + L" is unavailable or out of range. Edit the saved game profile before staging.");
            return;
        }
        if (*field->value != value) values.emplace(L"value/" + key, std::to_wstring(value));
    }
    navigate(Page::gaming, 1);
    draft_ = std::move(values);
    if (unreadableUntilApplied)
        notify(L"Apply the required settings, then review the preset again to load values the driver cannot read yet.");
    else if (inactive)
        notify(L"Settings with inactive parent controls were skipped. Any staged changes apply to all games.");
    else notify(draft_.empty() ? L"The selected GPU already matches this preset." :
                L"Preset loaded for review. Apply changes the selected GPU for all games.");
    sync(false);
}

void App::captureGameGraphics(const GameId& id) {
    if (busy_ || snapshot_.gpu.empty() || !findGame(id)) return;
    busy_ = true;
    notify(L"Reading the selected GPU's current graphics settings…");
    sync();
    updateTimer();
    const auto gpuKey = snapshot_.gpu;
    worker_->run([gpuKey, displayKey = snapshot_.display](Driver& driver) -> WorkerResult {
        return driver.refresh(gpuKey, displayKey);
    }, [this, gpuKey, id](WorkerResult result) {
        auto current = std::get<Snapshot>(std::move(result));
        const bool stillEditing = page_ == Page::gaming && tab_ == 2 && selectedGame_ &&
            selectedGame_->steam == id.steam && sameTarget(selectedGame_->target, id.target);
        const auto gpu = std::ranges::find(current.devices, gpuKey, &Device::key);
        if (stillEditing) {
            if (current.gpu == gpuKey && gpu != current.devices.end() && !gpu->modelKey.empty() &&
                std::ranges::any_of(current.fields, canEditGameGraphics)) {
                std::erase_if(draft_, [](const auto& entry) { return entry.first.starts_with(gameGraphicsPrefix); });
                draft_[graphicsDraftMode] = L"capture";
                notify(L"Current GPU settings copied. Select Save Profile to keep the preset.");
            } else {
                notify(L"The selected GPU's graphics settings could not be captured.");
            }
        } else {
            notify(L"");
        }
        accept(std::move(current), stillEditing);
    });
}

void App::saveGame(const GameId& id) {
    const auto index = findGame(id);
    if (!index || libraryUnreadable_ || busy_) return;
    auto& game = games_[*index];
    auto next = game;
    const auto applyText = [&](const wchar_t* key, std::wstring& value) {
        if (const auto staged = draft_.find(key); staged != draft_.end()) value = staged->second;
    };
    applyText(L"game-edit/name", next.name);
    if (next.name.find_first_not_of(L" \t\r\n") == next.name.npos) {
        notify(L"Enter a name for the game.");
        return;
    }
    applyText(L"game-edit/note", next.note);
    if (!next.steam) {
        applyText(L"game-edit/arguments", next.arguments);
        applyText(L"game-edit/executable", next.target);
        if (const auto duplicate = findGame({next.target, false}); duplicate && duplicate != index) {
            notify(L"That executable is already in your library.");
            return;
        }
    }
    next.graphics = gameGraphicsBase(game);
    const auto* gpu = device();
    for (const auto& [path, text] : draft_) {
        if (!path.starts_with(gameGraphicsPrefix)) continue;
        const auto key = path.substr(gameGraphicsPrefix.size());
        if (text.empty()) {
            if (next.graphics) next.graphics->values.erase(key);
            continue;
        }
        const auto field = std::ranges::find(snapshot_.fields, key, &Field::key);
        wchar_t* end{};
        errno = 0;
        const int value = std::wcstol(text.c_str(), &end, 10);
        if (!gpu || gpu->modelKey.empty() || (next.graphics && next.graphics->gpuModel != gpu->modelKey) ||
            field == snapshot_.fields.end() || !canEditGameGraphics(*field) ||
            errno == ERANGE || end == text.c_str() || *end != L'\0' || !field->accepts(value)) {
            const auto label = field == snapshot_.fields.end() ? key : field->name;
            notify(L"Enter a supported value for " + label + L" or clear it.");
            return;
        }
        if (!next.graphics) next.graphics = GameGraphicsProfile{gpu->modelKey, gpu->name, {}};
        next.graphics->values[key] = value;
    }
    if (next.graphics && next.graphics->values.empty()) next.graphics.reset();
    std::swap(game, next);
    if (!writeLibrary(localFile(L"games.atdata"), games_)) {
        std::swap(game, next);
        notify(L"Could not save the game profile.");
        return;
    }
    selectedGame_ = GameId{game.target, game.steam};
    draft_.clear();
    notify(L"Game profile saved.");
    sync(false);
}

void App::changeGameExecutable(const GameId& id) {
    if (id.steam || !findGame(id) || busy_) return;
    const auto file = fileDialog(false, L"Choose a game executable", L"*.exe", L"Windows application");
    if (!file) return;
    if (_wcsicmp(file->extension().c_str(), L".exe") != 0) { notify(L"Choose a Windows executable."); return; }
    if (const auto duplicate = findGame({file->wstring(), false}); duplicate && duplicate != findGame(id)) {
        notify(L"That executable is already in your library.");
        return;
    }
    draft_[L"game-edit/executable"] = file->wstring();
    notify(L"Executable selected. Save to update the game profile.");
    sync(false);
}

void App::copyGamePath(const std::wstring& path) {
    const auto size = (path.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!memory) { notify(L"Could not copy the path."); return; }
    auto* buffer = static_cast<wchar_t*>(GlobalLock(memory));
    if (!buffer) {
        GlobalFree(memory);
        notify(L"Could not copy the path.");
        return;
    }
    std::ranges::copy(path, buffer);
    buffer[path.size()] = L'\0';
    GlobalUnlock(memory);
    bool copied = false;
    if (OpenClipboard(hwnd_)) {
        copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
        CloseClipboard();
    }
    if (!copied) GlobalFree(memory);
    notify(copied ? L"Executable path copied." : L"Could not copy the path.");
}

void App::discoverGames() {
    if (libraryUnreadable_) { notify(L"The game library file could not be read. Its contents were preserved."); return; }
    if (searchingGames_) return;
    searchingGames_ = true;
    sync(false);
    worker_->run([](Driver&) -> WorkerResult { return scanSteam(); }, [this](WorkerResult result) {
        auto found = std::get<std::vector<Game>>(std::move(result));
        size_t inserted = 0;
        for (auto& game : found) {
            if (games_.size() >= 1000) break;
            if (!findGame({game.target, true})) { games_.push_back(std::move(game)); ++inserted; }
        }
        const bool saved = writeLibrary(localFile(L"games.atdata"), games_);
        if (!saved) games_.resize(games_.size() - inserted);
        searchingGames_ = false;
        scanned_ = true;
        if (page_ == Page::gaming && tab_ == 0) {
            notify(saved ? std::to_wstring(inserted) + L" new Steam games found." : L"Could not save library.");
            sync(false);
        }
    });
}

void App::addGame() {
    if (libraryUnreadable_) { notify(L"The game library file could not be read. Its contents were preserved."); return; }
    const auto file = fileDialog(false, L"Add a game executable", L"*.exe", L"Windows application");
    if (!file) return;
    if (_wcsicmp(file->extension().c_str(), L".exe") != 0) { notify(L"Choose a Windows executable."); return; }
    GameId id{file->wstring(), false};
    if (findGame(id)) { showGameProfile(id); notify(L"This game is already in your library."); return; }
    games_.push_back({file->stem().wstring(), id.target, L"", 0, false});
    if (!writeLibrary(localFile(L"games.atdata"), games_)) {
        games_.pop_back();
        notify(L"Could not save library.");
        return;
    }
    showGameProfile(std::move(id));
    notify(L"Game added to the library.");
}

void App::launchGame(const GameId& id) {
    const auto index = findGame(id);
    if (!index) return;
    if (page_ == Page::gaming && tab_ == 2 && !draft_.empty()) {
        notify(L"Save or discard the profile edits before launching.");
        return;
    }
    const auto game = games_[*index];
    const auto path = fs::path(game.target);
    std::error_code error;
    if (!game.steam && !fs::is_regular_file(path, error)) {
        showGameProfile(id);
        notify(L"The executable is missing. Choose its new location in the profile.");
        return;
    }
    const auto target = game.steam ? L"steam://rungameid/" + game.target : game.target;
    const auto folder = path.parent_path();
    const wchar_t* args = game.steam || game.arguments.empty() ? nullptr : game.arguments.c_str();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd_, L"open", target.c_str(), args,
        game.steam ? nullptr : folder.c_str(), SW_SHOWNORMAL)) <= 32) { notify(L"Could not launch the game."); return; }
    if (const auto launched = findGame(id)) games_[*launched].lastLaunch = static_cast<std::int64_t>(std::time(nullptr));
    const bool saved = writeLibrary(localFile(L"games.atdata"), games_);
    notify(saved ? L"Game launch requested." : L"Game launch requested. Could not save launch history.");
    sync(false);
}

void App::removeGame(const GameId& id) {
    if (libraryUnreadable_ || MessageBoxW(hwnd_, L"Remove this game and its profile from the library?",
        L"Remove game", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    const auto index = findGame(id);
    if (!index) return;
    auto copy = games_;
    copy.erase(copy.begin() + static_cast<std::ptrdiff_t>(*index));
    if (!writeLibrary(localFile(L"games.atdata"), copy)) { notify(L"Could not update library."); return; }
    games_ = std::move(copy);
    draft_.clear();
    selectedGame_.reset();
    navigate(Page::gaming);
    notify(L"Game removed from the library.");
    sync(false);
}

void App::updateGameGraphicsActions() {
    if (!gameProfilePage()) return;
    const auto index = findGame(*selectedGame_);
    if (!index) return;
    const auto& saved = games_[*index].graphics;
    const auto* gpu = device();
    if (const auto review = controls_.find(L"game-stage-graphics"); review != controls_.end())
        EnableWindow(review->second.hwnd, !busy_ && draft_.empty() && saved && gpu && saved->gpuModel == gpu->modelKey);
    if (const auto clear = controls_.find(L"game-clear-graphics"); clear != controls_.end()) {
        const auto mode = draft_.find(graphicsDraftMode);
        const bool hasBase = mode == draft_.end() ? saved.has_value() : mode->second == L"capture";
        const bool edited = std::ranges::any_of(draft_, [](const auto& entry) { return entry.first.starts_with(gameGraphicsPrefix); });
        EnableWindow(clear->second.hwnd, !busy_ && (hasBase || edited));
    }
}

int App::gameProfile(const Canvas* c, const Game& game, int y, int w) {
    const GameId id{game.target, game.steam};
    const auto stagedPath = draft_.find(L"game-edit/executable");
    const auto path = stagedPath == draft_.end() ? game.target : stagedPath->second;
    const int metadataHeight = game.steam ? 202 : 310;
    const int columnWidth = (w - 50) / 2;
    if (c) {
        c->panel(margin, y, w, metadataHeight);
        c->text(game.name, margin + 18, y + 9, w - 120, 35, Face::section);
        c->text(game.steam ? L"Steam app " + game.target : path, margin + 18, y + 47, w - 36, 24, Face::secondary, Color::muted,
                game.steam ? DT_LEFT : DT_PATH_ELLIPSIS);
        c->text(L"Display name", margin + 18, y + 82, columnWidth, 22, Face::label);
        c->text(L"Profile note", margin + 32 + columnWidth, y + 82, columnWidth, 22, Face::label);
        if (!game.steam) {
            c->text(L"Launch arguments", margin + 18, y + 136, w - 36, 22, Face::label);
        }
    }
    auto gameEdit = [&](const wchar_t* key, const wchar_t* label, const std::wstring& value, int x, int row, int width) {
        const auto staged = draft_.find(key);
        edit(key, label, staged == draft_.end() ? value : staged->second, x, y + row, width, value);
    };
    gameEdit(L"game-edit/name", L"Display name", game.name, margin + 18, 103, columnWidth);
    gameEdit(L"game-edit/note", L"Profile note", game.note, margin + 32 + columnWidth, 103, columnWidth);
    if (!game.steam) {
        gameEdit(L"game-edit/arguments", L"Launch arguments", game.arguments, margin + 18, 159, w - 36);
        constexpr int toolGap = 8, executableWidth = 162, copyWidth = 144;
        const int exeX = margin + 18, copyX = exeX + executableWidth + toolGap, graphicsX = copyX + copyWidth + toolGap;
        button(L"game-exe", L"Change Executable", exeX, y + 197, executableWidth, 34,
            [this, id] { changeGameExecutable(id); }, Style::normal, !busy_, Glyph::folder);
        button(L"game-copy-path", L"Copy EXE Path", copyX, y + 197, copyWidth, 34,
            [this, path] { copyGamePath(path); }, Style::normal, true, Glyph::copy);
        button(L"windows-graphics", L"Windows Graphics Settings", graphicsX, y + 197, std::min(224, margin + w - 18 - graphicsX), 34,
            [this] { openPath(L"ms-settings:display-advancedgraphics"); }, Style::normal, true, Glyph::monitor);
    }
    button(L"game-play", L"Launch", margin + w - 104, y + 13, 86, 32,
        [this, id] { launchGame(id); }, Style::normal, true, Glyph::play);
    button(L"game-remove", L"Remove Game", margin + 18, y + metadataHeight - 48, 136, 32,
        [this, id] { removeGame(id); }, Style::normal, !busy_, Glyph::trash);
    y += metadataHeight + 20;

    const auto graphics = gameGraphicsBase(game);
    const auto* gpu = device();
    const bool matching = gpu && !gpu->modelKey.empty() && (!graphics || graphics->gpuModel == gpu->modelKey);
    const bool canCapture = gpu && !gpu->modelKey.empty() && std::ranges::any_of(snapshot_.fields, canEditGameGraphics);
    if (c) {
        c->panel(margin, y, w, 202);
        c->text(L"Graphics preset", margin + 18, y + 8, w - 36, 32, Face::section);
        c->text(L"Automatic settings on launch: Unavailable", margin + 18, y + 44, w - 36, 22, Face::label, Color::muted);
        c->paragraph(L"Review Preset opens Global Graphics. Apply there changes the selected GPU for all games.",
            margin + 18, y + 72, w - 36, 38, Face::body, Color::muted);
        const auto status = graphics ? L"Preset for " + (graphics->gpuName.empty() ? graphics->gpuModel : graphics->gpuName) :
            canCapture ? L"Edit a setting or select + to include its current GPU value." :
                L"Select a supported GPU to create a preset.";
        c->paragraph(status, margin + 18, y + 114, w - 36, 36, Face::secondary, Color::muted);
    }
    button(L"game-stage-graphics", L"Review Preset", margin + 18, y + 153, 128, 33,
        [this, id] { stageGameGraphics(id); }, Style::accent, !busy_ && draft_.empty() && matching && game.graphics.has_value());
    button(L"game-capture-graphics", L"Copy Current Settings", margin + 154, y + 153, 190, 33,
        [this, id] { captureGameGraphics(id); }, Style::normal, !busy_ && canCapture, Glyph::copy);
    button(L"game-clear-graphics", L"Clear Preset", margin + 352, y + 153, 114, 33, [this] {
        std::erase_if(draft_, [](const auto& entry) { return entry.first.starts_with(gameGraphicsPrefix); });
        draft_[graphicsDraftMode] = L"clear";
        notify(L"Preset cleared in the editor. Select Save Profile to keep this change.");
        sync(false);
    }, Style::normal, !busy_ && (graphics.has_value() ||
        std::ranges::any_of(draft_, [](const auto& entry) { return entry.first.starts_with(gameGraphicsPrefix); })));
    y += 216;

    if (graphics && c && !matching)
        c->text(L"Select this profile's GPU model to edit or stage the saved values.", margin, y, w, 22, Face::secondary, Color::muted);
    if (graphics && !matching) y += 27;
    if (matching && canCapture) {
        const std::map<std::wstring, int> empty;
        y = fieldRows(c, Group::graphics, y, w, graphics ? &graphics->values : &empty);
    }
    if (graphics) for (const auto& [field, value] : graphics->values) {
        const auto supported = std::ranges::find(snapshot_.fields, field, &Field::key);
        if (matching && supported != snapshot_.fields.end() && canEditGameGraphics(*supported)) continue;
        const auto key = std::wstring(gameGraphicsPrefix) + field;
        const auto staged = draft_.find(key);
        if (staged != draft_.end() && staged->second.empty()) continue;
        const auto& label = supported == snapshot_.fields.end() ? field : supported->name;
        if (c) {
            c->panel(margin, y, w, 55);
            c->text(label, margin + 17, y + 4, w - 82, 21, Face::label);
            c->text(L"Saved " + std::to_wstring(value) + L"   ·   editing unavailable", margin + 17,
                y + 25, w - 82, 24, Face::secondary, Color::subtle);
        }
        button(L"game-gfx-remove/" + field, gameValueActionLabel(label, true),
               margin + w - presetActionInset - presetActionSize, y + 11, presetActionSize, presetActionSize, [this, key] {
            draft_[key] = L"";
            sync(false);
        }, Style::clearValue, !busy_);
        y += 61;
    }
    return y + 18;
}

int App::gaming(const Canvas* c, int width) {
    const int w = width - margin * 2;
    int y = title(c, L"Gaming", width);
    y = tabs(c, gameProfilePage() ? std::vector<std::wstring>{L"Game Library", L"Global Graphics", L"Game Profile"} :
        std::vector<std::wstring>{L"Game Library", L"Global Graphics"}, y, width);
    if (tab_ == 1) {
        if (c) c->text(L"Applies to the selected GPU unless marked otherwise", margin, y, w, 23, Face::body, Color::muted);
        return fieldRows(c, Group::graphics, y + 30, w) + 10;
    }
    if (gameProfilePage())
        if (const auto index = findGame(*selectedGame_)) return gameProfile(c, games_[*index], y, w);
    if (c) c->text(searchingGames_ ? L"Scanning Steam libraries…" : std::to_wstring(games_.size()) +
        (games_.size() == 1 ? L" game" : L" games"), margin, y, w - 265, 36, Face::label, Color::muted);
    button(L"steam", L"Scan Steam", margin + w - 250, y, 122, 36, [this] { discoverGames(); },
        Style::normal, !searchingGames_ && !libraryUnreadable_, Glyph::search);
    button(L"add-game", L"Add Game", margin + w - 116, y, 116, 36,
        [this] { addGame(); }, Style::accent, !libraryUnreadable_, Glyph::plus);
    y += 50;
    if (games_.empty()) {
        if (c) {
            c->panel(margin, y, w, 115);
            c->text(libraryUnreadable_ ? L"Game library could not be read" : L"No games in your library",
                margin + 18, y + 18, w - 36, 30, Face::section);
            c->text(libraryUnreadable_ ? L"The existing file was preserved. Open the data folder in Settings." :
                L"Scan a Steam library or add a Windows executable.", margin + 18, y + 55, w - 36, 28, Face::body, Color::muted);
        }
        return y + 143;
    }
    if (c) c->text(L"Search games", margin, y, 105, 30, Face::label, Color::muted);
    edit(L"game-search", L"Search by title or executable", gameSearch_, margin + 104, y, w - 194);
    button(L"clear-game-search", L"Clear", margin + w - 80, y, 80, 30, [this] {
        gameSearch_.clear();
        sync(false);
        if (const auto search = controls_.find(L"game-search"); search != controls_.end()) SetFocus(search->second.hwnd);
    }, Style::normal, !gameSearch_.empty());
    y += 46;
    const auto contains = [&](const std::wstring& value) {
        return !value.empty() && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
            value.c_str(), static_cast<int>(value.size()), gameSearch_.c_str(), static_cast<int>(gameSearch_.size()),
            nullptr, nullptr, nullptr, 0) >= 0;
    };
    bool any = false;
    for (size_t i = 0; i < games_.size(); ++i) {
        const auto& game = games_[i];
        if (!gameSearch_.empty() && !contains(game.name) && !contains(game.target)) continue;
        any = true;
        if (c && y + 72 >= scroll_ && y <= scroll_ + viewportHeight_) {
            c->panel(margin, y, w, 65);
            c->icon(Glyph::gamepad, margin + 18, y + 22, 21, Color::accent);
            c->text(game.name, margin + 52, y + 9, w - 274, 24, Face::label);
            const std::wstring detail = game.steam ? L"Steam" : L"Local executable";
            c->text(game.graphics ? detail + L"   ·   Graphics preset saved" : detail, margin + 52,
                y + 33, w - 274, 20, Face::secondary, Color::muted);
        }
        if (y + 190 >= listScrollStart() && y <= listScrollStart() + viewportHeight_ + 120) {
            const GameId id{game.target, game.steam};
            button(L"game-profile/" + std::to_wstring(i), L"Profile", margin + w - 200, y + 16, 86, 33,
                [this, id] { showGameProfile(id); }, Style::normal, true, Glyph::sliders);
            button(L"game-launch/" + std::to_wstring(i), L"Launch", margin + w - 105, y + 16, 86, 33,
                [this, id] { launchGame(id); }, Style::normal, true, Glyph::play);
        }
        y += 75;
    }
    if (!any) {
        if (c) c->text(L"No matching games", margin, y, w, 44, Face::section);
        y += 55;
    }
    return y + 15;
}

} // namespace at
