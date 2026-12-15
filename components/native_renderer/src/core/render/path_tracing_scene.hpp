#pragma once

#include "core/render/hit_groups.hpp"
#include "core/all_extern.hpp"
#include <glm/glm.hpp>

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
class BLAS;
} // namespace vk

namespace mcvr {

// Requested only by the external adapter. Shared owners and immutable raw names
// allow its distinct program classes to refine BLAS without mutating the source scene.
struct NamedSceneInput {
    struct Instance {
        VkAccelerationStructureInstanceKHR value;
        std::shared_ptr<vk::BLAS> model;
        uint32_t geometryBase;
        glm::mat4 previous;
        std::vector<hitgroups::Id> groups;
    };
    std::vector<Instance> instances;
    std::vector<std::shared_ptr<const void>> owners;
};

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
    std::shared_ptr<const NamedSceneInput> namedInput;
    // Producers without a complete classification, including shared view batches,
    // leave the priority stage enabled.
    bool mayContainPriorityInstances{true};

    void bind(const std::shared_ptr<vk::DescriptorTable> &table) const;
    void observeStaticHitSbt() const;
};

} // namespace mcvr
