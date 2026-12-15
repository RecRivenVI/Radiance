#pragma once

#include "core/all_extern.hpp"
#include <span>

#include <vector>
#include <mutex>

namespace vk {
class DeviceLocalBuffer;
class CommandBuffer;
class PhysicalDevice;
class Device;
class VMA;
class RayTracingPipeline;

class SBT : public SharedObject<SBT> {
  public:
    SBT(std::shared_ptr<PhysicalDevice> physicalDevice,
        std::shared_ptr<Device> device,
        std::shared_ptr<VMA> vma,
        std::shared_ptr<RayTracingPipeline> pipeline,
        uint32_t missCount,
        uint32_t hitCount,
        uint32_t recordingContexts,
        std::span<const uint32_t> hitRecords);
    ~SBT();
    SBT(const SBT &) = default;
    std::shared_ptr<SBT> recordingView() const;

    void uploadStaticSBT(std::shared_ptr<CommandBuffer> commandBuffer);

    VkStridedDeviceAddressRegionKHR &raygenRegion();
    VkStridedDeviceAddressRegionKHR &missRegion();
    VkStridedDeviceAddressRegionKHR &hitRegion();
    VkStridedDeviceAddressRegionKHR &callableRegion();

  private:
    std::shared_ptr<vk::VMA> vma_;
    std::shared_ptr<vk::Device> device_;

    uint32_t handleSize_;
    uint32_t alignedHandleSize_;
    uint32_t baseAlignment_;
    uint32_t missCount_;
    uint32_t hitCount_;

    std::vector<uint8_t> shaderHandleStorage_;

    VkStridedDeviceAddressRegionKHR raygenRegion_{};
    VkStridedDeviceAddressRegionKHR missRegion_{};
    VkStridedDeviceAddressRegionKHR hitRegion_{};
    VkStridedDeviceAddressRegionKHR callableRegion_{};

    std::shared_ptr<DeviceLocalBuffer> rgenSBT_;
    std::shared_ptr<DeviceLocalBuffer> rmissSBT_;
    struct HitState {
        explicit HitState(uint32_t) {}
        std::mutex mutex;
        bool staticUploaded = false;
    };
    std::shared_ptr<HitState> hitState_;
    std::shared_ptr<DeviceLocalBuffer> rhitSBT_;
};
}; // namespace vk
