#pragma once

#include "model.h"

namespace at {

struct SettingsBackup {
    Group group{};
    std::wstring gpuModel, displayKey, displayIdentity;
    std::map<std::wstring, int> values;
    bool operator==(const SettingsBackup&) const = default;
};

struct SettingsRestorePreview {
    std::map<std::wstring, std::wstring> draft;
    size_t inactive{}, unavailable{}, deferred{};
    std::wstring error;
};

std::optional<SettingsBackup> captureSettings(const Snapshot& snapshot, Group group);
std::wstring serializeSettingsBackup(const SettingsBackup& backup);
std::optional<SettingsBackup> parseSettingsBackup(std::wstring_view text);
SettingsRestorePreview previewSettingsRestore(const Snapshot& snapshot, Group group, const SettingsBackup& backup);

} // namespace at
