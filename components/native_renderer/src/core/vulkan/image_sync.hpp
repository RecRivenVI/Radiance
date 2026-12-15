#pragma once

#include "core/vulkan/command.hpp"
#include "core/vulkan/image.hpp"

namespace vk {
inline void recordImageBarrier(VkCommandBuffer commands, const CommandBuffer::ImageMemoryBarrier &source) {
    const VkImageMemoryBarrier2 image{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                      .srcStageMask = source.srcStageMask,
                                      .srcAccessMask = source.srcAccessMask,
                                      .dstStageMask = source.dstStageMask,
                                      .dstAccessMask = source.dstAccessMask,
                                      .oldLayout = source.oldLayout,
                                      .newLayout = source.newLayout,
                                      .srcQueueFamilyIndex = source.srcQueueFamilyIndex,
                                      .dstQueueFamilyIndex = source.dstQueueFamilyIndex,
                                      .image = source.image->vkImage(),
                                      .subresourceRange = source.subresourceRange};
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &image};
    vkCmdPipelineBarrier2(commands, &dependency);
    source.image->noteAccess({source.newLayout, source.dstStageMask, source.dstAccessMask});
}
template <class ImageType>
CommandBuffer::ImageMemoryBarrier imageBarrierFrom(const std::shared_ptr<ImageType> &image,
                                                   VkImageLayout before,
                                                   VkImageLayout next,
                                                   VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_NONE,
                                                   VkAccessFlags2 access = VK_ACCESS_2_NONE,
                                                   VkImageSubresourceRange range = wholeColorSubresourceRange) {
    const auto previous =
        image->lastAccess().layout == before ? image->lastAccess() : layoutAccess(before, image->shaderStages());
    auto destination = layoutAccess(next, image->shaderStages());
    if (stages != VK_PIPELINE_STAGE_2_NONE) destination = {next, stages, access};
    return {.srcStageMask = previous.stages,
            .srcAccessMask = previous.access,
            .dstStageMask = destination.stages,
            .dstAccessMask = destination.access,
            .oldLayout = before,
            .newLayout = next,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange = range};
}
template <class ImageType>
CommandBuffer::ImageMemoryBarrier imageBarrier(const std::shared_ptr<ImageType> &image,
                                               VkImageLayout next,
                                               VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_NONE,
                                               VkAccessFlags2 access = VK_ACCESS_2_NONE,
                                               VkImageSubresourceRange range = wholeColorSubresourceRange) {
    return imageBarrierFrom(image, image->imageLayout(), next, stages, access, range);
}
} // namespace vk
