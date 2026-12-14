#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace at {

struct Write {
    std::wstring name;
    std::function<int()> apply, undo;
    std::function<bool()> applied;
    std::function<std::optional<bool>()> restored;
};

struct WriteResult {
    bool applied{}, restored{}, attempted{};
    std::wstring message;
};

// Each writer normalizes the driver's success results to zero.
inline WriteResult applyWrites(const std::vector<Write>& writes, int resetNeededCode,
                               const std::function<bool()>& targetAvailable = [] { return true; },
                               const std::function<bool()>& verifySnapshot = [] { return true; },
                               const std::function<bool()>& verifyRollback = [] { return true; }) {
    if (!targetAvailable()) return {false, false, false, L"The hardware or driver settings changed before Apply."};
    for (const auto& write : writes)
        if (write.restored() != true)
            return {false, false, false, write.name + L" changed or could not be read before Apply."};
    std::wstring failure;
    for (const auto& write : writes) {
        const int result = write.apply();
        if (result != 0) {
            failure = write.name + L" was rejected by the driver (ADLX " + std::to_wstring(result) + L").";
            if (result == resetNeededCode)
                failure += L" This operation requires an explicit factory reset before retrying.";
            break;
        }
    }
    if (failure.empty()) {
        for (const auto& write : writes) {
            if (!write.applied()) {
                failure = L"The driver did not retain the requested value for " + write.name + L".";
                break;
            }
        }
    }
    if (failure.empty() && !verifySnapshot())
        failure = L"The final driver snapshot could not verify the requested changes.";
    if (failure.empty()) return {true, false, true, L"Changes applied and verified."};

    if (!targetAvailable()) return {false, false, true, failure + L" Hardware became unavailable before rollback."};
    for (auto it = writes.rbegin(); it != writes.rend(); ++it)
        if (it->undo && it->restored() == false) it->undo();
    for (const auto& write : writes)
        if (write.restored() != true) return {false, false, true, failure + L" Rollback could not be verified. Review the current driver values."};
    if (!verifyRollback()) return {false, false, true, failure + L" A fresh driver read could not verify the restored state."};
    return {false, true, true, failure + L" Previous values verified."};
}

} // namespace at
