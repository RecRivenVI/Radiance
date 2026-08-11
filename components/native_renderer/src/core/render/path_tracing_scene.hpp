#pragma once

#include "core/render/hit_groups.hpp"
#include "core/vulkan/sbt_hit_table.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vk {
class CommandBuffer;
class DescriptorTable;
class DeviceLocalBuffer;
class SBT;
class TLAS;
} // namespace vk

namespace mcvr {

// These columns follow the instance and geometry order of this TLAS.
// The recording slot supplies camera and texture inputs separately.
struct PathTracingScene {
    std::shared_ptr<vk::TLAS> tlas;
    std::shared_ptr<vk::DeviceLocalBuffer> blasOffsetsBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> indexBufferAddr;
    std::shared_ptr<vk::DeviceLocalBuffer> positionBufferAddr;
    std::shared_ptr<vk::DeviceLocalBuffer> materialBufferAddr;
    std::shared_ptr<vk::DeviceLocalBuffer> lastIndexBufferAddr;
    std::shared_ptr<vk::DeviceLocalBuffer> lastPositionBufferAddr;
    std::shared_ptr<vk::DeviceLocalBuffer> lastObjToWorldMat;
    std::shared_ptr<vk::DeviceLocalBuffer> instanceAppearanceBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> waterExclusionBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> mediumContactBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> sceneSampleKeys;
    hitgroups::Layout hitGroupLayout;
    std::vector<HitRange> stableHitRanges;
    // Producers without a complete classification, including shared view batches,
    // leave the priority stage enabled.
    bool mayContainPriorityInstances{true};

    void bind(const std::shared_ptr<vk::DescriptorTable> &table) const;
    void setupHitGroupSbt(const std::unordered_map<std::string, uint32_t> &hitGroupNameToIndex,
                          uint32_t fallbackHitGroupIndex,
                          uint32_t shadowHitGroupIndex,
                          hitgroups::ResolvedLayout &resolvedLayout,
                          std::shared_ptr<vk::CommandBuffer> commandBuffer,
                          std::shared_ptr<vk::SBT> updateSbt,
                          std::shared_ptr<vk::SBT> querySbt,
                          const std::string &auditName) const;
};

} // namespace mcvr
