#include "core/world_pipeline/priority_stage.hpp"

#include "core/diagnostics/frame_profile.hpp"
#include "core/diagnostics/sharc_audit.hpp"
#include "core/world_pipeline/scene_service.hpp"
#include "core/world_pipeline/primary_hit_stage.hpp"
#include "core/render/path_tracing_scene.hpp"
#include "core/render/render_framework.hpp"

#include <cstdlib>
#include <string_view>

namespace mcvr::world {

StageIOContract PriorityStage::ioContract() {
    return {
        .name = "priority_stage",
        .reads = {"trans_lut", "sky_cube", "volumetric_cloud_*", "priority_geometry", "priority_background",
                  "out:first_hit_clear", "out:priority_composite"},
        .writes = {"priority_background", "priority_geometry", "out:radiance", "out:first_hit_clear",
                   "out:priority_composite", "out:diffuse_albedo_metallic", "out:specular_albedo",
                   "out:normal_roughness", "out:motion_vector", "out:linear_depth", "out:specular_hit_depth",
                   "out:first_hit_depth", "material_state"},
        .gpuSpanLabel = "pt-pass/priority_background, pt-pass/priority_geometry, pt-pass/priority_composite",
    };
}

void PriorityStage::appendShaderRequests(const BuiltInWorldOptions &options,
                                         const std::unordered_map<std::string, std::string> &stageExtraDefines,
                                         std::vector<CompiledShaderRequest> &outRequests) const {
    auto makeBase = [&](const char *priorityTarget) {
        auto defs = stageExtraDefines;
        defs["MCVR_PRIORITY_TARGET"] = priorityTarget;
        defs["RADIANCE_SHARC_HIT_QUERY"] = "0";
        defs["MCVR_SHARC_AUDIT"] = mcvr::diagnostics::SharcAudit::enabled() ? "1" : "0";
        return defs;
    };

    const auto missSpecs = PrimaryHitStage::defaultMissShaders(options.packRoot);

    {
        auto bgDefs = makeBase("2");
        const auto bgHits =
            PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::PriorityBackground);
        PrimaryHitStage::appendRtShaderRequests(missSpecs, bgHits, bgDefs, outRequests);
        bgDefs["VPT_OUTPUT_WRITE_MASK"] = "1";
        outRequests.push_back({
            .absolutePath = options.packRoot / "priority/background.rgen",
            .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
            .localDefines = std::move(bgDefs),
        });
    }

    {
        auto geomDefs = makeBase("1");
        const auto geomHits =
            PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::PriorityGeometry);
        PrimaryHitStage::appendRtShaderRequests(missSpecs, geomHits, geomDefs, outRequests);
        geomDefs["VPT_OUTPUT_WRITE_MASK"] = "1";
        outRequests.push_back({
            .absolutePath = options.packRoot / "priority/priority.rgen",
            .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
            .localDefines = std::move(geomDefs),
        });
    }

    outRequests.push_back({
        .absolutePath = options.packRoot / "priority/composite.comp",
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
        .localDefines = stageExtraDefines,
    });
}

void PriorityStage::buildPipelines(const std::shared_ptr<Framework> &framework,
                                   const WorldResources &resources,
                                   const BuiltInWorldOptions &options,
                                   const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                                   size_t &shaderOffset) {
    const auto layoutTable = resources.descriptorTable(0);
    const auto missSpecs = PrimaryHitStage::defaultMissShaders(options.packRoot);
    const uint32_t frameCount = resources.frameCount();
    compositionDirty_.assign(frameCount, false);

    {
        const auto bgHits =
            PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::PriorityBackground);
        const size_t hitMissCount = PrimaryHitStage::rtHitMissShaderCount(missSpecs, bgHits);
        const auto rgen = compiledShaders[shaderOffset + hitMissCount];
        backgroundPass_ =
            PrimaryHitStage::finalizeRtPassPipeline(framework, layoutTable, "priority_background", missSpecs, bgHits,
                                                    rgen, compiledShaders, shaderOffset, frameCount, false);
        ++shaderOffset;
    }

    {
        const auto geomHits =
            PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::PriorityGeometry);
        const size_t hitMissCount = PrimaryHitStage::rtHitMissShaderCount(missSpecs, geomHits);
        const auto rgen = compiledShaders[shaderOffset + hitMissCount];
        geometryPass_ =
            PrimaryHitStage::finalizeRtPassPipeline(framework, layoutTable, "priority_geometry", missSpecs, geomHits,
                                                    rgen, compiledShaders, shaderOffset, frameCount, false);
        ++shaderOffset;
    }

    compositePipeline_ = vk::ComputePipelineBuilder{}
                             .defineShader(compiledShaders[shaderOffset++])
                             .definePipelineLayout(layoutTable)
                             .build(framework->device());
}

