#pragma once

#include <vulkan/vulkan.h>
#include <algorithm>
#include <array>
#include <span>
#include <stdexcept>
#include <vector>

namespace vk {
// Preserve caller pNext chains and binary waits/signals. The final empty batch
// signals completion of all preceding commands without replacing their contracts.
class QueueSignalBatch {
    VkSemaphore semaphore_;
    uint64_t value_;
    VkTimelineSemaphoreSubmitInfo completion_{};
    std::array<VkSubmitInfo, 8> local_{};
    std::vector<VkSubmitInfo> overflow_;
    size_t count_;

  public:
    QueueSignalBatch(std::span<const VkSubmitInfo> batches, VkSemaphore semaphore, uint64_t value)
        : semaphore_(semaphore), value_(value), count_(batches.size() + 1) {
        if (batches.empty() || !semaphore || !value) throw std::invalid_argument("Invalid queue completion signal");
        if (count_ > local_.size()) overflow_.resize(count_);
        auto *target = overflow_.empty() ? local_.data() : overflow_.data();
        std::copy(batches.begin(), batches.end(), target);
        completion_ = {.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
                       .signalSemaphoreValueCount = 1,
                       .pSignalSemaphoreValues = &value_};
        target[batches.size()] = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                  .pNext = &completion_,
                                  .signalSemaphoreCount = 1,
                                  .pSignalSemaphores = &semaphore_};
    }
    QueueSignalBatch(const QueueSignalBatch &) = delete;
    QueueSignalBatch &operator=(const QueueSignalBatch &) = delete;
    std::span<const VkSubmitInfo> submissions() const {
        return {overflow_.empty() ? local_.data() : overflow_.data(), count_};
    }
};
} // namespace vk
