#include "core/world_pipeline/optical_guides_stage.hpp"

#include "core/diagnostics/frame_profile.hpp"
#include "core/diagnostics/sharc_audit.hpp"
#include "core/world_pipeline/scene_service.hpp"
#include "core/world_pipeline/primary_hit_stage.hpp"
#include "core/render/path_tracing_scene.hpp"

namespace mcvr::world {

StageIOContract OpticalGuidesStage::ioContract() {
    return {
        .name = "optical_guides",
        .reads = {"trans_lut", "sky_cube", "volumetric_cloud_*", "guide_input"},
        .writes = {"out:normal_roughness", "out:motion_vector", "out:linear_depth", "out:diffuse_albedo_metallic",
                   "out:specular_albedo", "out:reflection_guide", "out:reflection_motion_depth",
                   "out:transmission_guide", "out:transmission_motion_depth", "out:reflection_material_factor",
                   "out:transmission_material_factor", "material_state"},
        .gpuSpanLabel = "pt-pass/optical_guides",
    };
}

void OpticalGuidesStage::appendShaderRequests(const std::shared_ptr<Framework> &framework,
                                              const BuiltInWorldOptions &options,
                                              const std::unordered_map<std::string, std::string> &stageExtraDefines,
                                              std::vector<CompiledShaderRequest> &outRequests) const {
    if (!options.stagedOpticalGuidesActive()) { return; }
    const auto serMode = framework->device()->rayReorderMode();

    auto guideHitDefines = stageExtraDefines;
    guideHitDefines["RADIANCE_SHARC_HIT_QUERY"] = "0";
    guideHitDefines["VPT_GUIDE_HIT_ONLY"] = "1";
    guideHitDefines["VPT_SPARSE_GUIDE_READER"] = "1";
    guideHitDefines["MCVR_SHARC_AUDIT"] = options.useSharc && mcvr::diagnostics::SharcAudit::enabled() ? "1" : "0";

    const auto missSpecs = PrimaryHitStage::defaultMissShaders(options.packRoot);
    const auto hitSpecs = PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::World);
    PrimaryHitStage::appendRtShaderRequests(missSpecs, hitSpecs, guideHitDefines, outRequests);

    auto rgenDefs = guideHitDefines;
    rgenDefs["VPT_OUTPUT_WRITE_MASK"] = "1";
    // optical_guides.rgen (VPT_GUIDE_HIT_ONLY) faults under reorderThreadNV(hit); keep it on traceRayEXT
    // while Fresnel pruning handles its secondary ray count, and apply SER only to coverage passes below.
    outRequests.push_back({
        .absolutePath = options.packRoot / "world/optical_guides.rgen",
        .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        .localDefines = std::move(rgenDefs),
    });
    if (options.layeredCoverageActive()) {
        auto coverageDefs = stageExtraDefines;
        coverageDefs["VPT_COVERAGE_BACKGROUND_READER"] = "1";
        coverageDefs["VPT_SPARSE_GUIDE_TRACE"] = "1";
        PrimaryHitStage::appendRtShaderRequests(missSpecs, hitSpecs, coverageDefs, outRequests);
        coverageDefs["VPT_OUTPUT_WRITE_MASK"] = "1";
        if (options.splitSecondaryPaths) {
            // NVIDIA driver 621.x faults in RT pipelines that combine OpReorderThreadWithHitObjectNV
            // with full default.rchit (!VPT_SECONDARY_ONLY); keep coverage_surface on traceRayEXT.
            outRequests.push_back({
                .absolutePath = options.packRoot / "world/coverage_surface.rgen",
                .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                .localDefines = coverageDefs,
            });
            auto hitDefines = stageExtraDefines;
            hitDefines["VPT_SECONDARY_ONLY"] = "1";
            PrimaryHitStage::appendRtShaderRequests(missSpecs, hitSpecs, hitDefines, outRequests);
            coverageDefs["VPT_COVERAGE_SECONDARY"] = "1";
        }
        if (options.useSharc) {
            coverageDefs["USE_SHARC"] = "1";
            coverageDefs["SHARC_QUERY"] = "1";
        }
        auto bgRgenDefs = std::move(coverageDefs);
        // Enable SER only when VPT_COVERAGE_SECONDARY=1 uses VPT_SECONDARY_ONLY=1 hit shaders.
        if (options.splitSecondaryPaths && serMode != 0) { bgRgenDefs["RADIANCE_SER_MODE"] = std::to_string(serMode); }
        outRequests.push_back({
            .absolutePath = options.packRoot / "world/coverage_background.rgen",
            .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
            .localDefines = std::move(bgRgenDefs),
        });
    }
    outRequests.push_back({
        .absolutePath = options.packRoot / "world/optical_guide_dispatch.comp",
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
    });
}

