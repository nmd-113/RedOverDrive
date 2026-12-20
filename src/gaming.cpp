#include "ui.h"

#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cerrno>
#include <ctime>
#include <cwchar>
#include <memory>

namespace at {
#ifdef REDOVERDRIVE_TEST_GAME_PROTOCOLS
bool launchTestGameProtocol(std::wstring_view uri);
#endif
namespace {

constexpr int margin = 26;
bool sameTarget(const std::wstring& left, const std::wstring& right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::optional<HANDLE> findLaunchedGameProcess(const fs::path& executable, const FILETIME& requested) {
    DWORD session{};
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) return std::nullopt;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return std::nullopt;
    const auto filename = executable.filename().wstring();
    PROCESSENTRY32W entry{sizeof(entry)};
    BOOL available = Process32FirstW(snapshot, &entry);
    HANDLE match{};
    bool uncertain = false;
    for (; available; available = Process32NextW(snapshot, &entry)) {
        if (!sameTarget(entry.szExeFile, filename)) continue;
        DWORD candidateSession{};
        if (!ProcessIdToSessionId(entry.th32ProcessID, &candidateSession) || candidateSession != session) continue;
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, entry.th32ProcessID);
        if (!process) {
            uncertain |= GetLastError() != ERROR_INVALID_PARAMETER;
            continue;
        }
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) {
            uncertain |= WaitForSingleObject(process, 0) != WAIT_OBJECT_0;
        } else if (CompareFileTime(&created, &requested) >= 0) {
            std::wstring image(32768, L'\0');
            DWORD length = static_cast<DWORD>(image.size());
            if (QueryFullProcessImageNameW(process, 0, image.data(), &length)) {
                image.resize(length);
                std::error_code error;
                const auto resolved = fs::canonical(image, error);
                if (!error && sameTarget(resolved.native(), executable.native()) &&
                    WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                    match = process;
                    break;
                }
                if (error) uncertain |= WaitForSingleObject(process, 0) != WAIT_OBJECT_0;
            } else uncertain |= WaitForSingleObject(process, 0) != WAIT_OBJECT_0;
        }
        CloseHandle(process);
    }
    const bool complete = match || GetLastError() == ERROR_NO_MORE_FILES;
    CloseHandle(snapshot);
    if (!match && (!complete || uncertain)) return std::nullopt;
    return match;
}

} // namespace

bool App::canEditGameGraphics(const Field& field) {
    return field.group == Group::graphics && field.value && !field.readOnly && !field.systemWide && field.accepts(*field.value);
}

bool App::hasSavedGameOptions(std::wstring_view parent, const std::map<std::wstring, int>& profile) const {
    return std::ranges::any_of(snapshot_.fields, [&](const Field& field) {
        return field.group == Group::graphics && field.dependency.parent == parent && profile.contains(field.key);
    });
}

bool App::gameGroupEdited(std::wstring_view parent) const {
    if (draft_.contains(std::wstring(gameGraphicsPrefix) + std::wstring(parent))) return true;
    return std::ranges::any_of(snapshot_.fields, [&](const Field& field) {
        return field.group == Group::graphics && field.dependency.parent == parent &&
            draft_.contains(std::wstring(gameGraphicsPrefix) + field.key);
    });
}

App::GameValueGroup App::gameValueGroup(const Field& field, const std::map<std::wstring, int>& profile) const {
    const auto& dependency = field.dependency;
    if (dependency.parent.empty()) return GameValueGroup::unchanged;
    const auto parent = draft_.find(std::wstring(gameGraphicsPrefix) + dependency.parent);
    if (parent != draft_.end()) {
        return parent->second == std::to_wstring(dependency.required) ||
            (dependency.alternate && parent->second == std::to_wstring(*dependency.alternate)) ?
            GameValueGroup::include : GameValueGroup::exclude;
    }
    const auto saved = profile.find(dependency.parent);
    if (saved != profile.end())
        return dependency.allows(saved->second) ? GameValueGroup::include : GameValueGroup::unchanged;
    // Older presets could save an option while inheriting its controller from the GPU.
    const auto controller = std::ranges::find(snapshot_.fields, dependency.parent, &Field::key);
    return controller != snapshot_.fields.end() && dependency.allows(controller->value) &&
        hasSavedGameOptions(dependency.parent, profile) ? GameValueGroup::include : GameValueGroup::unchanged;
}

std::wstring App::gameGraphicsValue(const Field& field, const std::map<std::wstring, int>& profile) const {
    // Keep individual edits while a parent is temporarily disabled so undo can reveal them again.
    const auto group = gameValueGroup(field, profile);
    if (group == GameValueGroup::exclude) return {};
    const auto key = std::wstring(gameGraphicsPrefix) + field.key;
    if (const auto staged = draft_.find(key); staged != draft_.end()) return staged->second;
    if (const auto saved = profile.find(field.key); saved != profile.end()) return std::to_wstring(saved->second);
    if (group == GameValueGroup::include && canEditGameGraphics(field) && gameGroupEdited(field.dependency.parent))
        return std::to_wstring(*field.value);
    return {};
}

std::wstring App::stageGameValue(const Field& field, const std::wstring& original,
                                 std::wstring next, bool explicitSelection) {
    const auto key = std::wstring(gameGraphicsPrefix) + field.key;
    const auto current = std::to_wstring(*field.value);
    if (next.empty() && !field.dependency.parent.empty()) next = original.empty() ? current : original;
    if (next.empty()) explicitlyIncludedGameValues_.erase(key);
    else if (explicitSelection && original.empty()) explicitlyIncludedGameValues_.insert(key);

    // An edited inherited value becomes inherited again when it matches the GPU.
    // An explicit Include action must still be able to save that same value.
    if (original.empty() && next == current && !explicitlyIncludedGameValues_.contains(key)) next.clear();
    const auto index = selectedGame_ && (!field.dependency.parent.empty() || next.empty()) ?
        findGame(*selectedGame_) : std::nullopt;
    const auto graphics = index ? gameGraphicsBase(games_[*index]) : std::nullopt;
    const std::map<std::wstring, int> empty;
    const auto& profile = graphics ? graphics->values : empty;
    const bool clearsLegacyGroup = explicitSelection && next.empty() && hasSavedGameOptions(field.key, profile);
    if (next == original && !clearsLegacyGroup) {
        draft_.erase(key);
        if (next.empty() && !hasSavedGameOptions(field.key, profile)) {
            for (const auto& option : snapshot_.fields)
                if (option.dependency.parent == field.key) draft_.erase(std::wstring(gameGraphicsPrefix) + option.key);
        }
    } else draft_[key] = next;
    return field.dependency.parent.empty() ? next : gameGraphicsValue(field, profile);
}

