#include "core/vulkan/staging_ring_ranges.hpp"

#include <iostream>
#include <random>
#include <vector>

namespace {
void require(bool condition) {
    if (!condition) throw std::runtime_error("Staging ring ownership regression");
}
} // namespace
int main() {
    try {
        vk::StagingRingRanges ring(1024, 64);
        require(!ring.allocate(0) && !ring.allocate(1025));
        const auto first = *ring.allocate(512), second = *ring.allocate(256);
        require(first.offset == 0 && second.offset == 512);
        ring.release(first.id);
        const auto wrapped = *ring.allocate(512);
        require(wrapped.offset == 0);
        require(!ring.allocate(1));
        // Completing a later GPU submission cannot retire an older referenced source.
        ring.release(wrapped.id);
        require(!ring.allocate(257));
        ring.release(second.id);
        const auto full = *ring.allocate(1024);
        require(full.offset == 0);
        ring.release(full.id);
        bool duplicateRejected = false;
        try {
            ring.release(full.id);
        } catch (const std::logic_error &) { duplicateRejected = true; }
        require(duplicateRejected);

        std::mt19937 random(0x521a);
        std::vector<vk::StagingRingRanges::Range> live;
        for (int turn = 0; turn < 50000; ++turn) {
            if (!live.empty() && random() % 3 == 0) {
                const auto index = random() % live.size();
                ring.release(live[index].id);
                live.erase(live.begin() + index);
            } else if (const auto next = ring.allocate(1 + random() % 700)) {
                require(next->offset % 64 == 0 && next->offset + next->bytes <= 1024);
                for (const auto &held : live)
                    require(next->id != held.id &&
                            (next->offset + next->bytes <= held.offset || held.offset + held.bytes <= next->offset));
                live.push_back(*next);
            }
        }
        for (const auto &held : live) ring.release(held.id);
        require(bool(ring.allocate(1024)));
        std::cout << "Wrap, exhaustion, cancellation, out-of-order retirement and 50000 ownership transitions passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
