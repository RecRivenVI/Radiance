#pragma once

#include <deque>
#include <functional>
#include <mutex>
#include <unordered_map>

#include "core/all_extern.hpp"

namespace vk {
class PhysicalDevice;
class Device;
class Instance;
class StagingRing;
class StagingLease;

class VMA : public SharedObject<VMA> {
  public:
    VMA(std::shared_ptr<Instance> instance,
        std::shared_ptr<PhysicalDevice> physicalDevice,
        std::shared_ptr<Device> device);
    ~VMA();

    VmaAllocator &allocator();
    VmaPool smallResourcePool(const VkImageCreateInfo &image, const VmaAllocationCreateInfo &allocation);
    VmaPool smallResourcePool(const VkBufferCreateInfo &buffer,
                              const VmaAllocationCreateInfo &allocation,
                              VkDeviceSize alignment = 0);
    std::shared_ptr<StagingLease>
    allocateStaging(uint64_t bytes, bool secondary, bool dedicated = false, bool readback = false);

  private:
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VmaVulkanFunctions vulkanFunctions_{};
    VkDevice device_ = VK_NULL_HANDLE;
    std::weak_ptr<Device> deviceOwner_;
    std::mutex stagingMutex_;
    std::shared_ptr<StagingRing> stagingRings_[2];
    std::mutex poolMutex_;
    std::unordered_map<uint32_t, VmaPool> smallPools_;
    VmaPool smallResourcePool(uint32_t memoryType, const VkMemoryRequirements2 &requirements);
};
}; // namespace vk
