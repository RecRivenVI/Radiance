#include "core/logging.hpp"
#include "core/failure_state.hpp"
#include "core/diagnostics/frame_profile.hpp"
#include "core/vulkan/sbt.hpp"
#include "core/vulkan/paired_sbt.hpp"
#include "core/diagnostics/table_delta.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"

#include "core/vulkan/buffer.hpp"
#include "core/vulkan/command.hpp"
#include "core/vulkan/device.hpp"
#include "core/vulkan/physical_device.hpp"
#include "core/vulkan/pipeline.hpp"
#include "core/vulkan/vma.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <vector>

static uint32_t align(uint32_t addr, uint32_t alignment) {
    return (addr + alignment - 1) & ~(alignment - 1);
}

vk::SBT::SBT(std::shared_ptr<PhysicalDevice> physicalDevice,
             std::shared_ptr<Device> device,
             std::shared_ptr<VMA> vma,
             std::shared_ptr<RayTracingPipeline> pipeline,
             uint32_t missCount,
             uint32_t hitCount,
             uint32_t recordingContexts,
             std::span<const uint32_t> hitRecords)
    : vma_(vma),
      device_(device),
      missCount_(missCount),
      hitCount_(hitCount),
      hitState_(std::make_shared<HitState>(recordingContexts)) {
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rayTracingProperties = physicalDevice->rayTracingProperties();

    handleSize_ = rayTracingProperties.shaderGroupHandleSize;
    uint32_t handleAlignment = rayTracingProperties.shaderGroupHandleAlignment;
    baseAlignment_ = rayTracingProperties.shaderGroupBaseAlignment;
#ifdef DEBUG
    mcvr::log::info("Sbt") << "handleSize: " << handleSize_ << " handleAlignment: " << handleAlignment
                           << " baseAlignment: " << baseAlignment_ << std::endl;
#endif
    uint32_t groupCount = 1 + missCount + hitCount; // RayGen(1) + Miss + HitGroup

    alignedHandleSize_ = handleSize_;
    if (handleAlignment > 0) { alignedHandleSize_ = align(handleSize_, handleAlignment); }

    shaderHandleStorage_.resize(groupCount * handleSize_);
    const auto handleResult =
        vkGetRayTracingShaderGroupHandlesKHR(device->vkDevice(), pipeline->vkPipeline(), 0, groupCount,
                                             shaderHandleStorage_.size(), shaderHandleStorage_.data());
    if (handleResult != VK_SUCCESS) {
        device->recordFailure(handleResult, "vkGetRayTracingShaderGroupHandlesKHR");
        mcvr::failure::raise(mcvr::failure::Kind::runtime, handleResult, "vkGetRayTracingShaderGroupHandlesKHR");
    }

    rgenSBT_ = DeviceLocalBuffer::create(vma, device, false, alignedHandleSize_,
                                         VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR |
                                             VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                         0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, baseAlignment_);
    rmissSBT_ = DeviceLocalBuffer::create(vma, device, false, alignedHandleSize_ * missCount,
                                          VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR |
                                              VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                          0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, baseAlignment_);

    const auto stageRecords = [&](const auto &buffer, std::span<const uint32_t> indices, uint32_t base) {
        buffer->writeToStagingBuffer(indices.size() * alignedHandleSize_, [&](void *destination, size_t bytes) {
            packSbtHandles({static_cast<uint8_t *>(destination), bytes}, indices, shaderHandleStorage_, handleSize_,
                           alignedHandleSize_, base);
        });
    };
    const uint32_t raygen[]{0};
    stageRecords(rgenSBT_, raygen, 0);
    std::vector<uint32_t> misses(missCount_);
    for (uint32_t i = 0; i < missCount_; ++i) misses[i] = i;
    stageRecords(rmissSBT_, misses, 1);
    if (hitRecords.empty() || hitRecords.size() % 2) throw std::invalid_argument("Missing paired hit SBT");
    for (auto index : hitRecords)
        if (index >= hitCount_) throw std::out_of_range("Paired hit SBT shader index");
    rhitSBT_ = DeviceLocalBuffer::create(vma, device, false, alignedHandleSize_ * hitRecords.size(),
                                         VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR |
                                             VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                         0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, baseAlignment_);
    stageRecords(rhitSBT_, hitRecords, 1 + missCount_);
    hitRegion_ = {rhitSBT_->bufferAddress(), alignedHandleSize_, alignedHandleSize_ * hitRecords.size()};

    // 设置SBT区域
    raygenRegion_.deviceAddress = rgenSBT_->bufferAddress();
    raygenRegion_.stride = alignedHandleSize_;
    raygenRegion_.size = alignedHandleSize_; // RayGen usually 1 group

    missRegion_.deviceAddress = rmissSBT_->bufferAddress(); // 紧接RayGen后
    missRegion_.stride = alignedHandleSize_;
    missRegion_.size = alignedHandleSize_ * missCount_;
}

vk::SBT::~SBT() {}

std::shared_ptr<vk::SBT> vk::SBT::recordingView() const {
    return std::make_shared<SBT>(*this);
}

void vk::SBT::uploadStaticSBT(std::shared_ptr<CommandBuffer> commandBuffer) {
    std::lock_guard lock(hitState_->mutex);
    if (hitState_->staticUploaded) return;
    auto addBarrier = [commandBuffer](std::shared_ptr<vk::DeviceLocalBuffer> buffer) {
        commandBuffer->barriersBufferImage({vk::CommandBuffer::BufferMemoryBarrier{
                                               .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                               .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                                               .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                                               .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT,
                                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                               .buffer = buffer,
                                           }},
                                           {});
    };

    rgenSBT_->uploadToBuffer(commandBuffer);
    addBarrier(rgenSBT_);
    rmissSBT_->uploadToBuffer(commandBuffer);
    addBarrier(rmissSBT_);
    rhitSBT_->uploadToBuffer(commandBuffer);
    addBarrier(rhitSBT_);
    hitState_->staticUploaded = true;
}

VkStridedDeviceAddressRegionKHR &vk::SBT::raygenRegion() {
    return raygenRegion_;
}

VkStridedDeviceAddressRegionKHR &vk::SBT::missRegion() {
    return missRegion_;
}

VkStridedDeviceAddressRegionKHR &vk::SBT::hitRegion() {
    return hitRegion_;
}

VkStridedDeviceAddressRegionKHR &vk::SBT::callableRegion() {
    return callableRegion_;
}
