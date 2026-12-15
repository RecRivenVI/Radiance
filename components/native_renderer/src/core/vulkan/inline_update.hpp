#pragma once
#include <vulkan/vulkan.h>
#include <span>
#include <cstdint>
#include <stdexcept>

namespace vk {
// Small pass constants are copied into the command stream, not a shared mapped
// staging allocation which another view/frame could overwrite before submission.
inline void recordInlineUpdate(VkCommandBuffer commands,
                               VkBuffer buffer,
                               std::span<const uint32_t> words,
                               VkPipelineStageFlags2 consumers,
                               VkAccessFlags2 consumerAccess) {
    if (!commands || !buffer || !consumers || !consumerAccess || words.empty() || words.size_bytes() > 65536)
        throw std::invalid_argument("Invalid inline buffer update");
    VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    barrier.srcStageMask = consumers | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.srcAccessMask = consumerAccess | VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = buffer;
    barrier.size = VK_WHOLE_SIZE;
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &barrier};
    vkCmdPipelineBarrier2(commands, &dependency);
    vkCmdUpdateBuffer(commands, buffer, 0, words.size_bytes(), words.data());
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = consumers;
    barrier.dstAccessMask = consumerAccess;
    vkCmdPipelineBarrier2(commands, &dependency);
}
} // namespace vk
