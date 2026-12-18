#pragma once

#include "../src/model.h"

namespace at::hardware_test {

// Plan a GPU-wide Chill range write from a fresh read of the original adapter.
// An unrelated unreadable control must not prevent restoring the range.
inline std::optional<std::vector<Change>> chillRangeChanges(const Snapshot& current, std::wstring_view gpu,
                                                            int minimum, int maximum) {
    if (gpu.empty() || current.gpu != gpu || minimum > maximum) return std::nullopt;
    const auto active = std::ranges::find(current.fields, L"chill", &Field::key);
    if (active == current.fields.end() || active->value != 1) return std::nullopt;

    const auto low = std::ranges::find(current.fields, L"chill-min", &Field::key);
    const auto high = std::ranges::find(current.fields, L"chill-max", &Field::key);
    if (low == current.fields.end() || high == current.fields.end() || !low->value || !high->value ||
        *low->value > *high->value || !low->accepts(*low->value) || !high->accepts(*high->value) ||
        !low->accepts(minimum) || !high->accepts(maximum)) return std::nullopt;

    std::vector<Change> changes;
    if (*low->value != minimum) {
        if (low->readOnly) return std::nullopt;
        changes.push_back({low->key, *low->value, minimum});
    }
    if (*high->value != maximum) {
        if (high->readOnly) return std::nullopt;
        changes.push_back({high->key, *high->value, maximum});
    }
    return changes;
}

} // namespace at::hardware_test
