#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>

namespace mcvr::world {

inline std::atomic<uint64_t> publishedSectionBacklog{0};

inline void publishSectionBacklog(uint64_t count, uint64_t bytes) {
    constexpr uint64_t limit = std::numeric_limits<uint32_t>::max();
    const uint64_t packed = (std::min(bytes, limit) << 32) | std::min(count, limit);
    publishedSectionBacklog.store(packed, std::memory_order_relaxed);
}

inline uint64_t sectionBacklog() {
    return publishedSectionBacklog.load(std::memory_order_relaxed);
}

struct SectionRelocation {
    int64_t requested = -1;
    int64_t published = -1;

    bool pending() const {
        return requested > published;
    }

    bool publish(int64_t revision) {
        if (revision <= published) return false;
        published = revision;
        return true;
    }
};

} // namespace mcvr::world
