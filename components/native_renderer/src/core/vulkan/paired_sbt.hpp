#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
namespace vk {
// Pipeline-build-only packing. Records contain padded immutable shader handles;
// neither geometry count nor the current recording slot can change this table.
inline void packSbtHandles(std::span<uint8_t> destination,
                           std::span<const uint32_t> records,
                           std::span<const uint8_t> handles,
                           uint32_t handleBytes,
                           uint32_t stride,
                           uint32_t base) {
    if (!handleBytes || stride < handleBytes || handles.size() % handleBytes ||
        destination.size() / stride != records.size() || destination.size() % stride)
        throw std::invalid_argument("Invalid static SBT handle layout");
    const auto count = handles.size() / handleBytes;
    for (auto index : records)
        if (base >= count || index >= count - base) throw std::out_of_range("Static SBT handle index");
    std::fill(destination.begin(), destination.end(), uint8_t{0});
    for (size_t record = 0; record < records.size(); ++record)
        std::memcpy(destination.data() + record * stride,
                    handles.data() + (size_t(base) + records[record]) * handleBytes, handleBytes);
}
} // namespace vk
