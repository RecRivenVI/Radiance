#pragma once

#include <cstdint>
#include <memory>

namespace vk {
// The aliasing owner retains one allocation, even when many slices share one backing buffer.
template <class Storage>
struct BufferSlice {
    std::shared_ptr<Storage> buffer;
    uint64_t offset = 0, size = 0;
    const void *allocation = nullptr;
    explicit operator bool() const {
        return bool(buffer);
    }
    Storage *operator->() const {
        return buffer.get();
    }
    Storage *get() const {
        return buffer.get();
    }
    const void *identity() const {
        return allocation ? allocation : buffer.get();
    }
};
} // namespace vk
