#include "core/vulkan/buffer.hpp"
#include "core/vulkan/mapped_buffer_read.hpp"
#include "core/vulkan/staged_copies.hpp"
#include "core/diagnostics/scene_replay.hpp"

#include "core/logging.hpp"
#include "core/failure_state.hpp"

#include "core/diagnostics/alloc_trace.hpp"
#include "core/diagnostics/frame_profile.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/vulkan/command.hpp"
#include "core/vulkan/device.hpp"
#include "core/vulkan/vma.hpp"
#include "core/vulkan/staging_ring.hpp"

#include <cstring>
#include <cstdio>
#include <iostream>
#include <stdexcept>

auto bufferCout() {
    return mcvr::log::info("Buffer");
}

auto bufferCerr() {
    return mcvr::log::error("Buffer");
}

namespace {
// A transfer-only destination is read back by the CPU. Sequential-write
// allocations can be uncached and stall the frame when reading an image.
constexpr VmaAllocationCreateFlags mappedBufferFlags(VkBufferUsageFlags usage) {
    const auto access = usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT ?
                            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT :
                            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    return VMA_ALLOCATION_CREATE_MAPPED_BIT | access;
}

template <class Action>
auto allocationCall(const char *label, uint64_t bytes, Action &&action) {
    mcvr::profile::AllocationScope scope(label, bytes);
    return action();
}
void nameAllocation(VmaAllocator allocator, VmaAllocation allocation, const char *kind, VkBufferUsageFlags usage) {
    mcvr::profile::AllocationScope scope("allocation.vma.name");
    char name[192];
    std::snprintf(name, sizeof(name), "%s %s usage=%u",
                  mcvr::diag::allocTraceTag ? mcvr::diag::allocTraceTag : "internal", kind, unsigned(usage));
    vmaSetAllocationName(allocator, allocation, name);
}
[[noreturn]] void throwBufferAllocationFailure(VkResult result, const char *kind, size_t size) {
    throw std::runtime_error(std::string("Failed to allocate ") + kind + ": VkResult=" + std::to_string(result) +
                             ", size=" + std::to_string(size));
}
} // namespace

vk::HostVisibleBuffer::HostVisibleBuffer(std::shared_ptr<VMA> vma,
                                         std::shared_ptr<Device> device,
                                         size_t size,
                                         VkBufferUsageFlags usage)
    : vma_(vma), device_(device), size_(size), bufferUsage_(usage) {
    mcvr::profile::AllocationScope total("allocation.host.total", size_);
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size_;
    bufferInfo.usage = usage;

    VmaAllocationCreateInfo allocationInfo = {};
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
    allocationInfo.flags = mappedBufferFlags(usage);

    const VkResult createResult = allocationCall("allocation.host.vma", size_, [&] {
        return vmaCreateBuffer(vma_->allocator(), &bufferInfo, &allocationInfo, &buffer_, &allocation_,
                               &allocationInfo_);
    });
    if (createResult != VK_SUCCESS) { throwBufferAllocationFailure(createResult, "host-visible buffer", size_); }
    mappedPtr_ = allocationInfo_.pMappedData;
    allocTraceTag_ = mcvr::diag::recordAllocCreate("host", size_);
    nameAllocation(vma_->allocator(), allocation_, "host", bufferUsage_);

    if (bufferUsage_ & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        VkBufferDeviceAddressInfo deviceAddressInfo{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                                                    .buffer = buffer_};
        bufferAddress_ = vkGetBufferDeviceAddress(device_->vkDevice(), &deviceAddressInfo);
    }
    device_->resource(VK_OBJECT_TYPE_BUFFER, (uint64_t)buffer_, bufferAddress_, size_, "MCVR host buffer", true);
}

