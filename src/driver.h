#pragma once

#include "model.h"
#include <filesystem>
#include <functional>
#include <memory>

namespace at {

class Driver {
public:
    explicit Driver(bool disabled = false, std::filesystem::path data = {}, std::function<void()> settingsChanged = {});
    ~Driver();
    Driver(const Driver&) = delete;
    Driver& operator=(const Driver&) = delete;

    Snapshot refresh(const std::wstring& gpu, const std::wstring& display, bool reconnect = false,
                     const std::wstring& preferredInstance = {});
    void setTelemetryTracking(bool enabled);
    Metrics sample(const std::wstring& gpu);
    Operation apply(const Edits& edits);
    Operation resetShaderCache(const std::wstring& gpu, const std::wstring& display);
    Operation setPreset(const Snapshot& expected, int preset);
    Operation startAutoTuning(const Snapshot& expected, AutoTuningMode mode);
    Operation restoreAutoTuning(const Snapshot& expected, const Snapshot& factory);
    Operation createCustomResolution(const Snapshot& expected, int width, int height, int refresh);
    Operation deleteCustomResolution(const Snapshot& expected, const CustomResolution& mode);
    Operation setDisplayGamma(const Snapshot& expected, int exponentMilli);
    Operation restoreDisplayGamma(const Snapshot& expected, const DisplayGamma& original);
    Operation previewPixelFormat(const Snapshot& expected, int format, const std::function<bool()>& confirm);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace at