void PriorityStage::record(const StageFrameContext &frame, const WorldResources &resources) {
    const auto &scene = frame.snapshot->pathTracing;
    if (!scene || !scene->tlas) { return; }
    static const bool recordEmpty = [] {
        const auto *value = std::getenv("RADIANCE_RECORD_EMPTY_PRIORITY");
        return value && std::string_view(value) == "1";
    }();
    const auto composition = resources.imageFor(WorldResourceId::OutPriorityComposite, frame.frameIndex);
    const bool compositionActive =
        composition && composition->width() == frame.renderWidth && composition->height() == frame.renderHeight;
    if (!scene->mayContainPriorityInstances && !recordEmpty) {
        if (compositionActive &&
            (compositionDirty_.at(frame.frameIndex) || composition->imageLayout() == VK_IMAGE_LAYOUT_UNDEFINED)) {
            auto cmd = frame.commandBuffer;
            resources.transition(frame, {}, {WorldResourceId::OutPriorityComposite}, std::nullopt,
                                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
            cmd->barriersBufferImage({}, {{.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                           .srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT,
                                           .dstStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                           .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                           .oldLayout = composition->imageLayout(),
                                           .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                           .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                           .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                           .image = composition,
                                           .subresourceRange = vk::wholeColorSubresourceRange}});
            VkClearColorValue identity{{0, 0, 0, 1}};
            vkCmdClearColorImage(cmd->vkCommandBuffer(), composition->vkImage(), VK_IMAGE_LAYOUT_GENERAL, &identity, 1,
                                 &vk::wholeColorSubresourceRange);
            composition->imageLayout() = VK_IMAGE_LAYOUT_GENERAL;
            // The next consumer transition must include this actual transfer writer.
            cmd->barriersBufferImage({}, {{.srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                           .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                           .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
                                           .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
                                           .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                           .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                           .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                           .image = composition,
                                           .subresourceRange = vk::wholeColorSubresourceRange}});
            compositionDirty_.at(frame.frameIndex) = false;
        }
        if (frame.gpuProfiling) mcvr::profile::emit(mcvr::profile::frame, 5, "pt.priority.empty", 1, 0);
        return;
    }
    compositionDirty_.at(frame.frameIndex) = compositionActive;
    const uint32_t f = frame.frameIndex;
    auto cmd = frame.commandBuffer;

    auto recordRtPass = [&](RtPassPipelineInstance &pass, const char *passName, WorldResourceId targetImage) {
        GpuStageScope gpuScope(frame, passName);
        mcvr::profile::Scope profile("pt.pass-raytrace");
        scene->observeStaticHitSbt();
        resources.transition(
            frame,
            {WorldResourceId::TransLut, WorldResourceId::SkyCube, WorldResourceId::CloudBasicNoise,
             WorldResourceId::CloudDetailNoise, WorldResourceId::CloudWeather, WorldResourceId::CloudCurl,
             WorldResourceId::CloudCoverageNoise},
            {targetImage, WorldResourceId::OutDiffuseAlbedoMetallic, WorldResourceId::OutSpecularAlbedo,
             WorldResourceId::OutNormalRoughness, WorldResourceId::OutMotionVector, WorldResourceId::OutLinearDepth,
             WorldResourceId::OutSpecularHitDepth, WorldResourceId::OutFirstHitDepth, WorldResourceId::MaterialState});
        if (frame.gpuProfiling) {
            const std::string prefix = std::string("pt.dispatch/") + passName;
            mcvr::profile::emit(mcvr::profile::frame, 5, (prefix + "/width").c_str(), frame.renderWidth, 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, (prefix + "/height").c_str(), frame.renderHeight, 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, (prefix + "/depth").c_str(), 1, 0);
        }
        cmd->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR)
            ->bindRTPipeline(pass.pipeline);
        const uint32_t outputWriteMask = resources.outputWriteMask();
        vkCmdPushConstants(cmd->vkCommandBuffer(), frame.descriptorTable->vkPipelineLayout(),
                           VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, sizeof(outputWriteMask), &outputWriteMask);
        cmd->raytracing(pass.sbts.at(f), frame.renderWidth, frame.renderHeight, 1);
    };

    recordRtPass(backgroundPass_, "priority_background", WorldResourceId::PriorityBackground);
    recordRtPass(geometryPass_, "priority_geometry", WorldResourceId::PriorityGeometry);

    {
        GpuStageScope gpuScope(frame, "priority_composite");
        mcvr::profile::Scope profile("pt.pass-compute");
        resources.transition(
            frame, {WorldResourceId::PriorityGeometry, WorldResourceId::PriorityBackground},
            {WorldResourceId::OutRadiance, WorldResourceId::OutFirstHitClear, WorldResourceId::OutPriorityComposite},
            std::nullopt, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
        cmd->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_COMPUTE)
            ->bindComputePipeline(compositePipeline_);
        vkCmdDispatch(cmd->vkCommandBuffer(), (frame.renderWidth + 7u) / 8u, (frame.renderHeight + 7u) / 8u, 1);
    }
}

void PriorityStage::releaseWorldScene() {}

std::vector<std::shared_ptr<vk::SBT>> PriorityStage::allSbts() const {
    std::vector<std::shared_ptr<vk::SBT>> out;
    out.insert(out.end(), backgroundPass_.sbts.begin(), backgroundPass_.sbts.end());
    out.insert(out.end(), geometryPass_.sbts.begin(), geometryPass_.sbts.end());
    return out;
}

void PriorityStage::preClose() {
    backgroundPass_ = {};
    geometryPass_ = {};
    compositePipeline_.reset();
}

} // namespace mcvr::world