vk::HostVisibleBuffer::HostVisibleBuffer(std::shared_ptr<VMA> vma,
                                         std::shared_ptr<Device> device,
                                         size_t size,
                                         VkBufferUsageFlags usage,
                                         VkDeviceSize minAlignment)
    : vma_(vma), device_(device), size_(size), bufferUsage_(usage) {
    mcvr::profile::AllocationScope total("allocation.host.total", size_);
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size_;
    bufferInfo.usage = usage;

    VmaAllocationCreateInfo allocationInfo = {};
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
    allocationInfo.flags = mappedBufferFlags(usage);

    const VkResult createResult = allocationCall("allocation.host.vma-aligned", size_, [&] {
        return vmaCreateBufferWithAlignment(vma_->allocator(), &bufferInfo, &allocationInfo, minAlignment, &buffer_,
                                            &allocation_, &allocationInfo_);
    });
    if (createResult != VK_SUCCESS) {
        throwBufferAllocationFailure(createResult, "aligned host-visible buffer", size_);
    }
    mappedPtr_ = allocationInfo_.pMappedData;
    allocTraceTag_ = mcvr::diag::recordAllocCreate("host", size_);
    nameAllocation(vma_->allocator(), allocation_, "host", bufferUsage_);

    if (bufferUsage_ & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        VkBufferDeviceAddressInfo deviceAddressInfo{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                                                    .buffer = buffer_};
        bufferAddress_ = vkGetBufferDeviceAddress(device_->vkDevice(), &deviceAddressInfo);
    }
    device_->resource(VK_OBJECT_TYPE_BUFFER, (uint64_t)buffer_, bufferAddress_, size_, "MCVR host buffer", true);
}

vk::HostVisibleBuffer::~HostVisibleBuffer() {
    mcvr::profile::AllocationScope total("allocation.host.destroy-total", size_);
    device_->resource(VK_OBJECT_TYPE_BUFFER, (uint64_t)buffer_, bufferAddress_, size_, "MCVR host buffer", false);
    mcvr::diag::recordAllocDestroy("host", size_, allocTraceTag_);
    if (buffer_ != VK_NULL_HANDLE || allocation_ != VK_NULL_HANDLE) {
        allocationCall("allocation.vma.destroy", size_,
                       [&] { vmaDestroyBuffer(vma_->allocator(), buffer_, allocation_); });
    }

#ifdef DEBUG
// bufferCout() << "host visible buffer deconstructed" << std::endl;
#endif
}

void vk::HostVisibleBuffer::downloadFromBuffer() {
    downloadFromBuffer(size_, 0);
}

void vk::HostVisibleBuffer::downloadFromBuffer(size_t size, size_t offset) {
    vmaInvalidateAllocation(vma_->allocator(), allocation_, offset, size);
}

void vk::HostVisibleBuffer::uploadToBuffer(void *src) {
    uploadToBuffer(src, size_, 0);
}

void vk::HostVisibleBuffer::uploadToBuffer(void *src, size_t size, size_t offset) {
    std::memcpy(static_cast<uint8_t *>(mappedPtr_) + offset, src, size);
    vmaFlushAllocation(vma_->allocator(), allocation_, offset, size);
}

void vk::HostVisibleBuffer::flush() {
    vmaFlushAllocation(vma_->allocator(), allocation_, 0, size_);
}

size_t vk::HostVisibleBuffer::size() {
    return size_;
}

VkBuffer &vk::HostVisibleBuffer::vkBuffer() {
    return buffer_;
}

void *vk::HostVisibleBuffer::mappedPtr() {
    return mappedPtr_;
}

VkDeviceAddress &vk::HostVisibleBuffer::bufferAddress() {
    if (!(bufferUsage_ & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)) {
        bufferCerr() << "VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT not specified when try to get bufferAddress"
                     << std::endl;
        mcvr::failure::invariant("HostVisibleBuffer::bufferAddress",
                                 "buffer lacks VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT");
    }
    return bufferAddress_;
}

vk::DeviceLocalBuffer::DeviceLocalBuffer(std::shared_ptr<VMA> vma,
                                         std::shared_ptr<Device> device,
                                         size_t size,
                                         VkBufferUsageFlags usageExceptTransfer)
    : DeviceLocalBuffer(vma, device, false, size, usageExceptTransfer) {}

vk::DeviceLocalBuffer::DeviceLocalBuffer(std::shared_ptr<VMA> vma,
                                         std::shared_ptr<Device> device,
                                         bool persistStaging,
                                         size_t size,
                                         VkBufferUsageFlags usageExceptTransfer)
    : DeviceLocalBuffer(
          vma, device, persistStaging, size, usageExceptTransfer, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE) {}

