#include "core/render/scene_spaces.hpp"

#include <atomic>
#include <iostream>
#include <thread>

namespace {
void require(bool value) {
    if (!value) throw std::runtime_error("Published spaces snapshot changed");
}
} // namespace
int main() {
    try {
        mcvr::scene::Spaces spaces;
        mcvr::scene::SpacePose parent, child;
        parent.matrix[3].x = 100;
        child.matrix[3].x = 7;
        spaces.put(1, 0, parent);
        spaces.put(2, 1, child);
        spaces.putWaterVolume(5, {2, {}, {1, 1, 1}, {1}});
        const auto first = spaces.snapshot();
        const auto version = first->version(2);
        spaces.put(1, 0, parent);
        spaces.beginFrame();
        require(spaces.snapshot() == first);
        std::atomic<bool> reading = false, failed = false;
        std::jthread reader([&] {
            reading = true;
            for (int i = 0; i < 20000; ++i) {
                if (first->at(2).matrix[3].x != 107 || first->version(2) != version) failed = true;
                size_t water = 0;
                first->forEachWaterVolume([&](const auto &volume, const auto &pose) {
                    ++water;
                    if (volume.occupancy[0] != 1 || pose[3].x != 107) failed = true;
                });
                if (water != 1) failed = true;
            }
        });
        while (!reading.load()) std::this_thread::yield();
        for (int i = 0; i < 1000; ++i) {
            parent.matrix[3].x = 101 + i;
            spaces.put(1, 0, parent);
            const auto next = spaces.snapshot();
            require(next != first && next->at(2).matrix[3].x == 108 + i);
        }
        spaces.removeWaterVolume(5);
        spaces.remove(2);
        const auto removed = spaces.snapshot();
        require(!removed->contains(2) && first->contains(2));
        require(removed->at(2).matrix[3].x == 1107);
        spaces.beginFrame();
        const auto nextFrame = spaces.snapshot();
        bool absent = false;
        try {
            nextFrame->at(2);
        } catch (const std::out_of_range &) { absent = true; }
        require(absent && removed->at(2).matrix[3].x == 1107);
        reader.join();
        require(!failed);
        std::cout
            << "Unchanged identity, detached mutations, retired poses and concurrent immutable water/pose reads passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
