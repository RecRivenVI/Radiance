#include "core/vulkan/paired_sbt.hpp"
#include <array>
#include <iostream>
#include <random>
#include <vector>

static size_t checks = 0;
static void require(bool condition) {
    ++checks;
    if (!condition) throw std::runtime_error("Static paired SBT contract failed");
}
template <class E, class F>
static void rejects(F action) {
    bool rejected = false;
    try {
        action();
    } catch (const E &) { rejected = true; }
    require(rejected);
}
int main() {
    std::mt19937 random(0x534254);
    for (size_t trial = 0; trial < 500; ++trial) {
        const uint32_t handle = 1 + random() % 64;
        const uint32_t stride = handle + random() % 64;
        const uint32_t base = 1 + random() % 8;
        const uint32_t groups = 1 + random() % 16;
        std::vector<uint8_t> handles((base + groups) * handle);
        for (auto &byte : handles) byte = uint8_t(random());
        std::vector<uint32_t> records(2 * groups);
        for (uint32_t group = 0; group < groups; ++group) {
            records[2 * group] = 0;
            records[2 * group + 1] = group;
        }
        std::vector<uint8_t> table(records.size() * stride, 0xcd);
        vk::packSbtHandles(table, records, handles, handle, stride, base);
        for (size_t row = 0; row < records.size(); ++row)
            for (uint32_t byte = 0; byte < stride; ++byte)
                require(table[row * stride + byte] ==
                        (byte < handle ? handles[(base + records[row]) * handle + byte] : 0));
        const auto original = table;
        records.back() = groups;
        rejects<std::out_of_range>([&] { vk::packSbtHandles(table, records, handles, handle, stride, base); });
        require(table == original); // Validate every index before touching the immutable table.
    }
    std::array<uint8_t, 8> target{}, handles{};
    std::array<uint32_t, 2> records{0, 1};
    rejects<std::invalid_argument>([&] { vk::packSbtHandles(target, records, handles, 0, 4, 0); });
    rejects<std::invalid_argument>([&] { vk::packSbtHandles(target, records, handles, 4, 3, 0); });
    rejects<std::invalid_argument>([&] { vk::packSbtHandles(target, records, handles, 3, 4, 0); });
    rejects<std::invalid_argument>([&] { vk::packSbtHandles(std::span(target).first(7), records, handles, 4, 4, 0); });
    rejects<std::out_of_range>([&] { vk::packSbtHandles(target, records, handles, 4, 4, 2); });
    std::cout << "PASS: " << checks << " immutable paired SBT packing checks\n";
}