vk::DeviceLocalBuffer::DeviceLocalBuffer(std::shared_ptr<VMA> vma,
                                         std::shared_ptr<Device> device,
                                         bool persistStaging,
                                         size_t size,
                                         VkBufferUsageFlags usageExceptTransfer,
                                         VmaAllocationCreateFlags vmaAllocationFlags,
                                         VmaMemoryUsage vmaUsage)
    : vma_(vma),
      device_(device),
      persistStaging_(persistStaging),
      size_(size),
      vmaAllocationFlags_(vmaAllocationFlags),
      vmaUsage_(vmaUsage) {
    mcvr::profile::AllocationScope total("allocation.device.total", size_);
#ifdef DEBUG
// bufferCout() << "created buffer with size: " << size_ << std::endl;
#endif

    // buffer
    VkBufferCreateInfo bufferInfo = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = size_;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | usageExceptTransfer;
    bufferUsage_ = bufferInfo.usage;

    VmaAllocationCreateInfo allocationInfo = {};
    allocationInfo.flags = vmaAllocationFlags;
    allocationInfo.usage = vmaUsage;
    allocationInfo.pool = vma_->smallResourcePool(bufferInfo, allocationInfo);
    // if (usageExceptTransfer & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
    //     allocationInfo.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    //     mcvr::log::info("Buffer") << "already specified VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT" << std::endl;
    // }

    const VkResult createResult = allocationCall("allocation.device.vma", size_, [&] {
        return vmaCreateBuffer(vma_->allocator(), &bufferInfo, &allocationInfo, &buffer_, &allocation_,
                               &allocationInfo_);
    });
    if (createResult != VK_SUCCESS) { throwBufferAllocationFailure(createResult, "device-local buffer", size_); }

    if (usageExceptTransfer & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        VkBufferDeviceAddressInfo deviceAddressInfo{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                                                    .buffer = buffer_};
        bufferAddress_ = vkGetBufferDeviceAddress(device_->vkDevice(), &deviceAddressInfo);
    }
    allocTraceTag_ = mcvr::diag::recordAllocCreate("buffer", size_);
    nameAllocation(vma_->allocator(), allocation_, "device", bufferUsage_);
    device_->resource(VK_OBJECT_TYPE_BUFFER, (uint64_t)buffer_, bufferAddress_, size_, "MCVR device buffer", true);
}

vk::DeviceLocalBuffer::DeviceLocalBuffer(std::shared_ptr<VMA> vma,
                                         std::shared_ptr<Device> device,
                                         bool persistStaging,
                                         size_t size,
                                         VkBufferUsageFlags usageExceptTransfer,
                                         VmaAllocationCreateFlags vmaAllocationFlags,
                                         VmaMemoryUsage vmaUsage,
                                         VkDeviceSize minAlignment)
    : vma_(vma),
      device_(device),
      persistStaging_(persistStaging),
      size_(size),
      vmaAllocationFlags_(vmaAllocationFlags),
      vmaUsage_(vmaUsage) {
    mcvr::profile::AllocationScope total("allocation.device.total", size_);
#ifdef DEBUG
// bufferCout() << "created buffer with size: " << size_ << std::endl;
#endif

    // buffer
    VkBufferCreateInfo bufferInfo = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = size_;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | usageExceptTransfer;
    bufferUsage_ = bufferInfo.usage;

    VmaAllocationCreateInfo allocationInfo = {};
    allocationInfo.flags = vmaAllocationFlags;
    allocationInfo.usage = vmaUsage;
    allocationInfo.pool = vma_->smallResourcePool(bufferInfo, allocationInfo, minAlignment);
    // if (usageExceptTransfer & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
    //     allocationInfo.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    //     mcvr::log::info("Buffer") << "already specified VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT" << std::endl;
    // }

    const VkResult createResult = allocationCall("allocation.device.vma-aligned", size_, [&] {
        return vmaCreateBufferWithAlignment(vma_->allocator(), &bufferInfo, &allocationInfo, minAlignment, &buffer_,
                                            &allocation_, &allocationInfo_);
    });
    if (createResult != VK_SUCCESS) {
        throwBufferAllocationFailure(createResult, "aligned device-local buffer", size_);
    }

    if (usageExceptTransfer & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        VkBufferDeviceAddressInfo deviceAddressInfo{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                                                    .buffer = buffer_};
        bufferAddress_ = vkGetBufferDeviceAddress(device_->vkDevice(), &deviceAddressInfo);
    }
    allocTraceTag_ = mcvr::diag::recordAllocCreate("buffer", size_);
    nameAllocation(vma_->allocator(), allocation_, "device", bufferUsage_);
    device_->resource(VK_OBJECT_TYPE_BUFFER, (uint64_t)buffer_, bufferAddress_, size_, "MCVR device buffer", true);
}