void App::clearGameGraphicsDraft() {
    std::erase_if(draft_, [](const auto& entry) { return entry.first.starts_with(gameGraphicsPrefix); });
    explicitlyIncludedGameValues_.clear();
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
    return currentGameGraphics(snapshot_);
}

std::optional<GameGraphicsProfile> App::currentGameGraphics(const Snapshot& snapshot) {
    const auto gpu = std::ranges::find(snapshot.devices, snapshot.gpu, &Device::key);
    if (gpu == snapshot.devices.end() || gpu->modelKey.empty()) return std::nullopt;
    GameGraphicsProfile captured{gpu->modelKey, gpu->name, {}};
    for (const auto& field : snapshot.fields) {
        if (!canEditGameGraphics(field)) continue;
        if (field.needsParent(*field.value)) {
            const auto parent = std::ranges::find(snapshot.fields, field.dependency.parent, &Field::key);
            if (parent == snapshot.fields.end() || !field.dependency.allows(parent->value)) continue;
        }
        captured.values.emplace(field.key, *field.value);
    }
    return captured.values.empty() ? std::nullopt : std::optional(std::move(captured));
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
    const auto plan = planGameGraphics(snapshot_, graphics, gpu->key);
    if (!plan.error.empty()) { notify(plan.error); return; }
    std::map<std::wstring, std::wstring> values;
    for (const auto& change : plan.edits.fields)
        if (change.expected != change.value) values.emplace(L"value/" + change.key, std::to_wstring(change.value));
    navigate(Page::gaming, 1);
    draft_ = std::move(values);
    if (!plan.requiredParents.empty())
        notify(L"Apply the required settings, then review the preset again to load values the driver cannot read yet.");
    else if (plan.inactive)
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
        if (stillEditing) {
            const auto index = findGame(id);
            const auto captured = currentGameGraphics(current);
            if (index && current.gpu == gpuKey && captured) {
                clearGameGraphicsDraft();
                if (captured == games_[*index].graphics) {
                    draft_.erase(graphicsDraftMode);
                    notify(L"Current GPU settings already match the saved preset.");
                } else {
                    draft_[graphicsDraftMode] = L"capture";
                    notify(L"Current GPU settings copied. Select Save Profile to keep the preset.");
                }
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
    if (next.usesLauncher()) {
        applyText(L"game-edit/tracked-executable", next.trackedExecutable);
    }
    if (!next.usesLauncher()) {
        applyText(L"game-edit/arguments", next.arguments);
        applyText(L"game-edit/executable", next.target);
        if (!sameTarget(next.target, game.target)) next.restoreGraphicsOnExit = false;
        if (const auto duplicate = findGame({next.target, false}); duplicate && duplicate != index) {
            notify(L"That executable is already in your library.");
            return;
        }
    }
    if (const auto restore = draft_.find(L"game-edit/restore-on-exit"); restore != draft_.end())
        next.restoreGraphicsOnExit = restore->second == L"1";
    if (next.steam && next.restoreGraphicsOnExit && next.trackedExecutable.empty()) {
        notify(L"Choose the actual game executable to enable automatic restoration for Steam.");
        return;
    }
    next.graphics = gameGraphicsBase(game);
    const auto* gpu = device();
    std::map<std::wstring, std::wstring> values;
    for (const auto& [path, text] : draft_) {
        if (path.starts_with(gameGraphicsPrefix)) values.emplace(path.substr(gameGraphicsPrefix.size()), text);
    }
    if (gpu && (!next.graphics || next.graphics->gpuModel == gpu->modelKey)) {
        const std::map<std::wstring, int> empty;
        const auto& base = next.graphics ? next.graphics->values : empty;
        for (const auto& field : snapshot_.fields) {
            if (field.group != Group::graphics || field.dependency.parent.empty() ||
                !gameGroupEdited(field.dependency.parent)) continue;
            const auto group = gameValueGroup(field, base);
            if (group == GameValueGroup::unchanged) continue;
            const auto value = gameGraphicsValue(field, base);
            const auto saved = base.find(field.key);
            if (value == (saved == base.end() ? L"" : std::to_wstring(saved->second))) values.erase(field.key);
            else values[field.key] = value;
            if (group == GameValueGroup::include && !base.contains(field.dependency.parent) &&
                !values.contains(field.dependency.parent)) {
                const auto parent = std::ranges::find(snapshot_.fields, field.dependency.parent, &Field::key);
                if (parent != snapshot_.fields.end() && canEditGameGraphics(*parent) && field.dependency.allows(parent->value))
                    values.emplace(parent->key, std::to_wstring(*parent->value));
            }
        }
    }
    for (const auto& [key, text] : values) {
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
    if (next.graphics && gameGroupEdited(L"chill")) {
        const auto& graphics = next.graphics->values;
        const auto chill = graphics.find(L"chill");
        const auto minimum = graphics.find(L"chill-min");
        const auto maximum = graphics.find(L"chill-max");
        if (chill != graphics.end() && chill->second == 1 && minimum != graphics.end() &&
            maximum != graphics.end() && minimum->second > maximum->second) {
            notify(L"The Chill minimum frame rate cannot exceed the maximum.");
            return;
        }
    }
    if (next.graphics && next.graphics->values.empty()) next.graphics.reset();
    std::swap(game, next);
    if (!writeLibrary(localFile(L"games.atdata"), games_)) {
        std::swap(game, next);
        notify(L"Could not save the game profile.");
        return;
    }
    selectedGame_ = GameId{game.target, game.steam};
    clearDraft();
    notify(L"Game profile saved.");
    sync(false);
}

void App::changeGameExecutable(const GameId& id) {
    const auto index = findGame(id);
    if (!index || busy_ || libraryUnreadable_) return;
    const auto& game = games_[*index];
    const auto file = fileDialog(false, L"Choose a game executable", L"*.exe", L"Windows application");
    if (!file) return;
    if (_wcsicmp(file->extension().c_str(), L".exe") != 0) { notify(L"Choose a Windows executable."); return; }
    if (game.usesLauncher()) {
        const auto next = !game.steam && sameTarget(file->wstring(), game.target) ? L"" : file->wstring();
        if (sameTarget(next, game.trackedExecutable)) draft_.erase(L"game-edit/tracked-executable");
        else draft_[L"game-edit/tracked-executable"] = next;
        notify(draft_.contains(L"game-edit/tracked-executable") ? L"Game process selected. Save to update the game profile." : L"Game process matches the saved profile.");
        sync(false);
        return;
    }
    if (const auto duplicate = findGame({file->wstring(), false}); duplicate && duplicate != index) {
        notify(L"That executable is already in your library.");
        return;
    }
    const auto staged = draft_.find(L"game-edit/executable");
    const auto& current = staged == draft_.end() ? game.target : staged->second;
    if (sameTarget(file->wstring(), current)) return;
    if (sameTarget(file->wstring(), game.target)) draft_.erase(L"game-edit/executable");
    else draft_[L"game-edit/executable"] = file->wstring();
    // A changed executable needs its own restore preference. Selecting the original path restores its saved preference.
    draft_.erase(L"game-edit/restore-on-exit");
    notify(draft_.contains(L"game-edit/executable") ? L"Executable selected. Save to update the game profile." : L"Executable matches the saved profile.");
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

void App::discoverGames(bool allStores) {
    if (libraryUnreadable_) { notify(L"The game library file could not be read. Its contents were preserved."); return; }
    if (searchingGames_) return;
    searchingGames_ = true;
    sync(false);
    worker_->run([allStores](Driver&) -> WorkerResult { return allStores ? scanInstalledGames() : scanSteam(); },
        [this, allStores](WorkerResult result) {
        auto found = std::get<GameScanResult>(std::move(result));
        auto updated = games_;
        const auto removed = std::erase_if(updated, [](const Game& row) {
            return row.steam && row.target == steamCommonRedistributables && !row.graphics &&
                row.note.empty() && row.arguments.empty() && !row.lastLaunch &&
                row.name == L"Steamworks Common Redistributables";
        });
        const auto selected = selectedGame_ ? std::ranges::find_if(updated, [&](const Game& row) {
            return row.steam == selectedGame_->steam && sameTarget(row.target, selectedGame_->target);
        }) : updated.end();
        const auto selectedIndex = static_cast<size_t>(selected - updated.begin());
        const bool hadSelected = selected != updated.end();
        const auto changes = mergeDiscoveredGames(updated, std::move(found.games));
        const bool edited = changes.added || changes.relocated || removed;
        const bool saved = !edited || writeLibrary(localFile(L"games.atdata"), updated);
        if (saved && edited) {
            if (hadSelected) selectedGame_->target = updated[selectedIndex].target;
            games_ = std::move(updated);
        }
        searchingGames_ = false;
        scanned_ = true;
        if (page_ == Page::gaming && tab_ == 0) {
            auto message = std::move(found.diagnostic);
            if (message.empty() || changes.added) {
                if (!message.empty()) message += L" ";
                message += std::to_wstring(changes.added) + (allStores ? L" new games found." : L" new Steam games found.");
            }
            if (changes.skippedAtCapacity) message += L" The library limit of 1,000 games was reached.";
            if (changes.relocated) message += L" Updated " + std::to_wstring(changes.relocated) + L" moved games.";
            if (saved && removed) message += L" Removed the Steamworks system entry.";
            notify(saved ? std::move(message) : L"Could not save library.");
            sync(false);
        } else if (saved && changes.relocated) sync(false);
    });
}

void App::addGame() {
    if (libraryUnreadable_) { notify(L"The game library file could not be read. Its contents were preserved."); return; }
    const auto file = fileDialog(false, L"Add a game executable", L"*.exe", L"Windows application");
    if (!file) return;
    if (_wcsicmp(file->extension().c_str(), L".exe") != 0) { notify(L"Choose a Windows executable."); return; }
    GameId id{file->wstring(), false};
    if (findGame(id)) { showGameProfile(id); notify(L"This game is already in your library."); return; }
    if (games_.size() >= 1000) { notify(L"The library limit of 1,000 games was reached."); return; }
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
    if (!index || busy_) return;
    if (!draft_.empty()) {
        notify(L"Save or discard the profile edits before launching.");
        return;
    }
    const auto game = games_[*index];
    const auto path = fs::path(game.target);
    std::error_code error;
    if (!game.usesLauncher() && !fs::is_regular_file(path, error)) {
        showGameProfile(id);
        notify(L"The executable is missing. Choose its new location in the profile.");
        return;
    }
    if (!game.graphics || game.graphics->values.empty()) {
        bool launched{};
        notify(requestGameLaunch(game, launched));
        sync(false);
        return;
    }

    if (!gameGraphicsRestore_.empty()) {
        notify(L"Restore previous graphics or keep the current settings before applying another game preset.");
        return;
    }
    const auto* gpu = device();
    if (!gpu || gpu->modelKey != game.graphics->gpuModel) {
        notify(L"Select the GPU model that this profile was saved for before launching.");
        return;
    }
    busy_ = true;
    const auto targetLabel = gpuLabel(*gpu);
    notify(L"Applying and verifying the preset on " + targetLabel + L"…");
    sync();
    updateTimer();
    auto applied = std::make_shared<std::vector<Edits>>();
    worker_->run([graphics = *game.graphics, gpu = gpu->key, display = snapshot_.display, applied](Driver& driver) -> WorkerResult {
        return applyGameGraphics(driver, graphics, gpu, display, *applied);
    }, [this, game, applied, targetLabel](WorkerResult result) {
        auto operation = std::get<Operation>(std::move(result));
        bool launched = false;
        if (operation.applied) {
            const bool trackExit = game.restoreGraphicsOnExit && !applied->empty();
            if (trackExit && game.usesLauncher()) {
                std::error_code error;
                const fs::path file(game.restoreExecutable());
                if (fs::is_regular_file(file, error)) {
                    auto executable = fs::canonical(file, error);
                    if (!error) {
                        FILETIME requested{};
                        GetSystemTimePreciseAsFileTime(&requested);
                        launcherGameTracking_ = LauncherGameTracking{std::move(executable), requested,
                            std::chrono::steady_clock::now() + std::chrono::minutes(2), std::nullopt};
                    }
                }
            }
            const auto outcome = requestGameLaunch(game, launched,
                trackExit && !game.usesLauncher() ? &trackedGameProcess_ : nullptr);
            operation.message = outcome + L" Preset verified on " + targetLabel + L". " + operation.message;
            if (!launched) stopTrackingGameProcess();
            else if (trackExit && ((!trackedGameProcess_ && !launcherGameTracking_) ||
                                   !SetTimer(hwnd_, gameExitTimer, 750, nullptr))) {
                stopTrackingGameProcess();
                operation.message += L" Game process unavailable. Use Restore Previous Graphics when finished.";
            }
            if (!launched && !applied->empty()) {
                notify(L"Game launch failed. Restoring previous graphics…");
                worker_->run([applied](Driver& driver) -> WorkerResult {
                    return restoreGameGraphics(driver, *applied);
                }, [this, applied](WorkerResult restored) {
                    auto recovery = std::get<Operation>(std::move(restored));
                    gameGraphicsRestore_ = std::move(*applied);
                    notify(L"Game launch failed. " + recovery.message);
                    accept(std::move(recovery.snapshot));
                });
                return;
            }
        } else {
            operation.message = L"Game not launched. " + operation.message;
            if (!applied->empty())
                operation.message += L" Use Restore Previous Graphics to retry restoring confirmed changes.";
        }
        gameGraphicsRestore_ = std::move(*applied);
        notify(std::move(operation.message));
        accept(std::move(operation.snapshot));
    });
}

App::GameGraphicsPlan App::planGameGraphics(const Snapshot& snapshot, const GameGraphicsProfile& graphics,
                                            const std::wstring& gpu) {
        GameGraphicsPlan result;
        result.edits.gpu = gpu;
        result.edits.display = snapshot.display;
        const auto device = std::ranges::find(snapshot.devices, gpu, &Device::key);
        if (snapshot.gpu != gpu || device == snapshot.devices.end() || device->modelKey != graphics.gpuModel) {
            result.error = L"The selected GPU is no longer available for this preset.";
            return result;
        }
        for (const auto& [key, value] : graphics.values) {
            const auto field = std::ranges::find(snapshot.fields, key, &Field::key);
            if (field != snapshot.fields.end() && (field->needsParent(value) || field->readAfterParentChange)) {
                const auto saved = graphics.values.find(field->dependency.parent);
                const auto parent = std::ranges::find(snapshot.fields, field->dependency.parent, &Field::key);
                auto parentValue = parent == snapshot.fields.end() ? std::nullopt : parent->value;
                if (saved != graphics.values.end()) parentValue = saved->second;
                if (parentValue && !field->dependency.allows(parentValue)) {
                    if (saved != graphics.values.end()) { result.inactive = true; continue; }
                    if (field->needsParent(value)) {
                        result.error = L"Include the required setting for " + field->name + L" in the preset or enable it in Global Graphics.";
                        return result;
                    }
                }
                if (field->dependency.allows(parentValue) && field->readAfterParentChange && !field->readOnly && !field->systemWide &&
                    field->group == Group::graphics && field->accepts(value)) {
                    result.requiredParents.insert(field->dependency.parent);
                    continue;
                }
                if (!parentValue) {
                    result.error = L"The setting required by " + field->name + L" could not be read.";
                    return result;
                }
            }
            if (field == snapshot.fields.end() || !canEditGameGraphics(*field) || !field->accepts(value)) {
                const auto& label = field == snapshot.fields.end() ? key : field->name;
                result.error = label + L" is unavailable or out of range. Edit the saved game profile.";
                return result;
            }
            result.edits.fields.push_back({key, *field->value, value});
        }
        return result;
}

Operation App::applyGameGraphics(Driver& driver, const GameGraphicsProfile& graphics,
                                 const std::wstring& gpu, const std::wstring& display,
                                 std::vector<Edits>& applied) {
    const auto applyPhase = [&](const Edits& edits) {
        auto result = driver.apply(edits);
        if (result.snapshot.gpu != gpu) {
            if (result.applied) {
                result.applied = false;
                result.message = L"The selected GPU was lost before the preset could be verified.";
            }
            return result;
        }
        if (result.applied) {
            auto changes = edits;
            std::erase_if(changes.fields, [](const Change& change) { return change.expected == change.value; });
            if (!changes.fields.empty()) applied.push_back(std::move(changes));
        } else if (!result.residualGraphics.empty()) {
            auto changes = edits;
            changes.fields = verifiedGraphicsResidual(result.snapshot, gpu, result.residualGraphics);
            if (!changes.fields.empty()) applied.push_back(std::move(changes));
        }
        return result;
    };
    const auto applyPlan = [&](Snapshot current, const GameGraphicsPlan& ready) -> Operation {
        if (!ready.error.empty()) return {std::move(current), ready.error};
        if (!ready.requiredParents.empty())
            return {std::move(current), L"Some saved graphics settings are still unreadable after enabling their required settings."};
        if (std::ranges::none_of(ready.edits.fields, [](const Change& change) { return change.expected != change.value; }))
            return {std::move(current), ready.inactive ? L"Inactive preset values were skipped." : L"No graphics changes needed.", true};
        auto result = applyPhase(ready.edits);
        if (result.applied && ready.inactive) result.message += L" Inactive preset values were skipped.";
        return result;
    };

    auto current = driver.refresh(gpu, display);
    const auto initial = planGameGraphics(current, graphics, gpu);
    if (!initial.error.empty() || initial.requiredParents.empty()) return applyPlan(std::move(current), initial);
    auto parents = initial.edits;
    const bool enablingChill = initial.requiredParents.contains(L"chill");
    const bool enablingBoost = initial.requiredParents.contains(L"boost");
    std::erase_if(parents.fields, [&](const Change& change) {
        const bool clearsConflict = change.value == 0 &&
            ((enablingChill && (change.key == L"anti-lag" || change.key == L"boost")) ||
             (enablingBoost && change.key == L"chill"));
        return change.value == change.expected ||
            (!initial.requiredParents.contains(change.key) && !clearsConflict);
    });
    for (const auto& key : initial.requiredParents)
        if (std::ranges::find(parents.fields, key, &Change::key) == parents.fields.end())
            return {std::move(current), L"Some saved graphics settings require a driver setting that could not be applied."};
    auto prepared = applyPhase(parents);
    if (!prepared.applied) return prepared;

    const auto remaining = planGameGraphics(prepared.snapshot, graphics, gpu);
    auto result = applyPlan(std::move(prepared.snapshot), remaining);
    if (result.applied) return result;

    auto restored = restoreGameGraphics(driver, applied);
    const bool verified = restored.applied && std::ranges::all_of(current.fields, [&](const Field& original) {
        if (original.group != Group::graphics || !original.value) return true;
        const auto field = std::ranges::find(restored.snapshot.fields, original.key, &Field::key);
        return field != restored.snapshot.fields.end() && field->value == original.value;
    });
    result.snapshot = std::move(restored.snapshot);
    result.message += verified ? L" Previous readable graphics settings verified." :
        L" Some previous graphics settings could not be verified after restoring the required settings.";
    return result;
}

Operation App::restoreGameGraphics(Driver& driver, std::vector<Edits>& applied) {
    auto current = driver.refresh(applied.back().gpu, applied.back().display);
    const auto& gpu = applied.back().gpu;
    if (current.gpu != gpu) return {std::move(current), L"The previous GPU is unavailable. No settings were restored."};

    // Verify the final state of the complete operation before any rollback writes.
    std::map<std::wstring, int> expected;
    for (const auto& phase : applied)
        for (const auto& change : phase.fields) expected[change.key] = change.value;
    for (const auto& [key, value] : expected) {
        const auto field = std::ranges::find(current.fields, key, &Field::key);
        if (field == current.fields.end() || field->value != value)
            return {std::move(current), L"Graphics state changed externally. The previous settings were not restored."};
    }
    while (!applied.empty()) {
        auto undo = applied.back();
        for (auto& change : undo.fields) std::swap(change.expected, change.value);
        const auto removeRestored = [&](std::span<const Change> restored) {
            std::erase_if(applied.back().fields, [&](const Change& change) {
                return std::ranges::any_of(restored, [&](const Change& value) {
                    return value.key == change.key && value.expected == change.value && value.value == change.expected;
                });
            });
        };
        const auto incomplete = [&](Operation result) {
            removeRestored(verifiedGraphicsResidual(result.snapshot, gpu, result.residualGraphics));
            if (applied.back().fields.empty()) applied.pop_back();
            result.message = L"Graphics restoration incomplete. " + result.message;
            return result;
        };
        auto dependents = undo;
        std::erase_if(dependents.fields, [&](const Change& change) {
            const auto field = std::ranges::find(current.fields, change.key, &Field::key);
            if (field == current.fields.end() || field->dependency.parent.empty()) return true;
            const auto parent = std::ranges::find(undo.fields, field->dependency.parent, &Change::key);
            return parent == undo.fields.end() || !field->dependency.allows(parent->expected) ||
                field->dependency.allows(parent->value);
        });
        if (!dependents.fields.empty()) {
            // Verify restored options while their parent is still active and the values are readable.
            auto result = driver.apply(dependents);
            if (!result.applied) return incomplete(std::move(result));
            const auto restored = [&](const Change& change) {
                return std::ranges::find(dependents.fields, change.key, &Change::key) != dependents.fields.end();
            };
            std::erase_if(applied.back().fields, restored);
            std::erase_if(undo.fields, restored);
        }
        auto result = driver.apply(undo);
        if (!result.applied) return incomplete(std::move(result));
        current = std::move(result.snapshot);
        applied.pop_back();
    }
    return {std::move(current), L"Previous graphics settings restored and verified.", true};
}

void App::restorePreviousGameGraphics(bool automatic) {
    if (busy_ || gameGraphicsRestore_.empty() || !draft_.empty() ||
        (automatic && (choosing_ || !IsWindowEnabled(hwnd_)))) return;
    if (!automatic && snapshot_.gpu != gameGraphicsRestore_.back().gpu) {
        notify(L"Select the GPU used by the game preset before restoring.");
        return;
    }
    stopTrackingGameProcess();
    auto applied = std::make_shared<std::vector<Edits>>(gameGraphicsRestore_);
    work([applied, gpu = snapshot_.gpu, display = snapshot_.display](Driver& driver) -> WorkerResult {
        auto result = restoreGameGraphics(driver, *applied);
        if (result.snapshot.gpu != gpu || result.snapshot.display != display)
            result.snapshot = driver.refresh(gpu, display);
        return result;
    },
         [this, applied](const Operation&) { gameGraphicsRestore_ = std::move(*applied); });
}

void App::stopTrackingGameProcess() {
    if (hwnd_) KillTimer(hwnd_, gameExitTimer);
    if (trackedGameProcess_) CloseHandle(trackedGameProcess_);
    trackedGameProcess_ = nullptr;
    launcherGameTracking_.reset();
}

void App::checkGameProcess() {
    using namespace std::chrono_literals;
    if (gameGraphicsRestore_.empty()) { stopTrackingGameProcess(); return; }
    const auto now = std::chrono::steady_clock::now();
    const auto fail = [this](const wchar_t* message) {
        stopTrackingGameProcess();
        notify(message);
        sync(false);
    };
    if (trackedGameProcess_) {
        const auto state = WaitForSingleObject(trackedGameProcess_, 0);
        if (state == WAIT_TIMEOUT) return;
        if (state != WAIT_OBJECT_0) {
            fail(L"Could not verify the game process exited. Use Restore Previous Graphics from Gaming.");
            return;
        }
        if (launcherGameTracking_) {
            CloseHandle(trackedGameProcess_);
            trackedGameProcess_ = nullptr;
            launcherGameTracking_->exited = now;
        }
    }
    if (launcherGameTracking_) {
        auto& tracker = *launcherGameTracking_;
        const auto found = findLaunchedGameProcess(tracker.executable, tracker.requested);
        if (found && *found) {
            const bool firstMatch = !tracker.exited;
            trackedGameProcess_ = *found;
            tracker.exited.reset();
            if (firstMatch) {
                notify(L"Game process detected. Graphics will be restored at exit.");
                sync(false);
            }
            return;
        }
        if (!tracker.exited) {
            if (now >= tracker.deadline)
                fail(L"The configured executable was not detected. Use Restore Previous Graphics from Gaming.");
            return;
        }
        // Give a launcher a short window to replace the process with a new instance of the same executable.
        if (now - *tracker.exited < 2s) return;
        if (!found) {
            if (now - *tracker.exited >= 5s)
                fail(L"Could not confirm all game processes exited. Use Restore Previous Graphics from Gaming.");
            return;
        }
    } else if (!trackedGameProcess_) {
        stopTrackingGameProcess();
        return;
    }
    if (!busy_ && draft_.empty()) restorePreviousGameGraphics(true);
}

std::wstring App::requestGameLaunch(const Game& game, bool& launched, HANDLE* process) {
    if (game.usesLauncher()) {
        auto target = L"steam://rungameid/" + game.target;
        if (!game.steam) {
            if (!validEpicId(game.storeId)) return L"The Epic launch identifier is invalid.";
            target = L"com.epicgames.launcher://apps/";
            for (const auto c : game.storeId) {
                if (c == L':') target += L"%3A";
                else target += c;
            }
            target += L"?action=launch&silent=true";
        }
#ifdef REDOVERDRIVE_TEST_GAME_PROTOCOLS
        if (!launchTestGameProtocol(target)) return L"The test launcher could not start.";
#else
        SHELLEXECUTEINFOW request{sizeof(request)};
        request.fMask = SEE_MASK_FLAG_NO_UI;
        request.hwnd = hwnd_;
        request.lpVerb = L"open";
        request.lpFile = target.c_str();
        request.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&request)) return L"Windows could not open " + std::wstring(game.sourceName()) + L".";
#endif
    } else {
        const auto folder = fs::path(game.target).parent_path();
        auto command = L"\"" + game.target + L"\"";
        if (!game.arguments.empty()) command += L" " + game.arguments;
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(game.target.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                            nullptr, folder.c_str(), &startup, &child))
            return L"Could not launch the game (Windows error " + std::to_wstring(GetLastError()) + L").";
        CloseHandle(child.hThread);
        if (process) *process = child.hProcess;
        else CloseHandle(child.hProcess);
    }
    launched = true;
    if (const auto index = findGame({game.target, game.steam}))
        games_[*index].lastLaunch = static_cast<std::int64_t>(std::time(nullptr));
    const bool saved = writeLibrary(localFile(L"games.atdata"), games_);
    const std::wstring outcome = game.usesLauncher() ? std::wstring(game.sourceName()) + L" launch requested." : L"Game started.";
    return saved ? outcome : outcome + L" Could not save launch history.";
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
    clearDraft();
    selectedGame_.reset();
    navigate(Page::gaming);
    notify(L"Game removed from the library.");
    sync(false);
}

void App::updateGameGraphicsActions() {
    for (const auto* key : {L"restore-game-graphics", L"keep-game-graphics"})
        if (const auto action = controls_.find(key); action != controls_.end())
            EnableWindow(action->second.hwnd, !busy_ && draft_.empty());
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
    const int headerY = y;
    if (c) {
        c->panel(margin, y, w, 69);
        c->text(game.name, margin + 18, y + 8, w - 252, 34, Face::section);
        c->text(game.steam ? L"Steam app " + game.target : path, margin + 18, y + 42, w - 36, 20, Face::secondary, colors->muted,
                game.steam ? DT_LEFT : DT_PATH_ELLIPSIS);
    }
    button(L"game-play", L"Launch", margin + w - 104, y + 13, 86, 32,
        [this, id] { launchGame(id); }, Style::accent, !busy_, Glyph::play);
    y += 81;

    const auto graphics = gameGraphicsBase(game);
    const auto* gpu = device();
    const bool matching = gpu && !gpu->modelKey.empty() && (!graphics || graphics->gpuModel == gpu->modelKey);
    const bool canCapture = gpu && !gpu->modelKey.empty() && std::ranges::any_of(snapshot_.fields, canEditGameGraphics);
    constexpr int actionHeight = 33;
    constexpr int regularActionTop = 113;
    const bool shortViewport = y + regularActionTop + actionHeight > viewportHeight_;
    const int actionsY = y + (shortViewport ? 64 : regularActionTop);
    const int descriptionY = y + (shortViewport ? 104 : 58);
    if (c) {
        c->panel(margin, y, w, 160);
        c->text(L"Graphics preset", margin + 18, y + 7, w - 36, 29, Face::section);
        c->text(matching ? L"Launch target: " + gpuLabel(*gpu) : graphics ?
                L"Preset for " + (graphics->gpuName.empty() ? graphics->gpuModel : graphics->gpuName) :
                L"Select a compatible GPU for Launch",
                margin + 18, y + 36, w - 36, 21, Face::label, colors->muted);
        const auto description = matching ?
            L"The preset applies to this GPU before launch. The game and Windows determine which GPU renders it." :
            graphics ? L"Select this profile's GPU model to edit the preset or launch the game." :
                L"Select a supported GPU to create a preset.";
        c->paragraph(description, margin + 18, descriptionY, w - 36, 32, Face::body, colors->muted);
        if (matching && canCapture && !graphics)
            c->text(L"Edit a setting or select + to include its current GPU value.", margin + 18, descriptionY + 32,
                w - 36, 18, Face::secondary, colors->muted);
    }
    button(L"game-stage-graphics", L"Review Preset", margin + 18, actionsY, 128, actionHeight,
        [this, id] { stageGameGraphics(id); }, Style::accent, !busy_ && draft_.empty() && matching && game.graphics.has_value());
    button(L"game-capture-graphics", L"Copy Current Settings", margin + 154, actionsY, 190, actionHeight,
        [this, id] { captureGameGraphics(id); }, Style::normal, !busy_ && canCapture, Glyph::copy);
    button(L"game-clear-graphics", L"Clear Preset", margin + 352, actionsY, 114, actionHeight, [this, hadPreset = game.graphics.has_value()] {
        clearGameGraphicsDraft();
        if (hadPreset) draft_[graphicsDraftMode] = L"clear";
        else draft_.erase(graphicsDraftMode);
        notify(hadPreset ? L"Preset cleared in the editor. Select Save Profile to keep this change." : L"Unsaved graphics preset cleared.");
        sync(false);
    }, Style::normal, !busy_ && (graphics.has_value() ||
        std::ranges::any_of(draft_, [](const auto& entry) { return entry.first.starts_with(gameGraphicsPrefix); })));
    y += 174;
    if (matching && canCapture) {
        const std::map<std::wstring, int> empty;
        y = graphicsRows(c, y, w, graphics ? &graphics->values : &empty);
    }
    const auto unavailableRow = [&](const std::wstring& label, const std::wstring& detail, const std::wstring& owner) {
        if (c) {
            c->panel(margin, y, w, 55);
            c->text(label, margin + 17, y + 4, w - 82, 21, Face::label);
            c->text(detail, margin + 17, y + 25, w - 82, 24, Face::secondary, colors->subtle);
        }
        if (!owner.empty()) {
            button(L"game-gfx-remove/" + owner, gameValueActionLabel(label, true),
                   margin + w - presetActionInset - presetActionSize, y + 11, presetActionSize, presetActionSize, [this, owner] {
                draft_[std::wstring(gameGraphicsPrefix) + owner] = L"";
                for (const auto& option : snapshot_.fields)
                    if (option.dependency.parent == owner) draft_[std::wstring(gameGraphicsPrefix) + option.key] = L"";
                sync(false);
            }, Style::clearValue, !busy_);
        }
        y += 61;
    };
    std::set<std::wstring> unavailableGroups;
    if (graphics) for (const auto& [field, value] : graphics->values) {
        const auto supported = std::ranges::find(snapshot_.fields, field, &Field::key);
        if (matching && supported != snapshot_.fields.end() && canEditGameGraphics(*supported)) continue;
        if (matching && supported != snapshot_.fields.end() &&
            gameValueGroup(*supported, graphics->values) == GameValueGroup::exclude) continue;
        const auto staged = draft_.find(std::wstring(gameGraphicsPrefix) + field);
        if (staged != draft_.end() && staged->second.empty()) continue;
        const auto& label = supported == snapshot_.fields.end() ? field : supported->name;
        const auto detail = L"Saved " + std::to_wstring(value) + L"   ·   editing unavailable";
        if (supported == snapshot_.fields.end() || supported->dependency.parent.empty()) {
            unavailableRow(label, detail, field);
            continue;
        }
        const auto& parentKey = supported->dependency.parent;
        const auto parent = std::ranges::find(snapshot_.fields, parentKey, &Field::key);
        const bool ownerVisible = graphics->values.contains(parentKey) ||
            (matching && parent != snapshot_.fields.end() && canEditGameGraphics(*parent));
        if (!ownerVisible && unavailableGroups.insert(parentKey).second) {
            unavailableRow(parent == snapshot_.fields.end() ? parentKey : parent->name, L"Preset editing unavailable", parentKey);
        }
        unavailableRow(label, detail, L"");
    }
    button(L"game-details-link", L"Game Details", margin + w - 224, headerY + 13, 112, 32,
        [this, target = y] { jumpToSection(target); }, Style::normal);
    const int metadataHeight = game.steam ? 275 : 318;
    const int columnWidth = (w - 50) / 2;
    if (c) {
        c->panel(margin, y, w, metadataHeight);
        c->text(L"Game details", margin + 18, y + 8, w - 36, 32, Face::section);
        c->text(L"Display name", margin + 18, y + 42, columnWidth, 22, Face::label);
        c->text(L"Profile note", margin + 32 + columnWidth, y + 42, columnWidth, 22, Face::label);
        if (!game.usesLauncher())
            c->text(L"Launch arguments", margin + 18, y + 96, w - 36, 22, Face::label);
    }
    auto gameEdit = [&](const wchar_t* key, const wchar_t* label, const std::wstring& value, int x, int row, int width) {
        const auto staged = draft_.find(key);
        edit(key, label, staged == draft_.end() ? value : staged->second, x, y + row, width, value);
    };
    gameEdit(L"game-edit/name", L"Display name", game.name, margin + 18, 63, columnWidth);
    gameEdit(L"game-edit/note", L"Profile note", game.note, margin + 32 + columnWidth, 63, columnWidth);
    if (!game.usesLauncher()) {
        gameEdit(L"game-edit/arguments", L"Launch arguments", game.arguments, margin + 18, 119, w - 36);
        button(L"game-exe", L"Change Executable", margin + 18, y + 157, 162, 34,
            [this, id] { changeGameExecutable(id); }, Style::normal, !busy_, Glyph::folder);
    }
    const auto stagedTracking = draft_.find(L"game-edit/tracked-executable");
    const auto& trackingOverride = stagedTracking == draft_.end() ? game.trackedExecutable : stagedTracking->second;
    const auto trackingPath = trackingOverride.empty() ? (game.steam ? std::wstring{} : path) : trackingOverride;
    if (game.usesLauncher()) {
        const int executableY = game.steam ? 105 : 148;
        button(L"game-track-exe", L"Choose Game Executable", margin + 18, y + executableY, 193, 34,
            [this, id] { changeGameExecutable(id); }, Style::normal, !busy_ && !libraryUnreadable_, Glyph::folder);
        if (!game.steam && !trackingOverride.empty()) {
            button(L"game-default-track-exe", L"Use Launcher Default", margin + 218, y + 148, 172, 34,
                [this, original = game.trackedExecutable] {
                    if (original.empty()) draft_.erase(L"game-edit/tracked-executable");
                    else draft_[L"game-edit/tracked-executable"] = L"";
                    sync(false);
                }, Style::normal, !busy_ && !libraryUnreadable_);
        }
        if (c) c->text(trackingPath.empty() ? L"Choose the executable that keeps running while you play." : trackingPath,
            margin + 18, y + executableY + 36, w - 36, 24, Face::secondary, colors->muted, DT_PATH_ELLIPSIS);
    }
    const auto stagedRestore = draft_.find(L"game-edit/restore-on-exit");
    const bool restoreBaseline = !draft_.contains(L"game-edit/executable") && game.restoreGraphicsOnExit;
    const bool restoreOnExit = stagedRestore == draft_.end() ? restoreBaseline : stagedRestore->second == L"1";
    const int restoreY = game.steam ? 168 : game.usesLauncher() ? 211 : 199;
    if (c) {
        c->text(game.usesLauncher() ? L"Restore graphics when the game exits" : L"Restore graphics when this executable exits",
                margin + 18, y + restoreY + 3, w - 94, 24, Face::label);
        c->text(trackingPath.empty() ? L"Choose the game executable to enable this option." :
            L"Keep RedOverDrive open until the game exits.", margin + 18, y + restoreY + 28, w - 36,
                24, Face::secondary, colors->muted);
    }
    button(L"game-restore-on-exit", restoreOnExit ? L"Restore graphics on exit enabled" : L"Restore graphics on exit disabled",
        margin + w - 64, y + restoreY, 46, 34, [this, restoreOnExit, restoreBaseline] {
            const bool next = !restoreOnExit;
            if (next == restoreBaseline) draft_.erase(L"game-edit/restore-on-exit");
            else draft_[L"game-edit/restore-on-exit"] = next ? L"1" : L"0";
            sync(false);
        }, restoreOnExit ? Style::toggleOn : Style::toggle, !busy_ && !libraryUnreadable_ && !trackingPath.empty());
    if (!game.usesLauncher() || game.source == GameSource::epic) {
        const bool local = !game.usesLauncher();
        const int toolsY = y + (local ? 157 : 105);
        const int copyX = margin + (local ? 188 : 18), graphicsX = copyX + 152;
        button(L"game-copy-path", L"Copy EXE Path", copyX, toolsY, 144, 34,
            [this, path] { copyGamePath(path); }, Style::normal, true, Glyph::copy);
        button(L"windows-graphics", L"Windows Graphics Settings", graphicsX, toolsY, std::min(224, margin + w - 18 - graphicsX), 34,
            [this] { openPath(L"ms-settings:display-advancedgraphics"); }, Style::normal, true, Glyph::monitor);
    }
    button(L"game-remove", L"Remove Game", margin + 18, y + metadataHeight - 44, 136, 32,
        [this, id] { removeGame(id); }, Style::normal, !busy_, Glyph::trash);
    return y + metadataHeight + 18;
}

void App::resetShaderCache() {
    const auto* gpu = device();
    if (busy_ || !gpu || snapshot_.shaderCache.supported != true) return;
    if (!draft_.empty()) {
        notify(L"Apply or discard your pending graphics edits before resetting the shader cache.");
        return;
    }
    const auto key = gpu->key;
    const auto displayKey = snapshot_.display;
    const auto question = L"Clear the AMD shader cache for " + gpuLabel(*gpu, true) + L"?\n\n"
        L"Games may take longer to load or stutter while rebuilding shaders. The cache contents cannot be restored.";
    if (MessageBoxW(hwnd_, question.c_str(), L"Reset Shader Cache", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    if (busy_ || snapshot_.gpu != key || !draft_.empty()) return;
    work([key, displayKey](Driver& driver) -> WorkerResult { return driver.resetShaderCache(key, displayKey); });
}

int App::gaming(const Canvas* c, int width) {
    const int w = width - margin * 2;
    int y = title(c, L"Gaming", width);
    y = tabs(c, gameProfilePage() ? std::vector<std::wstring>{L"Game Library", L"Global Graphics", L"Game Profile"} :
        std::vector<std::wstring>{L"Game Library", L"Global Graphics"}, y, width);
    if (!gameGraphicsRestore_.empty()) {
        const auto available = !busy_ && draft_.empty();
        const auto restoreStatus = trackedGameProcess_ || (launcherGameTracking_ && launcherGameTracking_->exited)
            ? L"Automatic graphics restoration is active."
            : launcherGameTracking_ ? L"Waiting for the configured game executable…"
                                    : L"Previous graphics settings are available for this session.";
        if (c) c->text(restoreStatus, margin, y, w, 23,
                       Face::body, colors->muted);
        button(L"restore-game-graphics", L"Restore Previous Graphics", margin, y + 26, 192, 34,
            [this] { restorePreviousGameGraphics(); }, Style::normal, available);
        button(L"keep-game-graphics", L"Keep Current Graphics", margin + 200, y + 26, 165, 34, [this] {
            if (busy_ || !draft_.empty()) return;
            stopTrackingGameProcess();
            gameGraphicsRestore_.clear();
            notify(L"Current graphics settings kept.");
            sync(false);
        }, Style::normal, available);
        y += 72;
    }
    if (tab_ == 1) {
        quickProfilesButton(margin, y, 137, false);
        button(L"graphics-backup", L"Export Settings", margin + w - 270, y, 128, 33,
            [this] { exportSettings(Group::graphics); }, Style::normal, !busy_ && device(), Glyph::exportFile);
        button(L"graphics-restore", L"Review Backup", margin + w - 134, y, 134, 33,
            [this] { importSettings(Group::graphics); }, Style::normal, !busy_ && device(), Glyph::importFile);
        y = graphicsRows(c, y + 48, w);
        const auto cacheAvailable = snapshot_.shaderCache.supported == true;
        if (c) {
            c->panel(margin, y, w, 62);
            c->text(L"Shader cache", margin + 18, y + 7, w - 215, 23, Face::label);
            c->text(cacheAvailable ? L"Clear stored shaders if games have rendering issues." :
                L"Reset unavailable on the selected GPU.", margin + 18, y + 29, w - 215, 24, Face::secondary, colors->muted);
        }
        button(L"shader-cache-reset", L"Reset Shader Cache", margin + w - 184, y + 14, 166, 34,
            [this] { resetShaderCache(); }, Style::normal, !busy_ && device() && cacheAvailable, Glyph::trash);
        return y + 78;
    }
    if (gameProfilePage())
        if (const auto index = findGame(*selectedGame_)) return gameProfile(c, games_[*index], y, w);
    const auto contains = [&](const std::wstring& value) {
        return !value.empty() && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
            value.c_str(), static_cast<int>(value.size()), gameSearch_.c_str(), static_cast<int>(gameSearch_.size()),
            nullptr, nullptr, nullptr, 0) >= 0;
    };
    const auto matches = [&](const Game& game) {
        return gameSearch_.empty() || contains(game.name) || contains(game.target) || contains(game.trackedExecutable);
    };
    const auto count = std::to_wstring(games_.size()) + (games_.size() == 1 ? L" game" : L" games");
    const auto gameCount = gameSearch_.empty() ? count : std::to_wstring(std::ranges::count_if(games_, matches)) + L" of " + count;
    if (c) c->text(searchingGames_ ? L"Scanning games…" : gameCount, margin, y, w - 265, 36, Face::label, colors->muted);
    button(L"scan-games", L"Scan Games", margin + w - 250, y, 122, 36, [this] { discoverGames(true); },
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
                L"Scan Steam, Epic Games and GOG, or add an executable.", margin + 18, y + 55, w - 36, 28, Face::body, colors->muted);
        }
        return y + 143;
    }
    if (c) c->text(L"Search games", margin, y, 96, 30, Face::label, colors->muted);
    edit(L"game-search", L"Search by title or executable", gameSearch_, margin + 104, y, w - 142);
    button(L"clear-game-search", L"Clear search", margin + w - 30, y, 30, 30, [this] {
        gameSearch_.clear();
        sync(false);
        if (const auto search = controls_.find(L"game-search"); search != controls_.end()) SetFocus(search->second.hwnd);
    }, Style::iconButton, !gameSearch_.empty(), Glyph::close);
    y += 46;
    bool any = false;
    for (size_t i = 0; i < games_.size(); ++i) {
        const auto& game = games_[i];
        if (!matches(game)) continue;
        any = true;
        if (c && y + 72 >= scroll_ && y <= scroll_ + viewportHeight_) {
            c->panel(margin, y, w, 65);
            c->icon(Glyph::gamepad, margin + 18, y + 22, 21, colors->accent);
            c->text(game.name, margin + 52, y + 9, w - 274, 24, Face::label);
            const std::wstring detail(game.sourceName());
            c->text(game.graphics ? detail + L"   ·   Graphics preset saved" : detail, margin + 52,
                y + 33, w - 274, 20, Face::secondary, colors->muted);
        }
        if (y + 190 >= listScrollStart() && y <= listScrollStart() + viewportHeight_ + 120) {
            const GameId id{game.target, game.steam};
            button(L"game-profile/" + std::to_wstring(i), L"Profile", margin + w - 200, y + 16, 86, 33,
                [this, id] { showGameProfile(id); }, Style::normal, true, Glyph::sliders);
            button(L"game-launch/" + std::to_wstring(i), L"Launch", margin + w - 105, y + 16, 86, 33,
                [this, id] { launchGame(id); }, Style::normal, !busy_, Glyph::play);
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
