#include "core/vulkan/staging_ring.hpp"
#include "core/vulkan/vma.hpp"
#include "core/failure_state.hpp"

#include <unordered_map>
#include <iterator>
#include <utility>

namespace {
struct RecordedUploads {
    VkDevice device;
    std::vector<std::shared_ptr<void>> owners;
};
std::mutex uploadsMutex;
std::unordered_map<VkCommandBuffer, RecordedUploads> uploads;

void createStaging(
    VmaAllocator allocator, uint64_t bytes, bool readback, VkBuffer &buffer, VmaAllocation &allocation, void *&mapped) {
    const VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                  .size = bytes,
                                  .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo memory{};
    memory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    memory.flags =
        VMA_ALLOCATION_CREATE_MAPPED_BIT | (readback ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT :
                                                       VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    VmaAllocationInfo result{};
    const auto status = vmaCreateBuffer(allocator, &info, &memory, &buffer, &allocation, &result);
    if (status != VK_SUCCESS)
        mcvr::failure::raise(mcvr::failure::Kind::runtime, status, "allocate staging ring/overflow");
    mapped = result.pMappedData;
}
} // namespace

vk::StagingRing::StagingRing(VmaAllocator allocator, VkDevice device, uint64_t alignment)
    : allocator_(allocator), device_(device), ranges_(capacity, alignment) {
    createStaging(allocator_, capacity, false, buffer_, allocation_, mapped_);
}
vk::StagingRing::~StagingRing() {
    vmaDestroyBuffer(allocator_, buffer_, allocation_);
}
std::optional<vk::StagingRingRanges::Range> vk::StagingRing::allocate(uint64_t bytes) {
    std::lock_guard lock(mutex_);
    return ranges_.allocate(bytes);
}
void vk::StagingRing::release(uint64_t id) {
    std::lock_guard lock(mutex_);
    ranges_.release(id);
}

vk::StagingLease::StagingLease(std::shared_ptr<VMA> owner,
                               std::shared_ptr<StagingRing> ring,
                               StagingRingRanges::Range range)
    : owner_(std::move(owner)),
      ring_(std::move(ring)),
      range_(range),
      device_(ring_->device_),
      buffer_(ring_->buffer()),
      allocation_(ring_->allocation()),
      mapped_(ring_->mappedPtr(range.offset)) {}
vk::StagingLease::StagingLease(std::shared_ptr<VMA> owner, VkDevice device, uint64_t bytes, bool readback)
    : owner_(std::move(owner)), range_{0, 0, bytes}, device_(device) {
    createStaging(owner_->allocator(), bytes, readback, buffer_, allocation_, mapped_);
}
vk::StagingLease::~StagingLease() {
    if (ring_) {
        ring_->release(range_.id);
    } else {
        vmaDestroyBuffer(owner_->allocator(), buffer_, allocation_);
    }
}
void vk::StagingLease::flush(uint64_t bytes, uint64_t offset) {
    if (offset > size() || bytes > size() - offset) throw std::out_of_range("Staging flush range");
    const auto result = vmaFlushAllocation(owner_->allocator(), allocation_, range_.offset + offset, bytes);
    if (result != VK_SUCCESS) mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "flush staging source");
}
void vk::StagingLease::invalidate(uint64_t bytes, uint64_t offset) {
    if (offset > size() || bytes > size() - offset) throw std::out_of_range("Staging invalidate range");
    const auto result = vmaInvalidateAllocation(owner_->allocator(), allocation_, range_.offset + offset, bytes);
    if (result != VK_SUCCESS)
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "invalidate staging destination");
}
void vk::StagingLease::record(VkCommandBuffer commands) {
    if (!commands) throw std::invalid_argument("Null upload command buffer");
    std::lock_guard lock(uploadsMutex);
    auto [it, inserted] = uploads.try_emplace(commands, RecordedUploads{device_, {}});
    if (it->second.device != device_) throw std::logic_error("Staging source belongs to a different device");
    const auto owner = shared_from_this();
    if (std::find(it->second.owners.begin(), it->second.owners.end(), owner) == it->second.owners.end())
        it->second.owners.push_back(owner);
}
std::vector<std::shared_ptr<void>> vk::recordedStagingUploads(VkDevice device, std::span<const VkSubmitInfo> submits) {
    std::vector<std::shared_ptr<void>> result;
    std::lock_guard lock(uploadsMutex);
    // Recording keeps its own ownership until a successful submission, including allocation failure.
    size_t count = 0;
    for (const auto &submit : submits)
        for (uint32_t i = 0; i < submit.commandBufferCount; ++i)
            if (auto it = uploads.find(submit.pCommandBuffers[i]); it != uploads.end()) {
                if (it->second.device != device) throw std::logic_error("Submission/staging device mismatch");
                count += it->second.owners.size();
            }
    result.reserve(count);
    for (const auto &submit : submits)
        for (uint32_t i = 0; i < submit.commandBufferCount; ++i)
            if (auto it = uploads.find(submit.pCommandBuffers[i]); it != uploads.end()) {
                std::copy(it->second.owners.begin(), it->second.owners.end(), std::back_inserter(result));
            }
    return result;
}
void vk::cancelStagingUploads(VkCommandBuffer commands) {
    std::lock_guard lock(uploadsMutex);
    uploads.erase(commands);
}
void vk::cancelDeviceStagingUploads(VkDevice device) {
    std::lock_guard lock(uploadsMutex);
    std::erase_if(uploads, [&](const auto &entry) { return entry.second.device == device; });
}
