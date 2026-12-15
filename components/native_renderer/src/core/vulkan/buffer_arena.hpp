#pragma once

#include "core/vulkan/buffer.hpp"
#include "core/vulkan/buffer_slice.hpp"

#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace vk {

// A slice owns its range through the same shared_ptr copies that retain the
// buffer across publication, build completion and frames in flight.
template <class Storage>
class BufferArena {
  public:
    using Slice = BufferSlice<Storage>;

    BufferArena(std::shared_ptr<VMA> vma,
                std::shared_ptr<Device> device,
                VkBufferUsageFlags usage,
                VkDeviceSize alignment,
                VkDeviceSize initialPageBytes,
                VkDeviceSize maximumPageBytes = 0)
        : vma_(std::move(vma)),
          device_(std::move(device)),
          usage_(usage),
          alignment_(alignment),
          initialPageBytes_(initialPageBytes),
          maximumPageBytes_(std::max(initialPageBytes, maximumPageBytes)),
          nextPageBytes_(initialPageBytes) {}

    Slice allocate(VkDeviceSize bytes) {
        if (bytes == 0 || bytes > maximumPageBytes_ / 2)
            return {createStorage(std::max(bytes, alignment_)), 0, std::max(bytes, alignment_)};

        std::lock_guard lock(mutex_);
        std::erase_if(pages_, [](const auto &page) { return page.expired(); });
        for (const auto &unused : pages_) {
            auto page = unused.lock();
            if (!page) continue;
            if (auto slice = tryAllocate(page, bytes); slice.buffer) return slice;
        }
        if (pages_.empty()) nextPageBytes_ = initialPageBytes_;
        const auto pageBytes = std::max(nextPageBytes_, 2 * bytes);
        auto page = std::make_shared<Page>(createStorage(pageBytes), pageBytes);
        auto slice = tryAllocate(page, bytes);
        if (!slice.buffer) throw std::runtime_error("New arena page cannot satisfy an aligned slice");
        pages_.push_back(page);
        nextPageBytes_ = pageBytes + std::min(pageBytes, maximumPageBytes_ - pageBytes);
        return slice;
    }

  private:
    struct Page {
        Page(std::shared_ptr<Storage> storage, VkDeviceSize bytes) : storage(std::move(storage)) {
            VmaVirtualBlockCreateInfo info{};
            info.size = bytes;
            if (vmaCreateVirtualBlock(&info, &ranges) != VK_SUCCESS) {
                throw std::runtime_error("Cannot create a virtual block for a geometry arena");
            }
        }
        ~Page() {
            vmaDestroyVirtualBlock(ranges);
        }

        std::shared_ptr<Storage> storage;
        VmaVirtualBlock ranges = nullptr;
        std::mutex mutex;
    };

    struct Lease {
        explicit Lease(const std::shared_ptr<Page> &page) : page(page) {}
        ~Lease() {
            if (allocation == nullptr) return;
            std::lock_guard lock(page->mutex);
            vmaVirtualFree(page->ranges, allocation);
        }
        std::shared_ptr<Page> page;
        VmaVirtualAllocation allocation = nullptr;
    };

    Slice tryAllocate(const std::shared_ptr<Page> &page, VkDeviceSize bytes) const {
        auto lease = std::make_shared<Lease>(page);
        VmaVirtualAllocationCreateInfo info{};
        info.size = bytes;
        info.alignment = alignment_;
        VkDeviceSize offset = 0;
        std::lock_guard lock(page->mutex);
        const auto status = vmaVirtualAllocate(page->ranges, &info, &lease->allocation, &offset);
        if (status == VK_ERROR_OUT_OF_DEVICE_MEMORY) return {};
        if (status != VK_SUCCESS) throw std::runtime_error("Cannot allocate a geometry arena slice");
        const auto identity = lease.get();
        return {std::shared_ptr<Storage>(std::move(lease), page->storage.get()), offset, bytes, identity};
    }

    std::shared_ptr<Storage> createStorage(VkDeviceSize bytes) const {
        if constexpr (std::is_same_v<Storage, HostVisibleBuffer>) {
            return HostVisibleBuffer::create(vma_, device_, bytes, usage_, alignment_);
        } else {
            return DeviceLocalBuffer::create(vma_, device_, false, bytes, usage_, 0, VMA_MEMORY_USAGE_GPU_ONLY,
                                             alignment_);
        }
    }

    std::shared_ptr<VMA> vma_;
    std::shared_ptr<Device> device_;
    VkBufferUsageFlags usage_;
    VkDeviceSize alignment_;
    const VkDeviceSize initialPageBytes_, maximumPageBytes_;
    VkDeviceSize nextPageBytes_;
    std::mutex mutex_;
    std::vector<std::weak_ptr<Page>> pages_;
};

class DeviceBufferArena : public BufferArena<DeviceLocalBuffer> {
  public:
    using BufferArena<DeviceLocalBuffer>::BufferArena;
};

} // namespace vk