void OpticalGuidesStage::buildPipelines(const std::shared_ptr<Framework> &framework,
                                        const WorldResources &resources,
                                        const BuiltInWorldOptions &options,
                                        const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                                        size_t &shaderOffset) {
    active_ = options.stagedOpticalGuidesActive();
    if (!active_) {
        preClose();
        return;
    }

    const auto missSpecs = PrimaryHitStage::defaultMissShaders(options.packRoot);
    const auto hitSpecs = PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::World);
    const size_t hitMissCount = PrimaryHitStage::rtHitMissShaderCount(missSpecs, hitSpecs);
    const auto buildPass = [&](const char *name) {
        const auto rgen = compiledShaders.at(shaderOffset + hitMissCount);
        auto pass =
            PrimaryHitStage::finalizeRtPassPipeline(framework, resources.descriptorTable(0), name, missSpecs, hitSpecs,
                                                    rgen, compiledShaders, shaderOffset, resources.frameCount(), false);
        ++shaderOffset;
        return pass;
    };
    guidesPass_ = buildPass("optical_guides");
    if (options.layeredCoverageActive() && options.splitSecondaryPaths)
        coverageSurfacePass_ = buildPass("coverage_surface");
    if (options.layeredCoverageActive()) coveragePass_ = buildPass("coverage_background");
    dispatchPipeline_ = vk::ComputePipelineBuilder{}
                            .defineShader(compiledShaders[shaderOffset++])
                            .definePipelineLayout(resources.descriptorTable(0))
                            .build(framework->device());
}

void OpticalGuidesStage::record(const StageFrameContext &frame,
                                const WorldResources &resources,
                                const BuiltInWorldOptions &options) {
    if (!active_ || !options.stagedOpticalGuidesActive()) { return; }

    const auto &scene = frame.snapshot->pathTracing;
    if (!scene || !scene->tlas) { return; }

    {
        GpuStageScope gpuScope(frame, "surface_dispatch");
        frame.commandBuffer->barriersMemory({{
            .srcStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
            .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
        }});
        frame.commandBuffer->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_COMPUTE)
            ->bindComputePipeline(dispatchPipeline_);
        vkCmdDispatch(frame.commandBuffer->vkCommandBuffer(), 1, 1, 1);
        frame.commandBuffer->barriersMemory({{
            .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
            .dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
        }});
    }

    const auto trace = [&](RtPassPipelineInstance &pass, const char *name, uint32_t queue) {
        GpuStageScope gpuScope(frame, name);
        mcvr::profile::Scope profile("pt.pass-raytrace");
        const uint32_t f = frame.frameIndex;
        scene->setupHitGroupSbt(pass.hitGroupNameToIndex, pass.fallbackHitGroupIndex, pass.shadowHitGroupIndex,
                                pass.hitGroupLayouts.at(f), frame.commandBuffer, nullptr, pass.sbts.at(f), name);

        const auto reads = {WorldResourceId::TransLut,           WorldResourceId::SkyCube,
                            WorldResourceId::CloudBasicNoise,    WorldResourceId::CloudDetailNoise,
                            WorldResourceId::CloudWeather,       WorldResourceId::CloudCurl,
                            WorldResourceId::CloudCoverageNoise, WorldResourceId::GuideInputBuffer};
        std::vector<WorldResourceId> writes{WorldResourceId::OutNormalRoughness,
                                            WorldResourceId::OutMotionVector,
                                            WorldResourceId::OutLinearDepth,
                                            WorldResourceId::OutDiffuseAlbedoMetallic,
                                            WorldResourceId::OutSpecularAlbedo,
                                            WorldResourceId::OutReflectionGuide,
                                            WorldResourceId::OutReflectionMotionDepth,
                                            WorldResourceId::OutTransmissionGuide,
                                            WorldResourceId::OutTransmissionMotionDepth,
                                            WorldResourceId::OutReflectionMaterialFactor,
                                            WorldResourceId::OutTransmissionMaterialFactor,
                                            WorldResourceId::MaterialState};
        if (queue == 1) {
            writes.push_back(WorldResourceId::OutRadiance);
            writes.push_back(WorldResourceId::OutFirstHitRefraction);
        }
        resources.transition(frame, reads, writes);

        frame.commandBuffer->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR)
            ->bindRTPipeline(pass.pipeline);
        const uint32_t outputWriteMask = resources.outputWriteMask();
        vkCmdPushConstants(frame.commandBuffer->vkCommandBuffer(), frame.descriptorTable->vkPipelineLayout(),
                           VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, sizeof(outputWriteMask), &outputWriteMask);
        constexpr size_t recordSize = sizeof(uint32_t) + sizeof(VkTraceRaysIndirectCommandKHR);
        frame.commandBuffer->raytracingIndirect(*pass.sbts.at(f), resources.guideCommandBuffer()->bufferAddress() +
                                                                      queue * recordSize + sizeof(uint32_t));
    };
    trace(guidesPass_, "optical_guides", 0);
    if (coverageSurfacePass_.pipeline) {
        trace(coverageSurfacePass_, "coverage_surface", 1);
        frame.commandBuffer->barriersMemory({{
            .srcStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
            .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
            .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        }});
    }
    if (coveragePass_.pipeline) trace(coveragePass_, "coverage_background", 1);
}

void OpticalGuidesStage::releaseWorldScene() {
    for (auto &layout : guidesPass_.hitGroupLayouts) { layout.reset(); }
    for (auto &layout : coverageSurfacePass_.hitGroupLayouts) { layout.reset(); }
    for (auto &layout : coveragePass_.hitGroupLayouts) { layout.reset(); }
}

void OpticalGuidesStage::preClose() {
    guidesPass_ = {};
    coverageSurfacePass_ = {};
    coveragePass_ = {};
    dispatchPipeline_.reset();
    active_ = false;
}

} // namespace mcvr::world
