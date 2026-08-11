#pragma once


#include <cstdlib>
#include <string_view>
#include <vulkan/vulkan_core.h>

namespace mcvr::world {

inline VkExtent2D validationBalancedExtent(uint32_t outputWidth, uint32_t outputHeight) {
    static const bool requested = [] {
        const auto *value = std::getenv("RADIANCE_VALIDATION_BALANCED_EXTENT");
        return value && std::string_view(value) == "1";
    }();
    if (!requested) return {};

    // The comparison uses the observed DLSS-RR Balanced input extent for each
    // output size, including the SDK's rounding on the 2K height.
    if (outputWidth == 2560 && outputHeight == 1440) return {1485, 835};
    if (outputWidth == 3840 && outputHeight == 2160) return {2227, 1253};
    return {};
}

} // namespace mcvr::world