vk::DeviceLocalBuffer::~DeviceLocalBuffer() {
    mcvr::profile::AllocationScope total("allocation.device.destroy-total", size_);
    device_->resource(VK_OBJECT_TYPE_BUFFER, (uint64_t)buffer_, bufferAddress_, size_, "MCVR device buffer", false);
    mcvr::diag::recordAllocDestroy("buffer", size_, allocTraceTag_);
    stagingLease_.reset();
    if (buffer_ != VK_NULL_HANDLE || allocation_ != VK_NULL_HANDLE) {
        allocationCall("allocation.vma.destroy", size_,
                       [&] { vmaDestroyBuffer(vma_->allocator(), buffer_, allocation_); });
    }

#ifdef DEBUG
// bufferCout() << "device local buffer deconstructed" << std::endl;
#endif
}

void vk::DeviceLocalBuffer::downloadFromStagingBuffer(void *dest) {
    downloadFromStagingBuffer(dest, size_, 0);
}

void vk::DeviceLocalBuffer::downloadFromStagingBuffer(void *dest, size_t size, size_t offset) {
    if (offset > size_ || size > size_ - offset) throw std::out_of_range("Staging download exceeds its allocation");
    if (!size) return;
    if (!stagingLease_) throw std::logic_error("Download requires a completed staging copy");
    stagingLease_->invalidate(size, offset);
    readMappedBuffer(dest, {static_cast<const std::byte *>(mappedPtr_), size_t(stagingLease_->size())}, size, offset);
    if (!persistStaging_) releaseStaging();
}

