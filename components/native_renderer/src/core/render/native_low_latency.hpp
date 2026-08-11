#pragma once


#include <cstdlib>
#include <string_view>

namespace mcvr {


inline bool nativeLowLatencyEnabled() {
    static const bool enabled = [] {
        const char *value = std::getenv("RADIANCE_NATIVE_LOW_LATENCY");
        if (value != nullptr) return std::string_view(value) == "1";
        return false;
    }();
    return enabled;
}

} // namespace mcvr
