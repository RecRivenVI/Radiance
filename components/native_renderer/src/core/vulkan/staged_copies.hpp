#pragma once
#include <vulkan/vulkan_core.h>
#include <span>
#include <vector>
#include <stdexcept>
#include <limits>
#include <algorithm>
namespace vk {
struct StagedCopies {
    std::vector<VkBufferCopy> regions;
    VkDeviceSize bytes = 0;
};
template <class Range>
StagedCopies stagedCopies(std::span<const Range> ranges, size_t stride) {
    if (!stride) throw std::invalid_argument("Zero staging element stride");
    StagedCopies result;
    result.regions.reserve(ranges.size());
    for (const auto &range : ranges) {
        if (range.end < range.start || range.end > std::numeric_limits<VkDeviceSize>::max() / stride)
            throw std::out_of_range("Staging copy range overflow");
        const VkDeviceSize bytes = (range.end - range.start) * stride;
        if (!bytes) continue;
        if (result.bytes > std::numeric_limits<VkDeviceSize>::max() - bytes)
            throw std::overflow_error("Staging source size overflow");
        result.regions.push_back({result.bytes, range.start * stride, bytes});
        result.bytes += bytes;
    }
    return result;
}
inline StagedCopies rebasedStagedCopies(std::span<const VkBufferCopy> copies,
                                        VkDeviceSize stagingOffset,
                                        VkDeviceSize stagingSize,
                                        VkDeviceSize destinationSize) {
    if (copies.size() > std::numeric_limits<uint32_t>::max() ||
        stagingOffset > std::numeric_limits<VkDeviceSize>::max() - stagingSize)
        throw std::out_of_range("Staging batch exceeds its allocation");
    StagedCopies result;
    result.regions.reserve(copies.size());
    for (auto copy : copies) {
        if (!copy.size) continue;
        if (copy.srcOffset > stagingSize || copy.size > stagingSize - copy.srcOffset ||
            copy.dstOffset > destinationSize || copy.size > destinationSize - copy.dstOffset)
            throw std::out_of_range("Staging copy exceeds its allocation");
        if (result.bytes > std::numeric_limits<VkDeviceSize>::max() - copy.size)
            throw std::overflow_error("Staging batch size overflow");
        result.bytes += copy.size;
        copy.srcOffset += stagingOffset;
        result.regions.push_back(copy);
    }
    const auto before = [](const auto &a, const auto &b) { return a.dstOffset < b.dstOffset; };
    if (!std::is_sorted(result.regions.begin(), result.regions.end(), before))
        std::sort(result.regions.begin(), result.regions.end(), before);
    for (size_t i = 1; i < result.regions.size(); ++i)
        if (result.regions[i].dstOffset < result.regions[i - 1].dstOffset + result.regions[i - 1].size)
            throw std::invalid_argument("Overlapping staging destinations");
    return result;
}
// A compact staging payload backs every region. The raw-command overload
// retains its lease in the command registry; consume the writer's reference only
// after the final region has been recorded.
template <class Buffer>
uint64_t recordStagedCopies(Buffer &buffer, VkCommandBuffer command, std::span<const VkBufferCopy> copies) {
    const uint64_t submitted = buffer.uploadToBuffer(command, copies);
    buffer.releaseStaging();
    return submitted;
}
} // namespace vk
