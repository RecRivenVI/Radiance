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

void PathTracingScene::setupHitGroupSbt(const std::unordered_map<std::string, uint32_t> &hitGroupNameToIndex,
                                        uint32_t fallbackHitGroupIndex,
                                        uint32_t shadowHitGroupIndex,
                                        hitgroups::ResolvedLayout &resolvedLayout,
                                        std::shared_ptr<vk::CommandBuffer> commandBuffer,
                                        std::shared_ptr<vk::SBT> updateSbt,
                                        std::shared_ptr<vk::SBT> querySbt,
                                        const std::string &auditName) const {
    profile::Phases timing("pt.sbt.lookup");
    const auto hitGroupIndices = resolvedLayout.resolve(hitGroupLayout, [&] {
        if (profile::enabled())
            profile::emit(profile::frame, 5, "sbt.layout.resolve", 1, hitGroupLayout->size() * sizeof(uint32_t));
        return hitgroups::Registry::global().resolve(hitGroupNameToIndex, fallbackHitGroupIndex, shadowHitGroupIndex);
    });

    timing.next("pt.sbt.allocate-copy-record");
    const bool audit = profile::flowAuditEnabled();
    if (updateSbt)
        updateSbt->setupHitSBT(hitGroupIndices, commandBuffer, audit ? auditName + "/update" : auditName,
                               stableHitRanges, resolvedLayout.palette());
    if (querySbt)
        querySbt->setupHitSBT(hitGroupIndices, commandBuffer, audit ? auditName + "/query" : auditName, stableHitRanges,
                              resolvedLayout.palette());
}

} // namespace mcvr
