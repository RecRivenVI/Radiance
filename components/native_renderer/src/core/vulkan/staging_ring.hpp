#pragma once

#include "core/all_extern.hpp"
#include "core/core_export.hpp"
#include "core/vulkan/staging_ring_ranges.hpp"

#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace vk {
class VMA;
class StagingLease;

class StagingQueueScope {
    inline static thread_local bool secondary_ = false;
    bool previous_;

  public:
    explicit StagingQueueScope(bool secondary) : previous_(std::exchange(secondary_, secondary)) {}
    ~StagingQueueScope() {
        secondary_ = previous_;
    }
    StagingQueueScope(const StagingQueueScope &) = delete;
    StagingQueueScope &operator=(const StagingQueueScope &) = delete;
    static bool secondary() {
        return secondary_;
    }
};

class StagingRing {
    friend class StagingLease;
    VmaAllocator allocator_;
    VkDevice device_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VmaAllocation allocation_ = VK_NULL_HANDLE;
    void *mapped_ = nullptr;
    std::mutex mutex_;
    StagingRingRanges ranges_;

  public:
    static constexpr uint64_t capacity = 32ull * 1024 * 1024;
    MCVR_CORE_API StagingRing(VmaAllocator allocator, VkDevice device, uint64_t alignment);
    MCVR_CORE_API ~StagingRing();
    MCVR_CORE_API std::optional<StagingRingRanges::Range> allocate(uint64_t bytes);
    MCVR_CORE_API void release(uint64_t id);
    VkBuffer buffer() const {
        return buffer_;
    }
    VmaAllocation allocation() const {
        return allocation_;
    }
    void *mappedPtr(uint64_t offset = 0) const {
        if (offset > capacity) throw std::out_of_range("Staging ring mapping offset");
        return static_cast<std::byte *>(mapped_) + offset;
    }
};

class StagingLease : public std::enable_shared_from_this<StagingLease> {
    // The pool owns no leases or VMA reference, so queue retention cannot form a cycle.
    std::shared_ptr<VMA> owner_;
    std::shared_ptr<StagingRing> ring_;
    StagingRingRanges::Range range_{};
    VkDevice device_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VmaAllocation allocation_ = VK_NULL_HANDLE;
    void *mapped_ = nullptr;

  public:
    StagingLease(std::shared_ptr<VMA> owner, std::shared_ptr<StagingRing> ring, StagingRingRanges::Range range);
    StagingLease(std::shared_ptr<VMA> owner, VkDevice device, uint64_t bytes, bool readback);
    ~StagingLease();
    VkBuffer &buffer() {
        return buffer_;
    }
    void *mappedPtr() {
        return mapped_;
    }
    uint64_t offset() const {
        return range_.offset;
    }
    uint64_t size() const {
        return range_.bytes;
    }
    void flush(uint64_t bytes, uint64_t offset = 0);
    void invalidate(uint64_t bytes, uint64_t offset = 0);
    void record(VkCommandBuffer commands);
};

// A recorded command keeps source ranges until its actual queue timeline signals.
// Reset/cancellation only releases sources that have not been submitted.
std::vector<std::shared_ptr<void>> recordedStagingUploads(VkDevice device, std::span<const VkSubmitInfo> submits);
void cancelStagingUploads(VkCommandBuffer commands);
void cancelDeviceStagingUploads(VkDevice device);
} // namespace vk
