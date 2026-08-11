#include "core/world_pipeline/secondary_path_stage.hpp"

#include "core/diagnostics/frame_profile.hpp"
#include "core/world_pipeline/primary_hit_stage.hpp"
#include "core/world_pipeline/scene_service.hpp"
#include "core/render/path_tracing_scene.hpp"
#include "core/render/render_framework.hpp"

namespace mcvr::world {

StageIOContract SecondaryPathStage::ioContract() {
    return {
        .name = "secondary_path",
        .reads = {"secondary_work", "guide_input", "material_state", "out:radiance"},
        .writes = {"guide_input", "out:radiance", "out:first_hit_diffuse_indirect_light", "out:first_hit_specular",
                   "out:first_hit_clear", "out:first_hit_refraction", "out:specular_hit_depth",
                   "out:reflection_motion_depth", "out:transmission_motion_depth"},
        .gpuSpanLabel = "pt-pass/secondary_path",
    };
}

void SecondaryPathStage::appendShaderRequests(const std::shared_ptr<Framework> &framework,
                                              const BuiltInWorldOptions &options,
                                              const std::unordered_map<std::string, std::string> &worldDefines,
                                              std::vector<CompiledShaderRequest> &requests) const {
    if (!options.splitSecondaryPaths) return;

    auto hitDefines = worldDefines;
    hitDefines["VPT_SECONDARY_ONLY"] = "1";
    PrimaryHitStage::appendRtShaderRequests(
        PrimaryHitStage::defaultMissShaders(options.packRoot),
        PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::World), hitDefines,
        requests);

    auto rgenDefines = worldDefines;
    rgenDefines["VPT_OUTPUT_WRITE_MASK"] = "1";
    if (options.useSharc) {
        rgenDefines["USE_SHARC"] = "1";
        rgenDefines["SHARC_QUERY"] = "1";
    }
    if (const auto mode = framework->device()->rayReorderMode(); mode != 0) {
        rgenDefines["RADIANCE_SER_MODE"] = std::to_string(mode);
    }
    requests.push_back({
        .absolutePath = options.packRoot / "world/world_secondary.rgen",
        .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        .localDefines = std::move(rgenDefines),
    });
    requests.push_back({
        .absolutePath = options.packRoot / "world/secondary_dispatch.comp",
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
    });
}

void SecondaryPathStage::buildPipelines(const std::shared_ptr<Framework> &framework,
                                        const WorldResources &resources,
                                        const BuiltInWorldOptions &options,
                                        const std::vector<std::shared_ptr<vk::Shader>> &shaders,
                                        size_t &offset) {
    if (!options.splitSecondaryPaths) {
        preClose();
        return;
    }

    auto misses = PrimaryHitStage::defaultMissShaders(options.packRoot);
    auto hits = PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::World);
    const auto &raygen = shaders.at(offset + PrimaryHitStage::rtHitMissShaderCount(misses, hits));
    pass_ = PrimaryHitStage::finalizeRtPassPipeline(framework, resources.descriptorTable(0), "secondary_path", misses,
                                                    hits, raygen, shaders, offset, resources.frameCount(), false);
    ++offset;
    dispatchPipeline_ = vk::ComputePipelineBuilder{}
                            .defineShader(shaders.at(offset++))
                            .definePipelineLayout(resources.descriptorTable(0))
                            .build(framework->device());
}

void SecondaryPathStage::record(const StageFrameContext &frame, const WorldResources &resources) {
    const auto &scene = frame.snapshot->pathTracing;
    if (!pass_.pipeline || !scene || !scene->tlas) return;

    GpuStageScope gpuScope(frame, "secondary_path");
    auto &cmd = frame.commandBuffer;
    cmd->barriersMemory({{
        .srcStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
        .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
    }});
    cmd->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_COMPUTE)
        ->bindComputePipeline(dispatchPipeline_);
    vkCmdDispatch(cmd->vkCommandBuffer(), 1, 1, 1);
    cmd->barriersMemory({{
        .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
        .dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
    }});

    const uint32_t slot = frame.frameIndex;
    const auto &sbt = pass_.sbts.at(slot);
    scene->setupHitGroupSbt(pass_.hitGroupNameToIndex, pass_.fallbackHitGroupIndex, pass_.shadowHitGroupIndex,
                            pass_.hitGroupLayouts.at(slot), cmd, nullptr, sbt, "secondary_path");
    cmd->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR)
        ->bindRTPipeline(pass_.pipeline);
    const auto outputWriteMask = resources.outputWriteMask();
    vkCmdPushConstants(cmd->vkCommandBuffer(), frame.descriptorTable->vkPipelineLayout(),
                       VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, sizeof(outputWriteMask), &outputWriteMask);
    cmd->raytracingIndirect(*sbt, resources.secondaryWorkBuffer()->bufferAddress() + sizeof(uint32_t));
}

void SecondaryPathStage::releaseWorldScene() {
    for (auto &layout : pass_.hitGroupLayouts) layout.reset();
}

void SecondaryPathStage::preClose() {
    pass_ = {};
    dispatchPipeline_.reset();
}

} // namespace mcvr::world
