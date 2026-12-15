#pragma once

#include <cstddef>
#include <cstring>
#include <span>
#include <stdexcept>

namespace vk {
inline void readMappedBuffer(void *destination, std::span<const std::byte> mapped, size_t bytes, size_t offset) {
    if (offset > mapped.size() || bytes > mapped.size() - offset)
        throw std::out_of_range("Mapped buffer read exceeds its allocation");
    if (bytes) std::memcpy(destination, mapped.data() + offset, bytes);
}
} // namespace vk