void vk::DeviceLocalBuffer::uploadToStagingBuffer(void *src) {
    uploadToStagingBuffer(src, size_, 0);
}
void vk::DeviceLocalBuffer::uploadToStagingBuffer(void *src, size_t size, size_t offset) {
    if (offset > size_ || size > size_ - offset) throw std::out_of_range("Staging write exceeds its allocation");
    if (!size) return;
    prepareStagingBuffer(offset + size);
    std::memcpy(static_cast<std::byte *>(mappedPtr_) + offset, src, size);
    stagedBytes_ = std::max(stagedBytes_, offset + size);
    stagingLease_->flush(size, offset);
}
void vk::DeviceLocalBuffer::writeToStagingBuffer(const std::function<void(void *, size_t)> &write) {
    writeToStagingBuffer(size_, write);
}
void vk::DeviceLocalBuffer::writeToStagingBuffer(size_t size, const std::function<void(void *, size_t)> &write) {
    if (size > size_) throw std::out_of_range("Staging callback exceeds its allocation");
    if (!size) {
        write(nullptr, 0);
        return;
    }
    prepareStagingBuffer(size);
    write(mappedPtr_, size);
    stagedBytes_ = std::max(stagedBytes_, size);
    stagingLease_->flush(size);
}
void vk::DeviceLocalBuffer::prepareStagingBuffer(size_t requiredBytes, bool readback) {
    if (!requiredBytes || requiredBytes > size_) throw std::out_of_range("Invalid staging payload extent");
    if (!readback && stagingLease_ && (!stagingRecorded_ || persistStaging_) && stagingLease_->size() >= requiredBytes)
        return;
    auto next = vma_->allocateStaging(requiredBytes, StagingQueueScope::secondary(), persistStaging_, readback);
    const auto preserved = !readback && stagingLease_ && !stagingRecorded_ ? std::min(stagedBytes_, requiredBytes) : 0;
    if (preserved) {
        std::memcpy(next->mappedPtr(), mappedPtr_, preserved);
        next->flush(preserved);
    }
    stagingLease_ = std::move(next);
    stagingBuffer_ = stagingLease_->buffer();
    mappedPtr_ = stagingLease_->mappedPtr();
    stagedBytes_ = preserved;
    stagingRecorded_ = false;
}
void vk::DeviceLocalBuffer::flushStagingBuffer() {
    if (stagingLease_) stagingLease_->flush(stagedBytes_);
}
void vk::DeviceLocalBuffer::releaseStaging() {
    stagingLifetime_.release();
    stagingLease_.reset();
    stagingBuffer_ = VK_NULL_HANDLE;
    mappedPtr_ = nullptr;
    stagingRecorded_ = false;
    stagedBytes_ = 0;
}
void vk::DeviceLocalBuffer::downloadFromBuffer(VkCommandBuffer commands) {
    downloadFromBuffer(commands, size_, 0, 0);
}
void vk::DeviceLocalBuffer::downloadFromBuffer(VkCommandBuffer commands,
                                               size_t size,
                                               size_t srcOffset,
                                               size_t dstOffset) {
    if (srcOffset > size_ || size > size_ - srcOffset || dstOffset > size_ || size > size_ - dstOffset)
        throw std::out_of_range("Staging copy exceeds its allocation");
    if (!size) return;
    prepareStagingBuffer(dstOffset + size, true);
    stagingLease_->record(commands);
    const VkBufferCopy copy{srcOffset, stagingLease_->offset() + dstOffset, size};
    vkCmdCopyBuffer(commands, buffer_, stagingBuffer_, 1, &copy);
    stagingRecorded_ = true;
}
uint64_t vk::DeviceLocalBuffer::uploadToBuffer(VkCommandBuffer commands, std::span<const VkBufferCopy> copies) {
    if (std::none_of(copies.begin(), copies.end(), [](const auto &copy) { return copy.size != 0; })) return 0;
    if (!stagingLease_) throw std::logic_error("Buffer upload requires an unconsumed staging payload");
    const auto batch = rebasedStagedCopies(copies, stagingLease_->offset(), stagingLease_->size(), size_);
    stagingLease_->record(commands);
    vkCmdCopyBuffer(commands, stagingBuffer_, buffer_, static_cast<uint32_t>(batch.regions.size()),
                    batch.regions.data());
    stagingRecorded_ = true;
    return batch.bytes;
}
void vk::DeviceLocalBuffer::uploadToBuffer(VkCommandBuffer commands) {
    uploadToBuffer(commands, stagedBytes_, 0, 0);
}
void vk::DeviceLocalBuffer::uploadToBuffer(VkCommandBuffer commands, size_t size, size_t srcOffset, size_t dstOffset) {
    if (!size) return;
    if (!stagingLease_) throw std::logic_error("Buffer upload requires an unconsumed staging payload");
    if (srcOffset > stagingLease_->size() || size > stagingLease_->size() - srcOffset || dstOffset > size_ ||
        size > size_ - dstOffset)
        throw std::out_of_range("Staging copy exceeds its allocation");
    stagingLease_->record(commands);
    const VkBufferCopy copy{stagingLease_->offset() + srcOffset, dstOffset, size};
    vkCmdCopyBuffer(commands, stagingBuffer_, buffer_, 1, &copy);
    stagingRecorded_ = true;
}
void vk::DeviceLocalBuffer::uploadToBuffer(std::shared_ptr<CommandBuffer> commands) {
    uploadToBuffer(commands, stagedBytes_, 0, 0);
}
void vk::DeviceLocalBuffer::uploadToBuffer(std::shared_ptr<CommandBuffer> commands,
                                           size_t size,
                                           size_t srcOffset,
                                           size_t dstOffset) {
    uploadToBuffer(commands->vkCommandBuffer(), size, srcOffset, dstOffset);
    if (stagingLifetime_.consumeAfterRecord(persistStaging_)) releaseStaging();
}

size_t vk::DeviceLocalBuffer::size() {
    return size_;
}

VkBuffer &vk::DeviceLocalBuffer::vkStagingBuffer() {
    return stagingBuffer_;
}

VkBuffer &vk::DeviceLocalBuffer::vkBuffer() {
    return buffer_;
}

void *vk::DeviceLocalBuffer::mappedPtr() {
    prepareStagingBuffer(size_);
    stagedBytes_ = size_;
    return mappedPtr_;
}

VkDeviceAddress &vk::DeviceLocalBuffer::bufferAddress() {
    if (!(bufferUsage_ & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)) {
        bufferCerr() << "VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT not specified when try to get bufferAddress"
                     << std::endl;
        mcvr::failure::invariant("DeviceLocalBuffer::bufferAddress",
                                 "buffer lacks VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT");
    }
    if (mcvr::replay::captureEnabled()) mcvr::replay::registerBuffer(bufferAddress_, shared_from_this());
    return bufferAddress_;
}
