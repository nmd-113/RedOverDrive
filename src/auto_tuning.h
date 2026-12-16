#pragma once

#include "model.h"

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace at {

inline bool atFactoryTuning(const Snapshot& snapshot) {
    return snapshot.factory == true && snapshot.presetModeKnown && !snapshot.currentPreset &&
        snapshot.automaticMode == 0;
}

inline bool canStartAutoTuning(const Snapshot& snapshot, size_t index) {
    return index < autoTuningModes.size() && snapshot.autoTuningSupport[index] == true &&
        !snapshot.gpu.empty() && atFactoryTuning(snapshot) && snapshot.tuningReadbackReady &&
        !snapshot.autoTuningPending;
}

inline bool differentTuningGpu(const Snapshot& running, const Snapshot& selected) {
    if (running.gpu.empty() || selected.gpu.empty() || running.gpu == selected.gpu) return false;
    const auto source = std::ranges::find(running.devices, running.gpu, &Device::key);
    const auto target = std::ranges::find(selected.devices, selected.gpu, &Device::key);
    if (source == running.devices.end() || target == selected.devices.end()) return false;
    constexpr std::wstring_view instancePrefix = L"instance:";
    return source->recoveryKey.starts_with(instancePrefix) && target->recoveryKey.starts_with(instancePrefix) &&
        source->recoveryKey != target->recoveryKey;
}

inline bool sameTuningState(const Snapshot& a, const Snapshot& b) {
    if (a.gpu.empty() || a.gpu != b.gpu || a.factory != b.factory || a.presetModeKnown != b.presetModeKnown ||
        a.currentPreset != b.currentPreset || a.automaticMode != b.automaticMode || a.curve != b.curve ||
        a.fanSpeed != b.fanSpeed || a.fanTemperature != b.fanTemperature) return false;
    const auto isTuning = [](const Field& field) { return tuning(field.group); };
    if (std::ranges::count_if(a.fields, isTuning) != std::ranges::count_if(b.fields, isTuning)) return false;
    for (const auto& field : a.fields) if (isTuning(field)) {
        const auto other = std::ranges::find(b.fields, field.key, &Field::key);
        if (other == b.fields.end() || *other != field) return false;
    }
    return true;
}

using AutoTuningFlags = std::array<bool, autoTuningModes.size()>;

inline bool autoTuningModeVerified(const Snapshot& before, const Snapshot& after, size_t index,
                                   const std::optional<AutoTuningFlags>& completion) {
    return index < autoTuningModes.size() && completion && (*completion)[index] &&
        std::ranges::count(*completion, true) == 1 && !before.gpu.empty() && after.gpu == before.gpu &&
        after.presetModeKnown && !after.currentPreset && after.automaticMode == static_cast<int>(autoTuningModes[index]);
}

inline bool autoTuningReadbackAvailable(const Snapshot& before, const Snapshot& after) {
    for (const auto& field : before.fields) if (tuning(field.group) && field.value) {
        const auto other = std::ranges::find(after.fields, field.key, &Field::key);
        if (other == after.fields.end() || !other->value) return false;
    }
    return before.curve.empty() || after.curve.size() == before.curve.size();
}

class AutoTuningCompletion {
public:
    void record(AutoTuningFlags flags) {
        {
            std::scoped_lock lock(mutex_);
            if (flags_) return;
            flags_ = flags;
        }
        changed_.notify_all();
    }

    std::optional<AutoTuningFlags> waitFor(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, timeout, [&] { return flags_.has_value(); });
        return flags_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<AutoTuningFlags> flags_;
};

} // namespace at
