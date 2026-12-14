#pragma once

#include "model.h"
#include <filesystem>
#include <memory>

namespace at {

class Driver {
public:
    explicit Driver(bool disabled = false, std::filesystem::path data = {});
    ~Driver();
    Driver(const Driver&) = delete;
    Driver& operator=(const Driver&) = delete;

    Snapshot refresh(const std::wstring& gpu, const std::wstring& display, bool reconnect = false);
    Metrics sample(const std::wstring& gpu);
    Operation apply(const Edits& edits);
    Operation setPreset(const Snapshot& expected, int preset);
    Operation createCustomResolution(const Snapshot& expected, int width, int height, int refresh);
    Operation deleteCustomResolution(const Snapshot& expected, const CustomResolution& mode);
    Operation setDisplayGamma(const Snapshot& expected, int exponentMilli);
    Operation restoreDisplayGamma(const Snapshot& expected, const DisplayGamma& original);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace at
