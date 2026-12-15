#pragma once
#include <functional>
#include <span>
#include "core/vulkan/staging_payload_lifetime.hpp"

#include "core/all_extern.hpp"

namespace vk {
class VMA;
class Device;
class CommandBuffer;
class StagingLease;

class Buffer {
  public:
    virtual size_t size() = 0;
    virtual VkBuffer &vkBuffer() = 0;
};

class HostVisibleBuffer : public Buffer, public SharedObject<HostVisibleBuffer> {
  public:
    HostVisibleBuffer(std::shared_ptr<VMA> vma, std::shared_ptr<Device> device, size_t size, VkBufferUsageFlags usage);
    HostVisibleBuffer(std::shared_ptr<VMA> vma,
                      std::shared_ptr<Device> device,
                      size_t size,
                      VkBufferUsageFlags usage,
                      VkDeviceSize minAlignment);
    ~HostVisibleBuffer();

    void downloadFromBuffer();
    void downloadFromBuffer(size_t size, size_t offset);

    void uploadToBuffer(void *src);
    void uploadToBuffer(void *src, size_t size, size_t offset);

    void flush();

    size_t size() override;
    VkBuffer &vkBuffer() override;
    void *mappedPtr();
    VkDeviceAddress &bufferAddress();

  private:
    std::shared_ptr<VMA> vma_;
    std::shared_ptr<Device> device_;

    size_t size_;
    VkBufferUsageFlags bufferUsage_;
    const char *allocTraceTag_ = nullptr;
    void *mappedPtr_ = nullptr;
    VkDeviceAddress bufferAddress_ = 0;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VmaAllocation allocation_ = VK_NULL_HANDLE;
    VmaAllocationInfo allocationInfo_{};
};

class DeviceLocalBuffer : public Buffer, public SharedObject<DeviceLocalBuffer> {
  public:
    DeviceLocalBuffer(std::shared_ptr<VMA> vma,
                      std::shared_ptr<Device> device,
                      size_t size,
                      VkBufferUsageFlags usageExceptTransfer);
    DeviceLocalBuffer(std::shared_ptr<VMA> vma,
                      std::shared_ptr<Device> device,
                      bool persistStaging,
                      size_t size,
                      VkBufferUsageFlags usageExceptTransfer);
    DeviceLocalBuffer(std::shared_ptr<VMA> vma,
                      std::shared_ptr<Device> device,
                      bool persistStaging,
                      size_t size,
                      VkBufferUsageFlags usageExceptTransfer,
                      VmaAllocationCreateFlags allocationFlag,
                      VmaMemoryUsage vmaUsage);
    DeviceLocalBuffer(std::shared_ptr<VMA> vma,
                      std::shared_ptr<Device> device,
                      bool persistStaging,
                      size_t size,
                      VkBufferUsageFlags usageExceptTransfer,
                      VmaAllocationCreateFlags allocationFlag,
                      VmaMemoryUsage vmaUsage,
                      VkDeviceSize minAlignment);
    ~DeviceLocalBuffer();

    void downloadFromStagingBuffer(void *dest);
    void downloadFromStagingBuffer(void *dest, size_t size, size_t offset);

    void uploadToStagingBuffer(void *src);
    void uploadToStagingBuffer(void *src, size_t size, size_t offset);
    // The callback must fill the whole buffer and must not retain the pointer or submit GPU work.
    // Allocation, flush and existing transient retirement are identical to ordinary uploads.
    void writeToStagingBuffer(const std::function<void(void *, size_t)> &write);
    void writeToStagingBuffer(size_t size, const std::function<void(void *, size_t)> &write);
    void flushStagingBuffer();
    void releaseStaging();
    void holdBuildStaging() noexcept {
        stagingLifetime_.holdForBuild();
    }
    bool hasBuildStaging() const noexcept {
        return stagingLifetime_.buildPending() && bool(stagingLease_);
    }

    void downloadFromBuffer(VkCommandBuffer cmdBuffer);
    void downloadFromBuffer(VkCommandBuffer cmdBuffer, size_t size, size_t srcOffset, size_t dstOffset);

    void uploadToBuffer(VkCommandBuffer cmdBuffer);
    void uploadToBuffer(VkCommandBuffer cmdBuffer, size_t size, size_t srcOffset, size_t dstOffset);
    uint64_t uploadToBuffer(VkCommandBuffer cmdBuffer, std::span<const VkBufferCopy> copies);

    void uploadToBuffer(std::shared_ptr<CommandBuffer> cmdBuffer);
    void uploadToBuffer(std::shared_ptr<CommandBuffer> cmdBuffer, size_t size, size_t srcOffset, size_t dstOffset);

    size_t size() override;
    VkBufferUsageFlags usageFlags() const noexcept {
        return bufferUsage_;
    }
    VkBuffer &vkStagingBuffer();
    VkBuffer &vkBuffer() override;
    void *mappedPtr();
    VkDeviceAddress &bufferAddress();

  private:
    std::shared_ptr<VMA> vma_;
    std::shared_ptr<Device> device_;

    bool persistStaging_;
    void prepareStagingBuffer(size_t requiredBytes, bool readback = false);
    std::shared_ptr<StagingLease> stagingLease_;
    bool stagingRecorded_ = false;
    StagingPayloadLifetime stagingLifetime_;
    size_t stagedBytes_ = 0;
    size_t size_;
    const char *allocTraceTag_ = nullptr;
    void *mappedPtr_ = nullptr;
    VkBufferUsageFlags bufferUsage_;
    VmaAllocationCreateFlags vmaAllocationFlags_;
    VmaMemoryUsage vmaUsage_;
    VkDeviceAddress bufferAddress_ = 0;
    VkBuffer stagingBuffer_ = VK_NULL_HANDLE;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VmaAllocation allocation_ = VK_NULL_HANDLE;
    VmaAllocationInfo allocationInfo_{};
};

}; // namespace vk
