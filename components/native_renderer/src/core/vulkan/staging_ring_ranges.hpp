#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <stdexcept>

namespace vk {
// Allocations retire in queue order, while recording cancellation may occur in any order.
// An unsubmitted or still referenced allocation is never reclaimed by wrapping the head.
class StagingRingRanges {
  public:
    struct Range {
        uint64_t id, offset, bytes;
    };
    explicit StagingRingRanges(uint64_t capacity, uint64_t alignment) : capacity_(capacity), alignment_(alignment) {
        if (!capacity || !alignment || (alignment & (alignment - 1)) || capacity % alignment)
            throw std::invalid_argument("Invalid staging ring alignment/capacity");
    }
    std::optional<Range> allocate(uint64_t bytes) {
        if (!bytes || bytes > capacity_) return {};
        if (head_ > std::numeric_limits<uint64_t>::max() - capacity_ - alignment_)
            throw std::overflow_error("Staging ring sequence overflow");
        auto start = (head_ + alignment_ - 1) & ~(alignment_ - 1);
        if (start % capacity_ + bytes > capacity_) start += capacity_ - start % capacity_;
        const auto tail = entries_.empty() ? start : entries_.front().begin;
        if (start + bytes - tail > capacity_) return {};
        Range range{++sequence_, start % capacity_, bytes};
        entries_.push_back({range.id, start, false});
        head_ = start + bytes;
        return range;
    }
    void release(uint64_t id) {
        auto found = std::find_if(entries_.begin(), entries_.end(), [&](const auto &entry) { return entry.id == id; });
        if (found == entries_.end() || found->released) throw std::logic_error("Staging range released twice");
        found->released = true;
        while (!entries_.empty() && entries_.front().released) entries_.pop_front();
        if (entries_.empty()) head_ = 0;
    }

  private:
    struct Entry {
        uint64_t id, begin;
        bool released;
    };
    uint64_t capacity_, alignment_, head_ = 0, sequence_ = 0;
    std::deque<Entry> entries_;
};
} // namespace vk
