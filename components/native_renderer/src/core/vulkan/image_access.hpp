#pragma once

#include <vulkan/vulkan.h>
#include <stdexcept>

namespace vk {
struct ImageAccess {
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 access = VK_ACCESS_2_NONE;
};

// The acquire semaphore wait and the first layout transition must form one
// execution dependency, including when the old contents are discarded.
inline constexpr VkPipelineStageFlags swapchainTransferWaitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
inline ImageAccess acquiredSwapchainAccess(VkImageLayout layout) {
    return {layout, VkPipelineStageFlags2(swapchainTransferWaitStage), VK_ACCESS_2_NONE};
}

inline ImageAccess externalComputeAccess(VkImageLayout layout) {
    if (layout != VK_IMAGE_LAYOUT_GENERAL && layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        throw std::invalid_argument("External compute resource has no restored layout contract");
    // An external evaluator can restore an input layout after sampling it. That
    // layout transition is a write even when the public input is read-only.
    return {layout, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
}

// Used only when the image has not yet passed through the command recorder.
// Once recorded, dependencies use the actual preceding consumer, not this layout envelope.
inline ImageAccess layoutAccess(VkImageLayout layout,
                                VkPipelineStageFlags2 shaders = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                                                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                                                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT) {
    switch (layout) {
        case VK_IMAGE_LAYOUT_UNDEFINED: return {layout, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE};
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
            return {layout, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT};
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
            return {layout, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT};
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            return {layout, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT};
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL:
            return {layout, VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
        case VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL:
            return {layout,
                    shaders | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return {layout, shaders, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
        case VK_IMAGE_LAYOUT_GENERAL:
            return {layout, shaders | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT |
                        VK_ACCESS_2_TRANSFER_WRITE_BIT};
        default: throw std::invalid_argument("Unregistered image layout synchronization contract");
    }
}
} // namespace vk
