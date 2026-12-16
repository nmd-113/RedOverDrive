#pragma once

#include "model.h"

#include <span>

namespace at {

struct DesktopRegion {
    std::int32_t x{}, y{};
    std::uint32_t width{}, height{};
    bool operator==(const DesktopRegion&) const = default;
};

struct AdapterLuid {
    std::uint32_t low{};
    std::int32_t high{};
    bool operator==(const AdapterLuid&) const = default;
};

struct MonitorModel {
    std::uint16_t manufacturer{}, product{};
    bool operator==(const MonitorModel&) const = default;
};

struct WindowsColorTarget {
    std::optional<DesktopRegion> desktop;
    AdapterLuid adapter;
    std::optional<MonitorModel> model;
    std::wstring devicePath;
    std::uint32_t id{};
    DisplayColorMode mode{};
    bool independent{};
};

inline const WindowsColorTarget* findDisplayColorTarget(std::span<const WindowsColorTarget> targets,
    const DesktopRegion& desktop, std::optional<AdapterLuid> adapter, std::optional<MonitorModel> model) {
    if (!desktop.width || !desktop.height) return nullptr;
    const WindowsColorTarget* match = nullptr;
    for (const auto& target : targets) {
        if (target.desktop != desktop) continue;
        // A second path at the same desktop region is ambiguous even if its identity could not be read.
        if (match) return nullptr;
        match = &target;
    }
    if (!match || !match->independent || match->devicePath.empty()) return nullptr;
    if (adapter && *adapter != match->adapter) return nullptr;
    if (model && match->model && model != match->model) return nullptr;
    if (!adapter && (!model || !match->model)) return nullptr;
    return match;
}

} // namespace at
