#pragma once

#include <vulkan/vulkan_core.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mcvr::render {

// Transient numeric overlay IDs recur each frame. Capacity alone is insufficient:
// a slot previously used for vertices may now be bound as an index buffer.
template <typename Buffer, typename Create, typename Retain>
bool ensureOverlayBuffer(std::shared_ptr<Buffer> &slot,
                         size_t requestedSize,
                         VkBufferUsageFlags requiredUsage,
                         size_t baseCapacity,
                         Create &&create,
                         Retain &&retain) {
    size_t capacity = slot ? slot->size() : baseCapacity;
    if (capacity == 0) capacity = 1;
    while (capacity < requestedSize) {
        if (capacity > std::numeric_limits<size_t>::max() / 2)
            throw std::overflow_error("Overlay buffer capacity overflow");
        capacity *= 2;
    }
    const VkBufferUsageFlags existingUsage = slot ? slot->usageFlags() : 0;
    if (slot && capacity == slot->size() && (existingUsage & requiredUsage) == requiredUsage) return false;
    // Retain legal prior usage bits so a slot that alternates roles does not
    // reallocate every frame. The constructor still adds transfer usage.
    auto replacement = create(capacity, existingUsage | requiredUsage);
    if (slot) retain(slot); // old in-flight commands may still reference it
    slot = std::move(replacement);
    return true;
}

// A readback can submit several prefixes of the same frame. IDs and device storage
// survive a flush. Only uploads staged since the preceding submit belong to it.
template <typename Buffer>
class OverlayBuffers {
    struct Slot {
        std::shared_ptr<Buffer> buffer;
        uint32_t size = 0;
        bool staged = false;
    };

    std::vector<Slot> slots_;
    std::vector<uint32_t> pending_;
    uint32_t count_ = 0;

    Slot &at(uint32_t id) {
        if (id >= count_) throw std::out_of_range("Overlay buffer id is not allocated");
        return slots_[id];
    }

  public:
    void begin() {
        pending_.clear();
        count_ = 0;
    }

    uint32_t allocate() {
        if (count_ >= 0x40000000u) throw std::overflow_error("Overlay buffer names exhausted");
        if (count_ == slots_.size()) slots_.emplace_back();
        auto &entry = slots_[count_];
        entry.size = 0;
        entry.staged = false;
        return count_++;
    }

    std::shared_ptr<Buffer> &initialize(uint32_t id, uint32_t size) {
        auto &entry = at(id);
        if (entry.staged) throw std::logic_error("Cannot redefine an overlay buffer pending submission");
        entry.size = size;
        return entry.buffer;
    }

    const std::shared_ptr<Buffer> &buffer(uint32_t id) {
        return at(id).buffer;
    }

    void stage(uint32_t id, uint8_t *data) {
        auto &entry = at(id);
        if (!entry.size) return;
        if (!entry.buffer) throw std::logic_error("Missing overlay storage");
        entry.buffer->uploadToStagingBuffer(data, entry.size, 0);
        if (!entry.staged) pending_.push_back(id);
        entry.staged = true;
    }

    const std::vector<uint32_t> &pending() const {
        return pending_;
    }

    template <typename Record>
    void submit(Record &&record) {
        for (const auto id : pending_) {
            auto &entry = slots_[id];
            record(entry.buffer, entry.size);
            entry.staged = false;
        }
        pending_.clear();
    }
};

} // namespace mcvr::render
