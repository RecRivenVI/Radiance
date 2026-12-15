#include "core/render/path_tracing_scene.hpp"

#include "core/diagnostics/frame_profile.hpp"
#include "core/vulkan/all_core_vulkan.hpp"

namespace mcvr {

void PathTracingScene::bind(const std::shared_ptr<vk::DescriptorTable> &table) const {
    if (!tlas) return;
    table->bindAS(tlas, 1, 0);
    table->bindBuffer(blasOffsetsBuffer, 1, 1);
    table->bindBuffer(indexBufferAddr, 1, 2);
    table->bindBuffer(lastIndexBufferAddr, 1, 3);
    table->bindBuffer(positionBufferAddr, 1, 4);
    table->bindBuffer(materialBufferAddr, 1, 5);
    table->bindBuffer(lastPositionBufferAddr, 1, 6);
    table->bindBuffer(lastObjToWorldMat, 1, 8);
    table->bindBuffer(instanceAppearanceBuffer, 1, 10);
    table->bindBuffer(waterExclusionBuffer, 1, 12);
    table->bindBuffer(mediumContactBuffer, 1, 15);
    table->bindBuffer(sceneSampleKeys, 1, 16);
}

void PathTracingScene::observeStaticHitSbt() const {
    if (profile::enabled()) {
        profile::emit(profile::frame, 5, "sbt.hit.upload", 0, 0);
        profile::emit(profile::frame, 5, "sbt.hit.reuse", 1, 0);
    }
}

} // namespace mcvr
