#include "settings_backup.h"

#include <iomanip>
#include <sstream>

namespace at {
namespace {

constexpr std::wstring_view format = L"AT-SETTINGS-1";
constexpr size_t maxFields = 128;

const Display* selectedDisplay(const Snapshot& snapshot) {
    const auto display = std::ranges::find(snapshot.displays, snapshot.display, &Display::key);
    if (display == snapshot.displays.end() || !display->canConfigure()) return nullptr;
    const auto count = std::ranges::count(snapshot.displays, display->identity, &Display::identity);
    return count == 1 ? &*display : nullptr;
}

bool valid(const SettingsBackup& backup) {
    if (backup.group != Group::graphics && backup.group != Group::display) return false;
    if (backup.gpuModel.empty() || backup.gpuModel.size() > 512 || backup.gpuModel.find(L'\0') != backup.gpuModel.npos ||
        backup.displayKey.size() > 64 || backup.displayKey.find(L'\0') != backup.displayKey.npos ||
        backup.displayIdentity.size() > 4096 || backup.displayIdentity.find(L'\0') != backup.displayIdentity.npos ||
        (backup.group == Group::display) != !backup.displayKey.empty() ||
        (backup.group == Group::display) != !backup.displayIdentity.empty() ||
        backup.values.empty() || backup.values.size() > maxFields) return false;
    return std::ranges::all_of(backup.values, [](const auto& entry) {
        const auto& key = entry.first;
        return !key.empty() && key.size() <= 64 &&
            key.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789-") == key.npos;
    });
}

bool canBackUp(const Field& field, Group group) {
    return field.group == group && !field.readOnly && !field.systemWide && field.value && field.accepts(*field.value);
}

} // namespace

std::optional<SettingsBackup> captureSettings(const Snapshot& snapshot, Group group) {
    const auto* screen = group == Group::display ? selectedDisplay(snapshot) : nullptr;
    if (group == Group::display && !screen) return {};
    const auto device = std::ranges::find(snapshot.devices, screen ? screen->gpu : snapshot.gpu, &Device::key);
    if (device == snapshot.devices.end()) return {};

    SettingsBackup backup{group, device->modelKey, screen ? screen->key : L"", screen ? screen->identity : L""};
    for (const auto& field : snapshot.fields) {
        if (!canBackUp(field, group)) continue;
        if (field.needsParent(*field.value)) {
            const auto parent = std::ranges::find(snapshot.fields, field.dependency.parent, &Field::key);
            if (parent == snapshot.fields.end() || !field.dependency.allows(parent->value)) continue;
        }
        backup.values.emplace(field.key, *field.value);
    }
    return valid(backup) ? std::optional(std::move(backup)) : std::nullopt;
}

std::wstring serializeSettingsBackup(const SettingsBackup& backup) {
    if (!valid(backup)) return {};
    std::wostringstream output;
    output << format << L'\n' << (backup.group == Group::display ? L"display" : L"graphics") << L' ' <<
        std::quoted(backup.gpuModel) << L' ' << std::quoted(backup.displayKey) << L' ' <<
        std::quoted(backup.displayIdentity) << L' ' << backup.values.size() << L'\n';
    for (const auto& [key, value] : backup.values) output << key << L' ' << value << L'\n';
    return output.str();
}

std::optional<SettingsBackup> parseSettingsBackup(std::wstring_view text) {
    if (text.empty() || text.size() > 32768 || text.find(L'\0') != text.npos) return {};
    std::wistringstream input{std::wstring(text)};
    std::wstring header, group;
    SettingsBackup backup;
    size_t count{};
    if (!(input >> header >> group >> std::quoted(backup.gpuModel) >> std::quoted(backup.displayKey) >>
          std::quoted(backup.displayIdentity) >> count) ||
        header != format || (group != L"graphics" && group != L"display") || count == 0 || count > maxFields) return {};
    backup.group = group == L"display" ? Group::display : Group::graphics;
    for (size_t i = 0; i < count; ++i) {
        std::wstring key;
        int value{};
        if (!(input >> key >> value) || !backup.values.emplace(key, value).second) return {};
    }
    input >> std::ws;
    if (!input.eof() || !valid(backup)) return {};
    return backup;
}

SettingsRestorePreview previewSettingsRestore(const Snapshot& snapshot, Group group, const SettingsBackup& backup) {
    SettingsRestorePreview preview;
    if (!valid(backup) || group != backup.group) {
        preview.error = L"Choose a valid backup for this settings page.";
        return preview;
    }
    const auto* screen = group == Group::display ? selectedDisplay(snapshot) : nullptr;
    if (group == Group::display && (!screen || screen->key != backup.displayKey || screen->identity != backup.displayIdentity)) {
        preview.error = L"Select the display this backup was created for.";
        return preview;
    }
    const auto device = std::ranges::find(snapshot.devices, screen ? screen->gpu : snapshot.gpu, &Device::key);
    if (device == snapshot.devices.end() || device->modelKey != backup.gpuModel) {
        preview.error = L"Select a GPU matching this backup.";
        return preview;
    }
    for (const auto& [key, value] : backup.values) {
        const auto field = std::ranges::find(snapshot.fields, key, &Field::key);
        if (field != snapshot.fields.end() && field->group == group && !field->readOnly && !field->systemWide &&
            !field->value && field->readAfterParentChange && !field->dependency.parent.empty()) {
            const auto parent = std::ranges::find(snapshot.fields, field->dependency.parent, &Field::key);
            const auto wanted = backup.values.find(field->dependency.parent);
            if (parent != snapshot.fields.end() && canBackUp(*parent, group) &&
                !field->dependency.allows(parent->value) && wanted != backup.values.end() &&
                parent->accepts(wanted->second) && field->dependency.allows(wanted->second)) {
                // A fresh read after enabling the parent is required to obtain a safe baseline.
                ++preview.deferred;
                continue;
            }
        }
        if (field == snapshot.fields.end() || !canBackUp(*field, group) || !field->accepts(value)) {
            ++preview.unavailable;
            continue;
        }
        if (field->needsParent(value)) {
            const auto parent = std::ranges::find(snapshot.fields, field->dependency.parent, &Field::key);
            if (parent == snapshot.fields.end() || !parent->value) {
                ++preview.unavailable;
                continue;
            }
            const auto wanted = backup.values.find(parent->key);
            const int effective = wanted != backup.values.end() && canBackUp(*parent, group) && parent->accepts(wanted->second)
                ? wanted->second : *parent->value;
            if (!field->dependency.allows(effective)) {
                ++preview.inactive;
                continue;
            }
        }
        if (field->value != value) preview.draft.emplace(L"value/" + key, std::to_wstring(value));
    }
    return preview;
}

} // namespace at
