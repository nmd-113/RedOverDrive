#pragma once

#include <ADLXDefines.h>
#include <optional>

namespace at {

// Only documented terminal results permit unloading the runtime.
class AdlxTerminationState {
public:
    bool canOpen() const { return !failure_; }
    std::optional<ADLX_RESULT> failure() const { return failure_; }

    template<class Release, class Retain>
    void finish(ADLX_RESULT result, Release release, Retain retain) {
        if (failure_) return;
        if (result == ADLX_OK || result == ADLX_ORPHAN_OBJECTS) {
            release();
        } else {
            failure_ = result;
            retain();
        }
    }

private:
    std::optional<ADLX_RESULT> failure_;
};

} // namespace at
