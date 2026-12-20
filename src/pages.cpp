#include "ui.h"
#include "auto_tuning.h"
#include "app_identity.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <numeric>
#include <tuple>

namespace at {
namespace {

constexpr int margin = 26, gap = 14;
constexpr int settingCardGap = 11, settingCardPadding = 3;
constexpr int optionTrim = 6;
constexpr std::array<const wchar_t*, metricCount> metricNames{L"GPU utilization", L"GPU temperature", L"Hotspot",
    L"GPU clock", L"VRAM clock", L"Board power", L"GPU chip power", L"Fan speed", L"VRAM used", L"GPU voltage",
    L"CPU utilization", L"System RAM used", L"Fullscreen FPS"};
constexpr std::array<const wchar_t*, metricCount> metricUnits{L"%", L"°C", L"°C", L"MHz", L"MHz", L"W", L"W", L"RPM",
    L"MB", L"mV", L"%", L"MB", L"FPS"};

std::wstring number(double value, int precision = 0) {
    std::wostringstream out;
    out << std::fixed << std::setprecision(precision) << value;
    return out.str();
}

std::wstring valueText(const std::optional<double>& value, Metric id) {
    if (!value) return L"—";
    return number(*value) + L" " + metricUnits[id];
}

bool hasSlider(const Field& field) {
    return field.value && !field.readOnly && !field.toggle && field.options.empty() &&
        static_cast<std::int64_t>(field.range.maximum) - field.range.minimum >= field.range.step && field.range.step > 0;
}

constexpr std::wstring_view graphicsOrder[]{
    L"rsr", L"afmf", L"afmf-algorithm", L"afmf-search", L"afmf-performance", L"afmf-fast-motion",
    L"anti-lag", L"boost", L"boost-resolution", L"chill", L"chill-min", L"chill-max",
    L"sharpening", L"sharpness", L"sharpen-desktop", L"vsync", L"enhanced-sync",
    L"fsr-upgrade", L"fsr-frame-gen", L"fsr-frame-gen-ratio",
    L"frame-limit", L"frame-limit-fps", L"aa-mode", L"aa-level", L"aa-method", L"morphological-aa",
    L"anisotropic-filter", L"anisotropic-level", L"tessellation-mode", L"tessellation-level"
};
constexpr std::wstring_view advancedGraphicsStart = L"frame-limit";
constexpr std::wstring_view displayOrder[]{
    L"freesync", L"vsr", L"gpu-scaling", L"scaling-mode", L"integer-scaling", L"dynamic-refresh",
    L"color-depth", L"freesync-color", L"display-brightness", L"display-contrast",
    L"display-hue", L"display-saturation", L"display-temperature"
};
constexpr std::wstring_view customColorStart = L"color-depth";

auto fieldOrder(std::span<const std::wstring_view> order, std::wstring_view key) {
    return std::ranges::find(order, key) - order.begin();
}

void orderSettings(std::vector<const Field*>& fields, std::span<const std::wstring_view> order) {
    std::ranges::stable_sort(fields, {}, [&](const Field* field) { return fieldOrder(order, field->key); });
}

std::wstring_view settingFamily(const Field& field) {
    switch (field.group) {
    case Group::graphics:
        // The method is part of the anti-aliasing family but has an independent driver value.
        if (field.key == L"aa-method") return L"aa-mode";
        break;
    case Group::display:
        if (field.key == L"display-brightness" || field.key == L"display-contrast" ||
            field.key == L"display-hue" || field.key == L"display-saturation" ||
            field.key == L"display-temperature") return L"display-color";
        break;
    case Group::core: return L"core";
    case Group::memory: return L"memory";
    case Group::fan: return L"fan";
    case Group::power: return L"power";
    default: break;
    }
    return field.dependency.parent.empty() ? std::wstring_view(field.key) : std::wstring_view(field.dependency.parent);
}

std::wstring resolutionText(const CustomResolution& mode) {
    return std::to_wstring(mode.width) + L" × " + std::to_wstring(mode.height) + L"  ·  " +
           std::to_wstring(mode.refresh) + L" Hz";
}

} // namespace

int App::title(const Canvas* c, std::wstring_view name, int width) {
    if (c) c->text(name, margin, 17, width - margin * 2, 48, Face::title);
    return 76;
}

int App::tabs(const Canvas* c, const std::vector<std::wstring>& labels, int y, int width) {
    if (c) c->line(margin, y + 45, width - margin, y + 45, colors->line);
    int x = margin;
    for (size_t i = 0; i < labels.size(); ++i) {
        const int size = 38 + static_cast<int>(labels[i].size()) * 7;
        button(L"tab" + std::to_wstring(i), labels[i], x, y, size, 36, [this, index = static_cast<int>(i)] { navigate(page_, index); },
               tab_ == static_cast<int>(i) ? Style::activeTab : Style::tab);
        x += size + 8;
    }
    return y + 64;
}

int App::metricCards(const Canvas* c, const std::vector<Metric>& keys, int x, int y, int w) {
    if (keys.empty()) return 0;
    const int count = static_cast<int>(keys.size());
    const int columns = std::min(count, w >= 760 ? 4 : 2);
    const int available = w - gap * (columns - 1);
    if (c) for (int i = 0; i < count; ++i) {
        const auto id = keys[static_cast<size_t>(i)];
        const int column = i % columns;
        const int start = available * column / columns;
        const int chunk = available * (column + 1) / columns - start;
        const int left = x + start + gap * column, top = y + 120 * (i / columns);
        c->panel(left, top, chunk, 106);
        c->text(metricNames[id], left + 17, top + 14, chunk - 34, 20, Face::label, colors->muted);
        c->text(valueText(metrics_.values[id], id), left + 17, top + 36, chunk - 34, 42, Face::metric);
        if (id == usage && metrics_.values[id]) {
            c->box(left + 18, top + 87, chunk - 36, 3, colors->line);
            c->box(left + 18, top + 87, static_cast<int>((chunk - 36) * std::clamp(*metrics_.values[id], 0.0, 100.0) / 100), 3, colors->accent);
        } else if (!metrics_.values[id]) c->text(L"No reading", left + 17, top + 78, chunk - 34, 20, Face::secondary, colors->subtle);
    }
    return 120 * ((count + columns - 1) / columns);
}

int App::home(const Canvas* c, int width) {
    const int w = width - margin * 2;
    int y = title(c, L"Home", width);
    const auto* gpu = device();
    if (c) {
        c->panel(margin, y, w, 92, colors->heroFill, colors->heroBorder, 14);
        c->box(margin + 1, y + 15, 3, 62, colors->accent);
        c->text(gpu ? gpu->name : (busy_ ? L"Detecting GPU…" : L"No AMD GPU detected"),
                margin + 20, y + 10, w - 40, 42, w < 780 ? Face::section : Face::metric);
        std::wstring info = busy_ ? L"Reading driver information" : L"Refresh to check for compatible hardware";
        if (gpu) {
            info = gpu->memoryMb ? number(gpu->memoryMb / 1024.0, gpu->memoryMb % 1024 ? 1 : 0) + L" GB " + gpu->memoryType
                                 : L"Memory information unavailable";
            if (!gpu->driver.empty()) info += L"   •   " + gpu->driver;
        }
        c->text(info, margin + 20, y + 53, w - 40, 24, Face::body, colors->muted);
    }
    y += 111;
    if (prefs_.monitorHome && (gpu || busy_)) {
        if (c) {
            c->text(L"Live metrics", margin, y, w, 28, Face::section);
            if (!device()) c->text(busy_ ? L"Connecting…" : L"GPU unavailable", margin, y, w, 28, Face::secondary, colors->subtle, DT_RIGHT);
        }
        y += 38;
        const auto power = metrics_.values[boardPower] || !metrics_.values[chipPower] ? boardPower : chipPower;
        y += metricCards(c, {usage, temperature, clock, power}, margin, y, w) + 8;
    }
    const int left = (w - gap) / 2, right = w - left - gap, rx = margin + left + gap;
    std::vector<const Game*> recent;
    for (const auto& game : games_) if (game.lastLaunch) recent.push_back(&game);
    std::ranges::stable_sort(recent, std::greater{}, &Game::lastLaunch);
    constexpr int rowStart = 52, rowHeight = 34, rowGap = 8, bottomPadding = 16;
    constexpr int rowStep = rowHeight + rowGap;
    const int recentCount = static_cast<int>(std::min<size_t>(3, recent.size()));
    const int libraryY = y + rowStart + std::max(1, recentCount) * rowStep;
    const int panelHeight = libraryY - y + rowHeight + bottomPadding;
    if (c) {
        c->panel(margin, y, left, panelHeight);
        c->panel(rx, y, right, panelHeight);
        c->text(L"Graphics settings", margin + 18, y + 16, left - 36, 29, Face::section);
        c->text(L"Recently launched", rx + 18, y + 16, right - 36, 29, Face::section);
        if (recent.empty())
            c->text(L"No games launched yet.", rx + 18, y + rowStart, right - 36, rowHeight, Face::body, colors->muted);
    }
    for (int i = 0; i < recentCount; ++i) {
        const auto& game = *recent[i];
        const GameId id{game.target, game.steam};
        button(L"recent/" + std::to_wstring(i), game.name, rx + 18, y + rowStart + i * rowStep,
               right - 36, rowHeight, [this, id] { showGameProfile(id); }, Style::list, !busy_);
    }
    button(L"overview-graphics", L"Global Graphics", margin + 18, y + rowStart, left - 36, rowHeight,
        [this] { navigate(Page::gaming, 1); }, Style::list, true, Glyph::sliders);
    quickProfilesButton(margin + 18, y + rowStart + rowStep, left - 36, true);
    button(L"overview-library", L"Game Library", rx + 18, libraryY, right - 36, rowHeight,
        [this] { navigate(Page::gaming); }, Style::list, true, Glyph::gamepad);
    return y + panelHeight + 22;
}

void App::quickProfilesButton(int x, int y, int width, bool fromHome) {
    const auto profiles = graphicsProfiles();
    if (profiles.empty()) return;
    button(L"graphics-quick-profiles", L"Quick Profiles", x, y, width, 34, [this, profiles, fromHome] {
        std::vector<std::wstring> names;
        for (const auto& entry : profiles) names.push_back(entry.first);
        choose(controls_.at(L"graphics-quick-profiles").hwnd, names, -1, [this, &profiles, fromHome](size_t i) {
            if (fromHome) navigate(Page::gaming, 1);
            if (page_ != Page::gaming || tab_ != 1 || busy_ || !leaveDraft()) return;
            draft_ = profiles[i].second;
            notify(draft_.empty() ? L"Global settings already match the profile." : L"Graphics profile staged. Review the settings and select Apply.");
            sync(false);
        });
    }, Style::normal, !busy_, Glyph::chevronDown);
}

std::vector<std::pair<std::wstring, std::map<std::wstring, std::wstring>>> App::graphicsProfiles() const {
    std::vector<std::pair<std::wstring, std::map<std::wstring, std::wstring>>> result;
    auto current = [&](const wchar_t* key) -> std::optional<int> {
        const auto field = std::ranges::find(snapshot_.fields, key, &Field::key);
        return field == snapshot_.fields.end() ? std::nullopt : field->value;
    };
    auto add = [&](const wchar_t* name, const wchar_t* required, const auto& changes) {
        if (!current(required)) return;
        std::map<std::wstring, std::wstring> staged;
        for (const auto& [key, value] : changes)
            if (const auto active = current(key); active && active != value)
                staged.emplace(L"value/" + std::wstring(key), std::to_wstring(value));
        result.emplace_back(name, std::move(staged));
    };
    add(L"Low Latency", L"anti-lag", std::array{std::pair{L"anti-lag", 1}, std::pair{L"chill", 0}});
    if (current(L"rsr") != 1) {
        add(L"Power Saving", L"chill", std::array{std::pair{L"chill", 1}, std::pair{L"anti-lag", 0}, std::pair{L"boost", 0}});
        add(L"Image Clarity", L"sharpening", std::array{std::pair{L"sharpening", 1}});
    }
    return result;
}

void App::settingRow(const Canvas* c, const Field& field, int x, int y, int w,
                     const std::map<std::wstring, int>* profile, bool compactOption, bool repeatedRequirement) {
    const int rowWidth = w;
    auto baseline = field.value;
    if (profile) {
        w -= presetActionColumn;
        const auto saved = profile->find(field.key);
        baseline = saved != profile->end() ? std::optional(saved->second) : std::nullopt;
    }
    const std::wstring key = profile ? std::wstring(gameGraphicsPrefix) + field.key : L"value/" + field.key;
    const auto original = baseline ? std::to_wstring(*baseline) : L"";
    const auto current = field.value ? std::to_wstring(*field.value) : L"";
    const auto staged = draft_.find(key);
    const auto value = profile ? gameGraphicsValue(field, *profile) : staged == draft_.end() ? original : staged->second;
    const auto& effective = profile && value.empty() ? current : value;
    const auto* dependency = inactiveDependency(field, profile);
    const bool related = profile && !field.dependency.parent.empty();
    const bool pending = value != original && (!related || staged != draft_.end());
    const bool groupEditable = !related || gameValueGroup(field, *profile) == GameValueGroup::include;
    auto requirement = dependency ? dependencyHint(field, *dependency) : std::wstring{};
    if (!groupEditable && !dependency) {
        const auto parent = std::ranges::find(snapshot_.fields, field.dependency.parent, &Field::key);
        if (parent != snapshot_.fields.end()) requirement = L"Include " + parent->name + L" in the preset";
    }
    const bool included = !value.empty() || (profile && !related && staged == draft_.end() &&
        hasSavedGameOptions(field.key, *profile));
    const auto presetHint = profile && (!related || (groupEditable && value.empty())) ?
        (included ? L"Included in preset" : L"Uses current GPU value") : L"";
    const bool editable = !busy_ && groupEditable && (field.group != Group::display || device() != nullptr) &&
        (!tuning(field.group) || !snapshot_.tuningWriteBlocked) &&
        (!dependency || (field.toggle && effective == L"1"));
    const bool separateSlider = w < 780 && hasSlider(field);
    const int label = x + 17;
    const int labelWidth = !field.value || field.readOnly ? w - 250 :
        field.toggle ? w - 145 : !field.options.empty() ? w - 275 :
        hasSlider(field) && !separateSlider ? w - 468 : w - 234;
    const int hintWidth = w - 188;
    if (compactOption) y -= optionTrim / 2;
    const bool hasRequirement = !requirement.empty() && !repeatedRequirement;
    // Reserve room only for rows that can show secondary information.
    // The layout is independent of the draft and the current dependency state.
    const bool singleLine = field.value && !field.readOnly && (field.toggle || !field.options.empty()) &&
        !profile && field.dependency.parent.empty() && !field.systemWide && field.key != L"freesync";
    if (c) {
        c->text(field.name, label, y + (singleLine ? 17 : 8), labelWidth, 24, Face::label);
        if (!field.value) {
            c->text(L"Unavailable", x + w - 162, y + 13, 144, 33, Face::body, colors->subtle, DT_RIGHT);
            std::wstring hint = L"Capability or current value unavailable";
            if (field.key == L"rsr") {
                if (snapshot_.rsr.supported == false) hint = L"Unavailable on this configuration";
                else if (snapshot_.rsr.enabledResult) hint = L"The AMD driver could not report RSR status";
                else hint = L"The AMD driver did not provide an RSR state interface";
            } else if (field.readAfterParentChange) {
                if (profile) hint = L"Apply the required setting in Global Graphics first";
                else if (dependency) hint = requirement + L", then apply to check availability";
                else hint = L"Apply the pending mode to read this value";
            }
            c->text(hint, label, y + 31, hintWidth, 19, Face::secondary, colors->subtle);
        } else if (field.readOnly && !field.toggle) {
            const auto index = field.optionIndex(*field.value);
            const auto displayValue = index ? field.options[*index] : std::to_wstring(*field.value) + L" " + field.unit;
            c->text(displayValue, x + w - 230, y + 12, 210, 33, Face::secondary, colors->muted, DT_RIGHT);
            c->text(L"Status only", label, y + 31, hintWidth, 19, Face::secondary, colors->subtle);
        } else if (!field.options.empty()) {
            const auto hint = hasRequirement ? requirement : profile ? presetHint :
                pending && !singleLine ? L"Pending" : field.systemWide ? L"Applies to all GPUs" : L"";
            c->text(hint, label, y + 31, labelWidth, 19, Face::secondary, pending && requirement.empty() ? colors->accent : colors->subtle);
        } else if (!field.toggle) {
            const auto& range = field.range;
            const auto unitSuffix = field.unit.empty() ? L"" : L" " + field.unit;
            const auto presetRange = std::to_wstring(range.minimum) + L"–" + std::to_wstring(range.maximum) + unitSuffix;
            const auto detail = hasRequirement ? requirement : related && !*presetHint ? presetRange : profile ?
                std::wstring(presetHint) + L"  ·  " + presetRange :
                L"Driver range " + std::to_wstring(range.minimum) + L" to " + std::to_wstring(range.maximum) +
                    unitSuffix + L"  ·  Step " + std::to_wstring(range.step);
            c->text(detail, label, y + 31, labelWidth, 19, Face::secondary,
                    pending && requirement.empty() ? colors->accent : colors->subtle);
            c->text(field.unit, x + w - 50, y + 12, 41, 33, Face::secondary, colors->muted);
        } else {
            const bool enabled = effective == L"1";
            if (field.readOnly) {
                c->text(L"Status only", label, y + 31, hintWidth, 19, Face::secondary, colors->subtle);
                c->text(enabled ? L"On" : L"Off", x + w - 88, y + 12, 70, 33, Face::secondary, colors->muted, DT_RIGHT);
            } else {
                const wchar_t* scope = field.systemWide ? L"Applies to all GPUs" : L"";
                if (field.key == L"freesync") {
                    scope = pending ? (*field.value ? L"Pending · driver reports On" : L"Pending · driver reports Off") :
                                      L"AMD driver setting for this display";
                }
                c->text(hasRequirement ? requirement : profile ? presetHint : scope,
                        label, y + 31, hintWidth, 19, Face::secondary, colors->subtle);
                c->text(enabled ? L"On" : L"Off", x + w - 124, y + 12, 53, 33, Face::secondary, pending ? colors->accent : colors->muted, DT_RIGHT);
            }
        }
    }
    if (!field.value || field.readOnly) return;
    const auto stageValue = [this, key, original, field, preset = profile != nullptr]
        (std::wstring next, bool explicitSelection = false) {
        if (preset) {
            stageGameValue(field, original, std::move(next), explicitSelection);
            return;
        }
        if (next == original) draft_.erase(key); else draft_[key] = std::move(next);
        for (const auto& dependent : snapshot_.fields) {
            if (dependent.dependency.parent != field.key) continue;
            const auto pendingValue = draft_.find(L"value/" + dependent.key);
            if (pendingValue != draft_.end() && (!dependent.toggle || pendingValue->second != L"0") &&
                inactiveDependency(dependent))
                draft_.erase(pendingValue);
        }
    };
    if (!field.options.empty()) {
        const auto chosen = field.optionIndex(std::stoi(effective));
        const auto controlKey = L"choice/" + field.key;
        constexpr int optionsWidth = 232;
        button(controlKey, chosen ? field.options[*chosen] : L"Value unavailable",
               x + w - optionsWidth - 18, y + 13, optionsWidth, 34, [this, stageValue, controlKey, chosen, field] {
            choose(controls_.at(controlKey).hwnd, field.options, chosen ? static_cast<int>(*chosen) : -1,
                   [this, stageValue, field](size_t option) {
                stageValue(std::to_wstring(field.optionValue(option)));
                sync(false);
            });
        }, Style::normal, editable, Glyph::chevronDown);
    } else if (field.toggle) {
        const bool enabled = effective == L"1";
        button(L"switch/" + field.key, field.name + (enabled ? L" enabled" : L" disabled"),
               x + w - 63, y + 12, 46, 34, [this, stageValue, enabled] {
            stageValue(enabled ? L"0" : L"1");
            sync(false);
        }, enabled ? Style::toggleOn : Style::toggle, editable);
    } else {
        const int position = x + w - 177;
        if (hasSlider(field)) {
            if (separateSlider) slider(field, key, value, baseline, label, y + 50, w - 34, editable);
            else slider(field, key, value, baseline, x + w - 440, y + 15, 206, editable);
        }
        edit(key, profile ? current : field.name, value, position, y + 15, 77,
             profile ? std::optional(related && original.empty() && groupEditable ? current : original) : std::nullopt,
             editable);
        const auto step = [this, key, field, stageValue, preset = profile != nullptr](int direction) {
            const auto typed = input(key);
            wchar_t* end{};
            errno = 0;
            const int parsed = wcstol(typed.c_str(), &end, 10);
            const auto base = !errno && end != typed.c_str() && !*end && field.range.accepts(parsed) ? parsed : *field.value;
            const long long maximum = static_cast<long long>(field.range.maximum) -
                (static_cast<long long>(field.range.maximum) - field.range.minimum) % field.range.step;
            const auto next = std::clamp(static_cast<long long>(base) + direction * static_cast<long long>(field.range.step),
                static_cast<long long>(field.range.minimum), maximum);
            if (preset && typed.empty() && next == base) return;
            stageValue(std::to_wstring(next));
            sync(false);
        };
        button(L"minus/" + field.key, L"−", position - 35, y + 15, 28, 30,
            [step] { step(-1); }, Style::iconButton, editable, Glyph::minus);
        button(L"plus/" + field.key, L"+", position + 83, y + 15, 28, 30,
            [step] { step(1); }, Style::iconButton, editable, Glyph::plus);
    }
    if (profile && !related) {
        const auto action = L"preset-value/" + key;
        button(action, gameValueActionLabel(field.name, included),
               x + rowWidth - presetActionInset - presetActionSize, y + 14, presetActionSize, presetActionSize,
            [this, action, current, stageValue] {
                stageValue(controls_.at(action).style == Style::clearValue ? L"" : current, true);
                sync(false);
            }, included ? Style::clearValue : Style::includeValue, !busy_);
    }
}

int App::fieldRows(const Canvas* c, Group group, int y, int w) {
    std::vector<const Field*> fields;
    for (const auto& field : snapshot_.fields) if (field.group == group) fields.push_back(&field);
    return settingRows(c, fields, y, w);
}

int App::graphicsRows(const Canvas* c, int y, int w, const std::map<std::wstring, int>* profile) {
    std::vector<const Field*> fields;
    for (const auto& field : snapshot_.fields) if (field.group == Group::graphics &&
        (!profile || canEditGameGraphics(field) ||
         (field.readAfterParentChange && !field.systemWide &&
          (!profile->contains(field.key) || gameValueGroup(field, *profile) == GameValueGroup::exclude))))
        fields.push_back(&field);
    orderSettings(fields, graphicsOrder);
    const std::span<const Field* const> rows{fields};
    const auto advanced = std::ranges::find_if(rows, [](const Field* field) {
        return fieldOrder(graphicsOrder, field->key) >= fieldOrder(graphicsOrder, advancedGraphicsStart);
    });
    const auto basicCount = static_cast<size_t>(advanced - rows.begin());
    if (rows.empty() && profile) return y;
    const int top = y;
    if (basicCount || rows.empty()) {
        if (c) c->text(L"Graphics options", margin, y, w - 158, 33, Face::section);
        y = settingRows(c, rows.first(basicCount), y + 39, w, profile);
    }
    if (!profile) {
        const auto warning = chillFrameLimitWarning(snapshot_);
        if (!warning.empty()) {
            if (c) {
                c->panel(margin, y, w, 62);
                c->text(warning, margin + 17, y + 7, w - 34, 24, Face::secondary, colors->muted);
                c->text(L"Review Frame Rate Target Control in Advanced graphics.", margin + 17, y + 31,
                        w - 34, 24, Face::secondary, colors->subtle);
            }
            y += 77;
        }
    }
    if (advanced == rows.end()) return y;
    if (basicCount) button(L"graphics-advanced-link", L"Advanced Settings", margin + w - 152, top, 152, 33,
        [this, target = y] { jumpToSection(target); }, Style::normal);
    if (c) c->text(L"Advanced graphics", margin, y, w, 33, Face::section);
    y += 39;
    return settingRows(c, rows.subspan(basicCount), y, w, profile);
}

int App::settingRows(const Canvas* c, std::span<const Field* const> fields, int y, int w,
                     const std::map<std::wstring, int>* profile) {
    if (fields.empty()) {
        if (c) {
            c->panel(margin, y, w, 74);
            c->text(busy_ ? L"Reading capabilities…" : L"No controls available for the selected hardware.",
                    margin + 18, y + 12, w - 36, 50, Face::body, colors->muted);
        }
        return y + 89;
    }
    const bool stackSliders = w - (profile ? presetActionColumn : 0) < 780;
    const auto compact = [&](const Field& field) {
        return (field.group == Group::graphics || field.group == Group::display) && !field.dependency.parent.empty();
    };
    const auto height = [&](const Field& field) {
        return (stackSliders && hasSlider(field) ? 88 : 62) - (compact(field) ? optionTrim : 0);
    };
    for (size_t first = 0; first < fields.size();) {
        const auto family = settingFamily(*fields[first]);
        size_t end = first + 1;
        int cardHeight = settingCardPadding * 2 + height(*fields[first]);
        while (end < fields.size() && settingFamily(*fields[end]) == family) {
            cardHeight += height(*fields[end]);
            ++end;
        }
        if (c && y + cardHeight >= scroll_ && y <= scroll_ + viewportHeight_)
            c->panel(margin, y, w, cardHeight, colors->panel, colors->line, 10);
        y += settingCardPadding;
        for (size_t i = first; i < end; ++i) {
            const auto& field = *fields[i];
            const int rowHeight = height(field);
            if (!c || (y + rowHeight >= scroll_ && y <= scroll_ + viewportHeight_)) {
                if (c && i + 1 < end)
                    c->line(margin + 1, y + rowHeight - 1, margin + w - 1, y + rowHeight - 1, colors->line);
                const bool repeatedRequirement = profile && i > first && fields[i - 1]->value &&
                    !fields[i - 1]->readOnly && fields[i - 1]->dependency == field.dependency;
                settingRow(c, field, margin, y, w, profile, compact(field), repeatedRequirement);
            }
            y += rowHeight;
        }
        y += settingCardPadding + (end < fields.size() ? settingCardGap : 14);
        first = end;
    }
    return y;
}

void App::plot(const Canvas* c, Metric id, int x, int y, int w, int h) {
    if (!c) return;
    c->panel(x, y, w, h);
    c->text(metricNames[id], x + 18, y + 12, w - 99, 28, Face::section);
    c->text(valueText(metrics_.values[id], id), x + w - 74, y + 12, 56, 28, Face::label, colors->accent, DT_RIGHT);
    const int left = x + 45, top = y + 54, ph = h - 89, pw = w - 66;
    double maximum = id == usage || id == temperature ? 100.0 : 1.0;
    for (const auto& sample : history_) if (sample.values[id]) maximum = std::max(maximum, *sample.values[id]);
    maximum = id == usage ? 100.0 : std::ceil(maximum / 10.0) * 10.0;
    for (int i = 0; i <= 4; ++i) {
        const int level = top + ph * i / 4;
        c->line(left, level, left + pw, level, colors->line);
        c->text(number(maximum * (4 - i) / 4.0), x + 4, level - 9, 33, 18, Face::secondary, colors->subtle, DT_RIGHT);
    }
    const auto window = static_cast<std::uint64_t>(60 * prefs_.intervalMs);
    const auto latest = history_.empty() ? 0 : history_.back().timeMs;
    std::uint64_t previousTime{};
    bool previous = false;
    int lastX{}, lastY{};
    for (const auto& sample : history_) {
        const auto value = sample.values[id];
        if (sample.timeMs > latest || latest - sample.timeMs > window) continue;
        const int sx = left + pw - static_cast<int>(static_cast<std::uint64_t>(pw) * (latest - sample.timeMs) / window);
        if (value) {
            const int sy = top + ph - static_cast<int>(ph * std::clamp(*value / maximum, 0.0, 1.0));
            if (previous && sample.timeMs - previousTime <= static_cast<std::uint64_t>(prefs_.intervalMs * 3 / 2))
                c->line(lastX, lastY, sx, sy, colors->accent, 2);
            else c->circle(sx - 2, sy - 2, 4, colors->accent);
            lastX = sx; lastY = sy;
        }
        previous = value.has_value();
        previousTime = sample.timeMs;
    }
    c->text(L"Last " + std::to_wstring(60 * prefs_.intervalMs / 1000) + L" seconds", left, y + h - 30, pw, 22, Face::secondary, colors->subtle);
    if (std::ranges::none_of(history_, [id](const Metrics& row) { return row.values[id].has_value(); }))
        c->text(L"No live reading available", left, top + ph / 2 - 12, pw, 24, Face::label, colors->muted, DT_CENTER);
}

void App::fanPlot(const Canvas* c, int x, int y, int w, int h) {
    if (!c || snapshot_.curve.empty()) return;
    c->panel(x, y, w, h, colors->background);
    const int left = x + 38, top = y + 20, ph = h - 49, pw = w - 55;
    for (int i = 0; i <= 4; ++i) {
        const int ly = top + ph * i / 4;
        c->line(left, ly, left + pw, ly, colors->line);
        c->text(std::to_wstring(100 - i * 25), x + 4, ly - 8, 24, 16, Face::secondary, colors->subtle, DT_RIGHT);
    }
    Edits staged;
    std::wstring reason;
    const auto& curve = validEdits(staged, reason) ? staged.curve : snapshot_.curve;
    const int minimum = snapshot_.fanTemperature.minimum;
    const int maximum = snapshot_.fanTemperature.maximum;
    int prevX{}, prevY{};
    for (size_t i = 0; i < curve.size(); ++i) {
        const int sx = left + static_cast<int>(pw * (static_cast<double>(curve[i].temperature) - minimum) /
            std::max(1.0, static_cast<double>(maximum) - minimum));
        const int sy = top + ph - ph * std::clamp(curve[i].speed, 0, 100) / 100;
        if (i) c->line(prevX, prevY, sx, sy, colors->accent, 2);
        c->circle(sx - 4, sy - 4, 8, colors->accent);
        prevX = sx; prevY = sy;
    }
    c->text(std::to_wstring(minimum) + L" °C", left, y + h - 27, pw, 22, Face::secondary, colors->muted);
    c->text(std::to_wstring(maximum) + L" °C", left, y + h - 27, pw, 22, Face::secondary, colors->muted, DT_RIGHT);
}

int App::performance(const Canvas* c, int width) {
    const int w = width - margin * 2;
    int y = title(c, L"Performance", width);
    y = tabs(c, {L"Metrics", L"Tuning", L"Profiles"}, y, width);
    if (tab_ == 0) {
        if (!device() && recordedMetrics_.empty()) {
            if (c) {
                c->panel(margin, y, w, 84);
                c->text(busy_ ? L"Connecting to the AMD driver…" : L"Live metrics require a compatible AMD GPU.",
                        margin + 18, y + 14, w - 36, 55, Face::body, colors->muted);
            }
            return y + 107;
        }
        button(L"export-metrics", L"Export CSV", margin + w - 122, y, 122, 33,
               [this] { exportMetrics(); }, Style::normal, !history_.empty(), Glyph::exportFile);
        const bool logging = !recordingGpu_.empty();
        button(L"save-session-log", L"Save Session", margin + w - 254, y, 124, 33,
            [this] { saveMetricsLog(); }, Style::normal, !logging && !recordedMetrics_.empty(), Glyph::exportFile);
        button(L"toggle-session-log", logging ? L"Stop Log" : L"Start Log", margin + w - 364, y, 102, 33,
            [this] { toggleMetricsLog(); }, logging ? Style::accent : Style::normal,
            !busy_ && (logging || (device() && recordedMetrics_.empty())));
        if (c) c->text(logging ? L"Recording session" : L"Live metrics", margin, y, w - 378, 33, Face::section);
        y += 43;
        y += metricCards(c, {usage, temperature, hotspot, boardPower}, margin, y, w);
        y += metricCards(c, {clock, memoryClock, fanRpm, memoryUsed}, margin, y, w);
        const int pair = (w - gap) / 2;
        plot(c, usage, margin, y, pair, 207);
        plot(c, temperature, margin + pair + gap, y, w - pair - gap, 207);
        y += 221;
        y += metricCards(c, {voltage, chipPower}, margin, y, w);
        y += metricCards(c, {cpuUsage, systemRamUsed, fps}, margin, y, w);
        if (c) c->text(L"FPS is available in supported fullscreen sessions.", margin, y, w, 26, Face::secondary, colors->muted);
        return y + 34;
    }
    if (tab_ == 2) {
        if (c) {
            c->panel(margin, y, w, 196);
            c->text(L"Tuning profiles", margin + 18, y + 13, w - 36, 33, Face::section);
            c->text(L"Export the current manual settings or import a profile for this GPU model.", margin + 18, y + 52, w - 36, 24, Face::body, colors->muted);
            c->text(L"Imported values are staged in Tuning and require Apply.", margin + 18, y + 81, w - 36, 23, Face::body, colors->muted);
            c->text(L"Recovery profiles contain manual values. Factory and preset modes are separate.", margin + 18, y + 108, w - 36, 23, Face::secondary, colors->subtle);
        }
        button(L"export-profile", L"Export Current", margin + 18, y + 145, 146, 35,
               [this] { exportProfile(); }, Style::normal, !busy_ && device(), Glyph::exportFile);
        button(L"import-profile", L"Import Profile", margin + 173, y + 145, 140, 35, [this] {
            if (const auto file = fileDialog(false, L"Import tuning profile", L"*.atprofile", REDOVERDRIVE_NAME_W L" profile"))
                stageProfile(*file);
        }, Style::accent, !busy_ && device(), Glyph::importFile);
        button(L"recovery", L"Load Recovery", margin + 322, y + 145, 145, 35, [this] {
            const auto* gpu = device();
            if (!gpu) return;
            const auto verified = recoveryFile(local_, gpu->recoveryKey);
            const auto legacy = recoveryFile(local_, gpu->legacyRecoveryKey);
            auto entries = recoveryProfiles(verified);
            const auto legacyStart = entries.size();
            if (legacy != verified) {
                const auto older = recoveryProfiles(legacy);
                entries.insert(entries.end(), older.begin(), older.end());
            }
            if (entries.empty()) { notify(L"No valid recovery profile exists for this GPU."); return; }
            std::vector<std::wstring> labels;
            int pending = 0;
            for (size_t i = 0; i < entries.size(); ++i) {
                if (entries[i] == verified) labels.push_back(L"Last verified backup");
                else if (entries[i] == legacy) labels.push_back(L"Older verified backup");
                else labels.push_back((i < legacyStart ? L"Pending backup " : L"Older pending backup ") + std::to_wstring(++pending));
            }
            choose(controls_.at(L"recovery").hwnd, labels, -1, [this, &entries](size_t i) { stageProfile(entries[i]); });
        },
               Style::normal, !busy_ && device());
        return y + 224;
    }

    if (!device()) return fieldRows(c, Group::core, y, w);
    if (c) {
        c->panel(margin, y, w, 195);
        c->text(L"GPU tuning", margin + 18, y + 12, w - 354, 28, Face::section);
        std::wstring detail = snapshot_.factory == true ? L"Factory settings" : L"Custom or driver-managed settings";
        for (const auto& [id, name] : snapshot_.presets) if (id == snapshot_.currentPreset) detail = name;
        const auto mode = std::ranges::find(autoTuningModes, static_cast<AutoTuningMode>(snapshot_.automaticMode.value_or(0)));
        if (mode != autoTuningModes.end()) detail = autoTuningNames[mode - autoTuningModes.begin()];
        c->text(!snapshot_.factory ? L"Tuning mode unavailable" : detail, margin + 18, y + 42, w - 354, 23, Face::body, colors->muted);
        c->line(margin + 18, y + 74, margin + w - 18, y + 74, colors->line);
    }
    button(L"preset", L"Driver Presets", margin + w - 310, y + 22, 145, 33, [this] {
        std::vector<std::wstring> names;
        int current = -1;
        for (const auto& [id, name] : snapshot_.presets) {
            if (id == snapshot_.currentPreset) current = static_cast<int>(names.size());
            names.push_back(name);
        }
        choose(controls_.at(L"preset").hwnd, names, current, [this](size_t i) { preset(snapshot_.presets[i].first); });
    }, Style::normal, !busy_ && !snapshot_.tuningWriteBlocked && !snapshot_.presets.empty(), Glyph::chevronDown);
    button(L"factory", L"Reset to Factory", margin + w - 157, y + 22, 139, 33, [this] { preset(-1); }, Style::normal,
           !busy_ && (snapshot_.autoTuningResetAvailable || (!snapshot_.tuningWriteBlocked && snapshot_.factory.has_value() &&
               (!*snapshot_.factory || snapshot_.currentPreset || snapshot_.automaticMode.value_or(0) != 0))));
    if (c) {
        c->text(L"Auto Tuning", margin + 18, y + 82, w - 36, 27, Face::label);
        const wchar_t* detail = L"AMD automatically tunes the selected GPU.";
        if (snapshot_.autoTuningResetAvailable) detail = L"Auto Tuning values unverified. Refresh or Reset to Factory.";
        else if (snapshot_.autoTuningPending) detail = snapshot_.tuningWriteBlocked
            ? L"Waiting for the driver to confirm Auto Tuning. Select Refresh to check."
            : L"Auto Tuning is waiting for another GPU.";
        else if (std::ranges::none_of(snapshot_.autoTuningSupport, [](auto state) { return state == true; }))
            detail = L"Unavailable on the selected GPU or driver.";
        else if (!atFactoryTuning(snapshot_)) detail = L"Available only when the GPU is at factory tuning.";
        else if (!snapshot_.tuningReadbackReady) detail = L"The driver could not read the factory tuning values.";
        c->text(detail, margin + 18, y + 111, w - 36, 23, Face::body, colors->muted);
    }
    for (size_t i = 0; i < autoTuningModes.size(); ++i)
        button(L"auto-tuning/" + std::to_wstring(i), autoTuningNames[i], margin + 18 + static_cast<int>(i) * 148,
               y + 145, 138, 33, [this, i] { startAutoTuning(autoTuningModes[i]); },
               Style::normal, !busy_ && canStartAutoTuning(snapshot_, i));
    y += 218;
    const auto tuningSection = [&](std::wstring_view label, Group group, int at) {
        if (c) c->text(label, margin, at, w, 30, Face::section);
        return fieldRows(c, group, at + 36, w);
    };
    y = tuningSection(L"GPU clock and voltage", Group::core, y);
    y = tuningSection(L"VRAM tuning", Group::memory, y);
    y = tuningSection(L"Fan tuning", Group::fan, y);
    const int points = static_cast<int>(snapshot_.curve.size());
    if (!points) {
        if (c) {
            c->panel(margin, y, w, 73);
            c->text(L"Fan curve unavailable", margin + 18, y + 12, w - 36, 49, Face::label, colors->muted);
        }
        return tuningSection(L"Power tuning", Group::power, y + 93) + 10;
    }
    if (c) {
        c->panel(margin, y, w, 247 + points * 42);
        c->text(L"Fan curve", margin + 18, y + 11, w - 36, 31, Face::section);
        c->text(L"Temperature and speed must follow the driver increments.", margin + 18, y + 44, w - 36, 23, Face::secondary, colors->muted);
        fanPlot(c, margin + 18, y + 77, w - 36, 118);
        c->text(L"Temperature (°C)", margin + w - 246, y + 205, 132, 26, Face::secondary, colors->muted);
        c->text(L"Fan speed (%)", margin + w - 112, y + 205, 102, 26, Face::secondary, colors->muted);
    }
    y += 236;
    for (size_t i = 0; i < snapshot_.curve.size(); ++i) {
        const auto& point = snapshot_.curve[i];
        auto value = [&](const std::wstring& key, int original) {
            const auto found = draft_.find(key);
            return found == draft_.end() ? std::to_wstring(original) : found->second;
        };
        if (c) c->text(L"Point " + std::to_wstring(i + 1), margin + 18, y, w - 300, 30, Face::body);
        const auto temp = L"fan/t" + std::to_wstring(i), speed = L"fan/s" + std::to_wstring(i);
        if (snapshot_.tuningWriteBlocked) {
            if (c) {
                c->text(value(temp, point.temperature), margin + w - 246, y, 86, 30, Face::body, colors->muted);
                c->text(value(speed, point.speed), margin + w - 112, y, 86, 30, Face::body, colors->muted);
            }
        } else {
            edit(temp, L"Temperature", value(temp, point.temperature), margin + w - 246, y, 86, std::to_wstring(point.temperature));
            edit(speed, L"Fan speed", value(speed, point.speed), margin + w - 112, y, 86, std::to_wstring(point.speed));
        }
        y += 42;
    }
    return tuningSection(L"Power tuning", Group::power, y + 35) + 10;
}

int App::smart(const Canvas* c, int width) {
    const int w = width - margin * 2;
    constexpr int actionWidth = 136, actionGap = 8, y = 76;
    const int actionLeft = margin + w - actionWidth * 2 - actionGap;
    if (c) c->text(L"Smart Technology", margin, 17, actionLeft - margin - 12, 48, Face::title);
    button(L"smart-display", L"Display Settings", actionLeft, 24, actionWidth, 34, [this] { navigate(Page::settings, 1); });
    button(L"smart-graphics", L"Global Graphics", actionLeft + actionWidth + actionGap, 24, actionWidth, 34,
        [this] { navigate(Page::gaming, 1); });
    constexpr std::pair<const wchar_t*, const wchar_t*> features[]{
        {L"Smart Access Memory", L"sam"}, {L"AMD FreeSync", L"freesync"},
        {L"Radeon Super Resolution", L"rsr"}, {L"Radeon Anti-Lag", L"anti-lag"},
        {L"Radeon Boost", L"boost"}, {L"AMD Fluid Motion Frames", L"afmf"},
        {L"FSR Upscaling Upgrade", L"fsr-upgrade"}, {L"FSR Frame Generation Upgrade", L"fsr-frame-gen"},
    };
    const int panelHeight = 18 + static_cast<int>(std::size(features)) * 42;
    if (c) {
        c->panel(margin, y, w, panelHeight);
        int row = y + 9;
        for (const auto& [name, key] : features) {
            const auto field = std::ranges::find(snapshot_.fields, key, &Field::key);
            const auto value = field == snapshot_.fields.end() ? std::optional<int>{} : field->value;
            c->text(name, margin + 18, row, w - 180, 40, Face::label);
            c->text(!value ? L"Unavailable" : (*value ? L"On" : L"Off"), margin + w - 145, row, 126, 40,
                    Face::label, !value ? colors->subtle : *value ? colors->green : colors->muted, DT_RIGHT);
            if (row + 42 < y + panelHeight - 9) c->line(margin + 18, row + 40, margin + w - 18, row + 40, colors->line);
            row += 42;
        }
        const auto* screen = display();
        c->text(screen ? L"FreeSync display  ·  " + screen->name : L"FreeSync requires an AMD display.", margin, y + panelHeight + 8, w, 25,
                Face::secondary, colors->muted);
    }
    return y + panelHeight + 46;
}

void App::displaySelector(const Display* d, int x, int y) {
    if (snapshot_.displays.empty() || (d && snapshot_.displays.size() == 1)) return;
    button(L"display-select", d ? d->name : L"Select Display", x, y, 200, 34, [this] {
        std::vector<std::wstring> names;
        int current = -1;
        for (const auto& screen : snapshot_.displays) {
            if (screen.key == snapshot_.display) current = static_cast<int>(names.size());
            const auto connection = screen.connector.empty() ? L"" : L"  ·  " + screen.connector;
            names.push_back(std::to_wstring(names.size() + 1) + L"  " + screen.name + connection +
                            (screen.desktopAttached == false ? L" (inactive)" :
                             !screen.desktopAttached ? L" (status unavailable)" : L""));
        }
        choose(controls_.at(L"display-select").hwnd, names, current, [this](size_t i) {
            if (snapshot_.displays[i].key != snapshot_.display && leaveDraft()) refresh(false, {}, snapshot_.displays[i].key);
        });
    }, Style::normal, !busy_, Glyph::chevronDown);
}

int App::displayResolutions(const Canvas* c, int y, int w) {
    const auto* screen = display();
    const bool available = snapshot_.customResolutionsSupported;
    if (c) {
        c->panel(margin, y, w, available ? 162 : 165);
        c->text(L"Custom resolutions", margin + 18, y + 10, w / 2 - 18, 36, Face::section);
        if (screen) c->text(screen->name, margin + w / 2, y + 10, w / 2 - 18, 36, Face::label, colors->muted, DT_RIGHT);
    }
    if (!available) {
        if (c) {
            c->text(L"Custom resolutions unavailable", margin + 18, y + 53, w - 36, 24, Face::label);
            c->paragraph(snapshot_.customResolutionUnavailable.empty() ? (screen && screen->active() ?
                L"The driver does not expose custom modes for this display." : L"Select an active AMD display.") :
                snapshot_.customResolutionUnavailable, margin + 18, y + 83, w - 36, 34, Face::secondary, colors->muted);
        }
        button(L"custom-windows-display", L"Windows Display Settings", margin + 18, y + 116, 211, 33,
               [this] { openPath(L"ms-settings:display"); }, Style::normal, true, Glyph::monitor);
        return y + 183;
    }
    if (c) {
        c->text(L"Add a progressive mode using reduced blanking.", margin + 18, y + 49, w - 36, 24, Face::body);
        c->text(L"Select saved modes through Windows Display Settings.", margin + 18, y + 75, w - 36, 20, Face::secondary, colors->muted);
        c->text(L"Width (px)", margin + 18, y + 99, 123, 22, Face::label);
        c->text(L"Height (px)", margin + 152, y + 99, 123, 22, Face::label);
        c->text(L"Refresh rate (Hz)", margin + 286, y + 99, 123, 22, Face::label);
    }
    constexpr std::tuple<const wchar_t*, const wchar_t*, int> inputs[]{
        {L"display-mode/width", L"Width", 18}, {L"display-mode/height", L"Height", 152},
        {L"display-mode/refresh", L"Refresh rate", 286},
    };
    for (const auto& [key, cue, offset] : inputs) {
        const auto value = draft_.find(key);
        edit(key, cue, value == draft_.end() ? L"" : value->second, margin + offset, y + 119, 122, L"");
    }
    y += 180;
    if (c) c->text(L"Saved custom modes", margin, y, w - 225, 33, Face::section);
    button(L"custom-windows-display", L"Windows Display Settings", margin + w - 211, y, 211, 33,
           [this] { openPath(L"ms-settings:display"); }, Style::normal, true, Glyph::monitor);
    y += 46;
    if (snapshot_.customResolutions.empty()) {
        if (c) c->text(L"No custom modes saved for this display.", margin, y, w, 26, Face::body, colors->muted);
        return y + 50;
    }
    for (size_t i = 0; i < snapshot_.customResolutions.size(); ++i) {
        const auto& mode = snapshot_.customResolutions[i];
        const bool active = snapshot_.currentResolution && sameActiveResolution(mode, *snapshot_.currentResolution);
        if (c && y + 56 >= scroll_ && y <= scroll_ + viewportHeight_) {
            c->panel(margin, y, w, 50);
            c->text(resolutionText(mode), margin + 16, y, w - 260, 50, Face::label);
            if (active) c->text(L"In use", margin + w - 207, y, 97, 50, Face::secondary, colors->green, DT_RIGHT);
        }
        if (y + 130 >= listScrollStart() && y <= listScrollStart() + viewportHeight_ + 110)
            button(L"remove-mode/" + std::to_wstring(i), L"Remove", margin + w - 100, y + 9, 86, 32,
                   [this, mode] { removeCustomResolution(mode); }, Style::normal, !busy_ && !active && snapshot_.currentResolution.has_value());
        y += 58;
    }
    return y + 18;
}

int App::displayGamma(const Canvas* c, int y, int w) {
    const auto& state = snapshot_.displayGamma;
    if (c) {
        c->panel(margin, y, w, state ? 156 : 101);
        c->text(L"Display gamma", margin + 18, y + 8, w - 36, 36, Face::section);
    }
    if (!state) {
        if (c) {
            c->text(L"Unavailable", margin + 18, y + 43, w - 36, 22, Face::label, colors->muted);
            c->paragraph(snapshot_.displayGammaUnavailable.empty() ? L"The driver does not expose SDR gamma for this display." :
                snapshot_.displayGammaUnavailable, margin + 18, y + 67, w - 36, 30, Face::secondary, colors->muted);
        }
        return y + 120;
    }
    if (c) {
        const wchar_t* mode = L"Unknown";
        switch (state->mode) {
        case DisplayGamma::Mode::sRGB: mode = L"sRGB"; break;
        case DisplayGamma::Mode::bt709: mode = L"BT.709"; break;
        case DisplayGamma::Mode::gamma36: mode = L"Gamma 3.6"; break;
        case DisplayGamma::Mode::coefficient: mode = L"Custom coefficients"; break;
        case DisplayGamma::Mode::reGammaRamp: mode = L"Custom ramp"; break;
        case DisplayGamma::Mode::defaultRamp: mode = L"Default ramp"; break;
        }
        auto current = L"Current driver mode  ·  " + std::wstring(mode);
        if (state->mode == DisplayGamma::Mode::coefficient)
            current += L"  ·  Gamma " + number(state->coefficients.back() / 1000.0, 3);
        c->text(current, margin + 18, y + 45, w - 36, 23, Face::label);
        c->text(L"New SDR gamma (1.600–2.800)", margin + 18, y + 71, w - 36, 22, Face::body, colors->muted);
    }
    const auto value = draft_.find(L"display-gamma");
    edit(L"display-gamma", L"e.g. 2.200", value == draft_.end() ? L"" : value->second, margin + 18, y + 105, 113, L"");
    button(L"apply-gamma", L"Apply Gamma", margin + 140, y + 104, 115, 33,
           [this] { applyDisplayGamma(); }, Style::accent, canApplyDisplayGamma());
    button(L"restore-gamma", L"Restore Previous Gamma", margin + 264, y + 104, 197, 33,
           [this] { undoDisplayGamma(); }, Style::normal, canUndoDisplayGamma());
    return y + 175;
}

int App::settings(const Canvas* c, int width) {
    const int w = width - margin * 2;
    int y = 55;
    if (c) c->text(L"System / Settings", margin, 7, w, 42, Face::title);
    y = tabs(c, {L"System", L"Display", L"Preferences"}, y, width);
    if (displayPage()) {
        const auto* d = display();
        const bool resolutions = resolutionsPage();
        const int displayTabsY = y;
        button(L"display-controls-tab", L"Controls", margin, y, 92, 34,
               [this] { navigate(Page::settings, 1, DisplaySection::controls); }, resolutions ? Style::tab : Style::activeTab);
        button(L"display-resolutions-tab", L"Resolutions", margin + 100, y, 116, 34,
               [this] { navigate(Page::settings, 1, DisplaySection::resolutions); }, resolutions ? Style::activeTab : Style::tab);
        displaySelector(d, margin + w - 200, y);
        y += 48;
        if (resolutions) return displayResolutions(c, y, w);

        if (c) {
            c->panel(margin, y, w, d ? 111 : 94);
            std::wstring name = d ? d->name : L"No compatible display detected";
            if (d) {
                std::wstring signal = L"Active signal unavailable";
                if (d->active() && snapshot_.currentResolution) {
                    const auto& mode = *snapshot_.currentResolution;
                    signal = L"Active signal  " + std::to_wstring(mode.width) + L" × " + std::to_wstring(mode.height) +
                        L" at " + (d->refresh > 0 ? number(d->refresh, 2) : std::to_wstring(mode.refresh)) + L" Hz";
                } else if (d->width > 0 && d->height > 0) {
                    signal = L"Native resolution  " + std::to_wstring(d->width) + L" × " + std::to_wstring(d->height);
                }
                const auto colorMode = !d->active() ? L"" : d->colorMode == DisplayColorMode::unknown ?
                    L"  ·  Color mode unavailable" : L"  ·  " + std::wstring(displayColorModeName(d->colorMode));
                const auto desktop = d->desktopWidth > 0 && d->desktopHeight > 0 ? L"Desktop  " +
                    std::to_wstring(d->desktopWidth) + L" × " + std::to_wstring(d->desktopHeight) +
                    (d->orientation.empty() ? L"" : L"  ·  " + d->orientation) :
                    (d->desktopAttached == false ? L"Inactive display  ·  Activate it in Windows to make changes" :
                     d->active() ? L"Desktop details unavailable" : L"Desktop attachment could not be verified");
                const auto link = d->connector.empty() ? L"Connection unavailable" : d->connector;
                const auto depth = d->bitsPerChannel ? std::to_wstring(*d->bitsPerChannel) + L" bpc" : L"Color depth unavailable";
                const auto pixel = d->pixelFormat.empty() ? L"Pixel format unavailable" : d->pixelFormat;
                const auto hdcp = d->hdcp ? (*d->hdcp ? L"HDCP enabled" : L"HDCP disabled") : L"HDCP status unavailable";
                const auto owner = std::ranges::find(snapshot_.devices, d->gpu, &Device::key);
                if (owner != snapshot_.devices.end() && owner->key != snapshot_.gpu)
                    name += L"  ·  " + gpuLabel(*owner);
                c->text(signal + colorMode, margin + 18, y + 42, w - 36, 21, Face::body, colors->muted);
                c->text(desktop + L"  ·  " + link, margin + 18, y + 64, w - 36, 20, Face::secondary, colors->muted);
                c->text(d->active() && !d->canConfigure() ? L"Display identity could not be verified" :
                        depth + L"  ·  " + pixel + L"  ·  " + hdcp,
                    margin + 18, y + 85, w - 36, 20, Face::secondary, colors->muted);
            } else {
                c->text(L"Windows can manage displays that ADLX does not expose.", margin + 18, y + 53, w - 36, 24, Face::body, colors->muted);
            }
            c->text(name, margin + 18, y + 8, w - 247, 32, Face::section);
        }
        button(L"windows-display", L"Windows Display Settings", margin + w - 229, y + 9, 211, 31,
            [this] { openPath(L"ms-settings:display"); }, Style::normal, true, Glyph::monitor);
        y += d ? 128 : 113;
        if (!d || !d->active()) return y + 5;

        std::vector<const Field*> options, color;
        for (const auto& field : snapshot_.fields) if (field.group == Group::display) {
            const auto rank = fieldOrder(displayOrder, field.key);
            const bool colorField = rank < std::ssize(displayOrder) && rank >= fieldOrder(displayOrder, customColorStart);
            (colorField ? color : options).push_back(&field);
        }
        orderSettings(options, displayOrder);
        orderSettings(color, displayOrder);
        if (c) c->text(L"Display options", margin, y, w - 286, 34, Face::section);
        button(L"display-backup", L"Export Settings", margin + w - 270, y, 128, 33,
            [this] { exportSettings(Group::display); }, Style::normal, !busy_ && d->canConfigure(), Glyph::exportFile);
        button(L"display-restore", L"Review Backup", margin + w - 134, y, 134, 33,
            [this] { importSettings(Group::display); }, Style::normal, !busy_ && device() && d->canConfigure(), Glyph::importFile);
        y += 41;
        if (!device()) {
            if (c) c->text(L"Select a GPU to apply display options.", margin, y, w, 24, Face::secondary, colors->muted);
            y += 30;
        }
        y = settingRows(c, options, y, w);
        button(L"display-color-link", L"Color and output", margin + 224, displayTabsY, 144, 34,
               [this, target = y] { jumpToSection(target); }, Style::normal);
        if (c) c->text(L"Color and output", margin, y, w, 33, Face::section);
        y += 39;
        const auto colorRows = std::span<const Field* const>{color};
        const size_t depthRows = !colorRows.empty() && colorRows.front()->key == L"color-depth" ? 1 : 0;
        if (depthRows) y = settingRows(c, colorRows.first(depthRows), y, w);
        {
            const auto& formats = d->supportedPixelFormatValues;
            const auto current = std::ranges::find(formats, d->pixelFormatValue.value_or(-1));
            const bool available = d->canConfigure() && !d->identity.ends_with(L'|') &&
                std::ranges::count(snapshot_.displays, d->identity, &Display::identity) == 1 &&
                formats.size() > 1 && current != formats.end() && d->bitsPerChannel && d->refresh > 0 &&
                d->width > 0 && d->height > 0 && d->desktopWidth > 0 && d->desktopHeight > 0;
            if (c) {
                c->panel(margin, y, w, 62);
                c->text(L"Output pixel format", margin + 18, y + 7, w - 286, 24, Face::label);
                c->text(available ? L"Confirm to keep a test format." : L"Format changes unavailable on this display.",
                    margin + 18, y + 32, w - 286, 20, Face::secondary, colors->muted);
            }
            button(L"display-pixel-format", d->pixelFormat.empty() ? L"Unavailable" : d->pixelFormat,
                margin + w - 252, y + 14, 234, 34, [this] {
                    if (busy_) return;
                    const auto* screen = display();
                    if (!screen || !screen->pixelFormatValue) return;
                    const auto formats = screen->supportedPixelFormatValues;
                    const auto current = std::ranges::find(formats, *screen->pixelFormatValue);
                    if (current == formats.end()) return;
                    const auto selected = static_cast<int>(current - formats.begin());
                    choose(controls_.at(L"display-pixel-format").hwnd, screen->supportedPixelFormats, selected,
                        [this, selected, &formats](size_t option) {
                            if (option != static_cast<size_t>(selected)) previewPixelFormat(formats[option]);
                        });
                }, Style::normal, !busy_ && available, Glyph::chevronDown);
            y += 78;
        }
        if (colorRows.size() > depthRows) y = settingRows(c, colorRows.subspan(depthRows), y, w);
        y = displayGamma(c, y, w);
        return y + 10;
    }
    if (tab_ == 2) {
        if (c) {
            c->text(L"Appearance", margin, y, w, 30, Face::section);
            c->panel(margin, y + 36, w, 64);
            c->text(L"Light theme", margin + 18, y + 36, w - 165, 64, Face::label);
            c->text(prefs_.lightTheme ? L"On" : L"Off", margin + w - 123, y + 36, 48, 64,
                Face::secondary, colors->muted, DT_RIGHT);
        }
        button(L"light-theme", prefs_.lightTheme ? L"Light theme enabled" : L"Light theme disabled",
            margin + w - 64, y + 51, 46, 34, [this] {
                prefs_.lightTheme = !prefs_.lightTheme;
                savePreferences();
            }, prefs_.lightTheme ? Style::toggleOn : Style::toggle);
        y += 114;
        if (c) {
            c->panel(margin, y, w, 351);
            c->text(L"Metric update interval", margin + 18, y + 13, w - 182, 40, Face::label);
            c->line(margin + 18, y + 59, margin + w - 18, y + 59, colors->line);
            c->text(L"Live telemetry on Home", margin + 18, y + 65, w - 158, 40, Face::label);
            c->line(margin + 18, y + 112, margin + w - 18, y + 112, colors->line);
            c->text(L"Pause telemetry in the background", margin + 18, y + 119, w - 165, 40, Face::label);
            c->line(margin + 18, y + 165, margin + w - 18, y + 165, colors->line);
            c->text(L"Discover Steam games on first use", margin + 18, y + 172, w - 165, 40, Face::label);
            c->line(margin + 18, y + 218, margin + w - 18, y + 218, colors->line);
            c->text(L"Start page", margin + 18, y + 225, w - 200, 40, Face::label);
            c->line(margin + 18, y + 271, margin + w - 18, y + 271, colors->line);
            if (preferencesUnreadable_)
                c->text(L"Preferences could not be read. Reset Preferences can replace the existing file.",
                        margin + 18, y + 318, w - 36, 23, Face::secondary, colors->muted);
        }
        button(L"interval", number(prefs_.intervalMs / 1000.0, prefs_.intervalMs == 1500 ? 1 : 0) + L" s",
               margin + w - 130, y + 15, 112, 34, [this] {
            static constexpr int values[]{1000, 1500, 3000, 5000};
            const auto current = std::ranges::find(values, prefs_.intervalMs) - values;
            choose(controls_.at(L"interval").hwnd, {L"1 second", L"1.5 seconds", L"3 seconds", L"5 seconds"}, static_cast<int>(current),
                   [this](size_t i) { prefs_.intervalMs = values[i]; history_.clear(); savePreferences(); });
        }, Style::normal, true, Glyph::chevronDown);
        button(L"monitor-home", prefs_.monitorHome ? L"Home telemetry enabled" : L"Home telemetry disabled", margin + w - 64, y + 69, 46, 34,
               [this] { prefs_.monitorHome = !prefs_.monitorHome; savePreferences(); }, prefs_.monitorHome ? Style::toggleOn : Style::toggle);
        button(L"monitor-background", prefs_.pauseInBackground ? L"Background pause enabled" : L"Background pause disabled",
               margin + w - 64, y + 123, 46, 34, [this] { prefs_.pauseInBackground = !prefs_.pauseInBackground; savePreferences(); },
               prefs_.pauseInBackground ? Style::toggleOn : Style::toggle);
        button(L"scan-steam-start", prefs_.scanSteamOnOpen ? L"Steam auto discovery enabled" : L"Steam auto discovery disabled",
               margin + w - 64, y + 176, 46, 34, [this] { prefs_.scanSteamOnOpen = !prefs_.scanSteamOnOpen; savePreferences(); },
               prefs_.scanSteamOnOpen ? Style::toggleOn : Style::toggle);
        const std::vector<std::wstring> startPages{L"Home", L"Metrics", L"Tuning", L"Gaming", L"System"};
        button(L"start-page", startPages.at(static_cast<size_t>(prefs_.startPage)), margin + w - 153, y + 229, 135, 34,
            [this, startPages] {
                choose(controls_.at(L"start-page").hwnd, startPages, static_cast<int>(prefs_.startPage), [this](size_t i) {
                    prefs_.startPage = static_cast<StartPage>(i);
                    savePreferences();
                });
            }, Style::normal, true, Glyph::chevronDown);
        button(L"reset-prefs", L"Reset Preferences", margin + 18, y + 282, 151, 35, [this] {
            if (preferencesUnreadable_ && MessageBoxW(hwnd_, L"Replace the unreadable preferences file with defaults?",
                L"Reset preferences", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
            prefs_ = {};
            history_.clear();
            savePreferences(true);
        });
        button(L"data-folder", L"Open Data Folder", margin + 181, y + 282, 156, 35, [this] {
            std::error_code error;
            if (!local_.empty()) fs::create_directories(local_, error);
            if (local_.empty() || error) notify(L"Could not open the data folder."); else openPath(local_);
        }, Style::normal, !local_.empty(), Glyph::folder);
        return y + 373;
    }
    const auto* gpu = device();
    if (c) {
        c->panel(margin, y, w, 321);
        c->text(L"Hardware & Driver", margin + 18, y + 12, w - 36, 36, Face::section);
        const int valueX = margin + w / 3, valueWidth = margin + w - 18 - valueX;
        const auto gpuName = gpu ? gpuLabel(*gpu) : L"Unavailable";
        const auto gpuDetails = gpu ? gpuLabel(*gpu, true).substr(gpuName.size()) : L"";
        const int gpuRow = y + 50;
        c->line(margin + 18, gpuRow, margin + w - 18, gpuRow, colors->line);
        c->text(L"Selected GPU", margin + 18, gpuRow, valueX - margin - 28, 44, Face::label);
        if (gpuDetails.empty()) {
            c->text(gpuName, valueX, gpuRow, valueWidth, 44, Face::body, colors->muted, DT_RIGHT);
        } else {
            c->text(gpuName, valueX, gpuRow + 4, valueWidth, 19, Face::body, colors->muted, DT_RIGHT);
            c->text(gpuDetails.substr(3), valueX, gpuRow + 23, valueWidth, 16, Face::secondary, colors->subtle, DT_RIGHT);
        }
        const std::vector<std::pair<std::wstring, std::wstring>> lines{
            {L"Dedicated memory", gpu && gpu->memoryMb ? number(gpu->memoryMb / 1024.0, 1) + L" GB " + gpu->memoryType : L"Unavailable"},
            {L"Windows driver", gpu && !gpu->driver.empty() ? gpu->driver : L"Unavailable"},
            {L"AMD software version", gpu && !gpu->software.empty() ? gpu->software : L"Unavailable"},
            {L"ADLX runtime", snapshot_.version.empty() ? L"Unavailable" : snapshot_.version},
            {L"System RAM", snapshot_.systemRamMb ? number(*snapshot_.systemRamMb / 1024.0, 1) + L" GB" : L"Unavailable"},
        };
        int row = gpuRow + 44;
        for (const auto& [label, value] : lines) {
            c->line(margin + 18, row, margin + w - 18, row, colors->line);
            c->text(label, margin + 18, row, valueX - margin - 28, 44, Face::label);
            c->text(value, valueX, row, valueWidth, 44, Face::body, colors->muted, DT_RIGHT);
            row += 44;
        }
        c->text(REDOVERDRIVE_NAME_W L" " REDOVERDRIVE_VERSION_W, margin, y + 341, w, 27, Face::section);
        c->text(L"Independent Windows application. Unaffiliated with AMD.", margin, y + 378, w, 22, Face::secondary, colors->muted);
    }
    return y + 428;
}

} // namespace at
