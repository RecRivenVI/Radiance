#include "core/world_pipeline/primary_hit_stage.hpp"

#include "core/diagnostics/frame_profile.hpp"
#include "core/diagnostics/sharc_audit.hpp"
#include "core/logging.hpp"
#include "core/world_pipeline/scene_service.hpp"
#include "core/render/path_tracing_scene.hpp"
#include "core/render/render_framework.hpp"

#include <cstdlib>
#include <string_view>

namespace mcvr::world {
namespace {

    constexpr const char *kOutlineHitGroupNames[] = {
        "priority_outline",
        "priority_outline_black",
        "priority_outline_dark_blue",
        "priority_outline_dark_green",
        "priority_outline_dark_aqua",
        "priority_outline_dark_red",
        "priority_outline_dark_purple",
        "priority_outline_gold",
        "priority_outline_gray",
        "priority_outline_dark_gray",
        "priority_outline_blue",
        "priority_outline_green",
        "priority_outline_aqua",
        "priority_outline_red",
        "priority_outline_light_purple",
        "priority_outline_yellow",
        "simulated:lock",
    };

    constexpr const char *kTextRegularGroups[] = {
        "text",
        "text_intensity",
        "text_see_through",
        "text_intensity_see_through",
        "text_polygon_offset",
        "text_intensity_polygon_offset",
    };

    constexpr const char *kTextBackgroundGroups[] = {
        "text_background",
        "text_background_see_through",
    };

    constexpr const char *kTransparentOnlyGroups[] = {
        "lightning", "beacon_beam", "entity_translucent_emissive", "energy_swirl", "dragon_rays", "crumbling",
    };

} // namespace

StageIOContract PrimaryHitStage::ioContract() {
    return {
        .name = "primary_hit",
        .reads = {"trans_lut", "sky_cube", "volumetric_cloud_*"},
        .writes = {"out:radiance",
                   "out:diffuse_albedo_metallic",
                   "out:specular_albedo",
                   "out:normal_roughness",
                   "out:motion_vector",
                   "out:linear_depth",
                   "out:specular_hit_depth",
                   "out:first_hit_depth",
                   "out:first_hit_diffuse_direct_light",
                   "out:first_hit_diffuse_indirect_light",
                   "out:first_hit_specular",
                   "out:first_hit_clear",
                   "out:first_hit_base_emission",
                   "out:fog_image",
                   "out:first_hit_refraction",
                   "out:reflection_guide",
                   "out:reflection_motion_depth",
                   "out:transmission_guide",
                   "out:transmission_motion_depth",
                   "out:reflection_material_factor",
                   "out:transmission_material_factor",
                   "post_star_cloud_transmittance",
                   "material_state",
                   "guide_input",
                   "secondary_work"},
        .gpuSpanLabel = "pt-pass/primary_hit",
    };
}

std::vector<MissShaderSpec> PrimaryHitStage::defaultMissShaders(const std::filesystem::path &packRoot) {
    return {
        {"shadow", packRoot / "world/shadow.rmiss"},
        {"world", packRoot / "world/world.rmiss"},
        {"hand", packRoot / "world/hand.rmiss"},
        {"world_no_volumetric", packRoot / "world/world_no_volumetric.rmiss"},
        {"contact_resume", packRoot / "world/contact_resume.rmiss"},
    };
}

std::vector<HitGroupSpec> PrimaryHitStage::defaultHitGroups(const std::filesystem::path &packRoot,
                                                            HitGroupVariant variant) {
    const bool isPriority = variant != HitGroupVariant::World;
    const auto priorityMap = [&](std::unordered_map<std::string, std::string> extra = {}) {
        if (isPriority) { extra["MCVR_PRIORITY_LAYER"] = "1"; }
        return extra;
    };

    const auto worldDir = packRoot / "world";
    const auto defRchit = worldDir / "default.rchit";
    const auto defRahit = worldDir / "default.rahit";
    const auto transRchit = worldDir / "transparent_only.rchit";
    const auto transRahit = worldDir / "transparent_only.rahit";
    const auto textRahit = worldDir / "text.rahit";

    std::vector<HitGroupSpec> groups;
    groups.reserve(variant == HitGroupVariant::PriorityGeometry ? 40 : 23);

    groups.push_back({"default", defRchit, defRahit, std::nullopt, priorityMap()});
    groups.push_back({"entity_solid_z_offset_forward", defRchit, defRahit, std::nullopt,
                      priorityMap({{"RADIANCE_NO_HEIGHT_SURFACE", "1"}})});
    groups.push_back({"shadow", worldDir / "shadow.rchit", worldDir / "shadow.rahit", std::nullopt, {}});
    groups.push_back({"clouds", defRchit, defRahit, std::nullopt, priorityMap({{"RADIANCE_CLOUD_SURFACE", "1"}})});
    groups.push_back(
        {"end_gateway", worldDir / "end_gateway.rchit", worldDir / "end_gateway.rahit", std::nullopt, priorityMap()});
    groups.push_back(
        {"end_portal", worldDir / "end_portal.rchit", worldDir / "end_portal.rahit", std::nullopt, priorityMap()});
    groups.push_back(
        {"water_mask", worldDir / "water_mask.rchit", worldDir / "water_mask.rahit", std::nullopt, priorityMap()});

    if (isPriority) {
        groups.push_back({"world_no_reflect", defRchit, defRahit, std::nullopt, priorityMap()});
    } else {
        groups.push_back({"world_no_reflect",
                          worldDir / "world_no_reflect.rchit",
                          defRahit,
                          std::nullopt,
                          {{"RADIANCE_COVERAGE_CAPTURE", "0"}}});
    }

    for (const char *name : kTextRegularGroups) {
        groups.push_back({name, defRchit, textRahit, std::nullopt, priorityMap()});
    }
    for (const char *name : kTextBackgroundGroups) {
        std::unordered_map<std::string, std::string> defs;
        if (isPriority) { defs["MCVR_PRIORITY_LAYER"] = "2"; }
        groups.push_back({name, defRchit, textRahit, std::nullopt, std::move(defs)});
    }
    for (const char *name : kTransparentOnlyGroups) {
        groups.push_back({name, transRchit, transRahit, std::nullopt, priorityMap()});
    }

    if (variant == HitGroupVariant::PriorityGeometry) {
        for (const char *name : kOutlineHitGroupNames) {
            groups.push_back({name, defRchit, defRahit, std::nullopt, {{"MCVR_PRIORITY_LAYER", "1"}}});
        }
    }

    groups.push_back({"world_layers", worldDir / "layered_surface.rchit", worldDir / "layered_surface.rahit",
                      std::nullopt, priorityMap()});
    return groups;
}

size_t PrimaryHitStage::rtHitMissShaderCount(const std::vector<MissShaderSpec> &missSpecs,
                                             const std::vector<HitGroupSpec> &hitSpecs) {
    size_t count = missSpecs.size();
    for (const auto &group : hitSpecs) {
        if (group.closestHit) { ++count; }
        if (group.anyHit) { ++count; }
        if (group.intersection) { ++count; }
    }
    return count;
}

void PrimaryHitStage::appendRtShaderRequests(const std::vector<MissShaderSpec> &missSpecs,
                                             const std::vector<HitGroupSpec> &hitSpecs,
                                             const std::unordered_map<std::string, std::string> &baseDefines,
                                             std::vector<CompiledShaderRequest> &outRequests) {
    for (const auto &miss : missSpecs) {
        outRequests.push_back({
            .absolutePath = miss.relativePath,
            .stage = VK_SHADER_STAGE_MISS_BIT_KHR,
            .localDefines = baseDefines,
        });
    }

    for (const auto &group : hitSpecs) {
        auto groupDefs = baseDefines;
        for (const auto &[k, v] : group.definitions) { groupDefs[k] = v; }
        if (group.closestHit) {
            outRequests.push_back({
                .absolutePath = *group.closestHit,
                .stage = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                .localDefines = groupDefs,
            });
        }
        if (group.anyHit) {
            auto anyDefs = groupDefs;
            if (const char *defer = std::getenv("RADIANCE_GS_DEFER_SHADOW_POSITIONS");
                group.name == "shadow" && defer != nullptr && std::string_view(defer) == "1") {
                anyDefs["RADIANCE_GS_DEFER_SHADOW_POSITIONS"] = "1";
            }
            outRequests.push_back({
                .absolutePath = *group.anyHit,
                .stage = VK_SHADER_STAGE_ANY_HIT_BIT_KHR,
                .localDefines = std::move(anyDefs),
            });
        }
        if (group.intersection) {
            outRequests.push_back({
                .absolutePath = *group.intersection,
                .stage = VK_SHADER_STAGE_INTERSECTION_BIT_KHR,
                .localDefines = groupDefs,
            });
        }
    }
}

RtPassPipelineInstance
PrimaryHitStage::finalizeRtPassPipeline(const std::shared_ptr<Framework> &framework,
                                        const std::shared_ptr<vk::DescriptorTable> &layoutTable,
                                        const std::string &passName,
                                        const std::vector<MissShaderSpec> &missSpecs,
                                        const std::vector<HitGroupSpec> &hitSpecs,
                                        const std::shared_ptr<vk::Shader> &rayGenShader,
                                        const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                                        size_t &shaderOffset,
                                        uint32_t frameCount,
                                        bool isSharcUpdate) {
    RtPassPipelineConfig config;
    config.passName = passName;
    config.layoutTable = layoutTable;
    config.rayGenShader = rayGenShader;
    config.defaultHitGroupName = "default";
    config.frameCount = frameCount;
    config.isSharcUpdate = isSharcUpdate;

    config.missShaders.reserve(missSpecs.size());
    for (const auto &miss : missSpecs) { config.missShaders.emplace_back(miss.name, compiledShaders[shaderOffset++]); }

    config.hitGroups.reserve(hitSpecs.size());
    for (const auto &spec : hitSpecs) {
        RtPassPipelineConfig::CompiledHitGroup group;
        group.name = spec.name;
        if (spec.closestHit) { group.closestHit = compiledShaders[shaderOffset++]; }
        if (spec.anyHit) { group.anyHit = compiledShaders[shaderOffset++]; }
        if (spec.intersection) { group.intersection = compiledShaders[shaderOffset++]; }
        config.hitGroups.push_back(std::move(group));
    }

    return buildRtPassPipeline(framework, config);
}

void PrimaryHitStage::appendShaderRequests(const std::shared_ptr<Framework> &framework,
                                           const BuiltInWorldOptions &options,
                                           const std::unordered_map<std::string, std::string> &worldExtraDefines,
                                           std::vector<CompiledShaderRequest> &outRequests) const {
    const auto missSpecs = defaultMissShaders(options.packRoot);
    const auto hitSpecs = defaultHitGroups(options.packRoot, HitGroupVariant::World);
    appendRtShaderRequests(missSpecs, hitSpecs, worldExtraDefines, outRequests);

    auto rgenDefs = worldExtraDefines;
    rgenDefs["VPT_SPARSE_GUIDE_WRITER"] = options.stagedOpticalGuidesActive() ? "1" : "0";
    rgenDefs["VPT_STAGED_COVERAGE_BACKGROUND"] =
        options.stagedOpticalGuidesActive() && options.layeredCoverageActive() ? "1" : "0";
    rgenDefs["VPT_OUTPUT_WRITE_MASK"] = "1";
    if (options.useSharc) {
        rgenDefs["USE_SHARC"] = "1";
        rgenDefs["SHARC_QUERY"] = "1";
        rgenDefs["MCVR_SHARC_AUDIT"] = mcvr::diagnostics::SharcAudit::enabled() ? "1" : "0";
    }

    outRequests.push_back({
        .absolutePath =
            options.packRoot / (options.splitSecondaryPaths ? "world/world_primary.rgen" : "world/world.rgen"),
        .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        .localDefines = std::move(rgenDefs),
    });
}

void PrimaryHitStage::buildPipelines(const std::shared_ptr<Framework> &framework,
                                     const WorldResources &resources,
                                     const BuiltInWorldOptions &options,
                                     const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                                     size_t &shaderOffset) {
    const auto missSpecs = defaultMissShaders(options.packRoot);
    const auto hitSpecs = defaultHitGroups(options.packRoot, HitGroupVariant::World);
    const size_t hitMissCount = rtHitMissShaderCount(missSpecs, hitSpecs);
    const auto rgenShader = compiledShaders[shaderOffset + hitMissCount];

    const auto name = options.splitSecondaryPaths ? "primary_hit" : "world";
    worldPass_ = finalizeRtPassPipeline(framework, resources.descriptorTable(0), name, missSpecs, hitSpecs, rgenShader,
                                        compiledShaders, shaderOffset, resources.frameCount(), false);
    ++shaderOffset;
}

void PrimaryHitStage::record(const StageFrameContext &frame,
                             const WorldResources &resources,
                             const BuiltInWorldOptions &options) {
    const auto name = options.splitSecondaryPaths ? "primary_hit" : "world";
    GpuStageScope gpuScope(frame, name);
    mcvr::profile::Scope profile("pt.pass-raytrace");

    const auto &scene = frame.snapshot->pathTracing;
    if (!scene || !scene->tlas) { return; }
    resources.resetGuideWork(frame);

    const uint32_t f = frame.frameIndex;
    scene->setupHitGroupSbt(worldPass_.hitGroupNameToIndex, worldPass_.fallbackHitGroupIndex,
                            worldPass_.shadowHitGroupIndex, worldPass_.hitGroupLayouts.at(f), frame.commandBuffer,
                            nullptr, worldPass_.sbts.at(f), name);

    resources.transition(frame,
                         {WorldResourceId::TransLut, WorldResourceId::SkyCube, WorldResourceId::CloudBasicNoise,
                          WorldResourceId::CloudDetailNoise, WorldResourceId::CloudWeather, WorldResourceId::CloudCurl,
                          WorldResourceId::CloudCoverageNoise},
                         {WorldResourceId::PostStarCloudTransmittance,
                          WorldResourceId::MaterialState,
                          WorldResourceId::OutRadiance,
                          WorldResourceId::OutDiffuseAlbedoMetallic,
                          WorldResourceId::OutSpecularAlbedo,
                          WorldResourceId::OutNormalRoughness,
                          WorldResourceId::OutMotionVector,
                          WorldResourceId::OutLinearDepth,
                          WorldResourceId::OutSpecularHitDepth,
                          WorldResourceId::OutFirstHitDepth,
                          WorldResourceId::OutFirstHitDiffuseDirectLight,
                          WorldResourceId::OutFirstHitDiffuseIndirectLight,
                          WorldResourceId::OutFirstHitSpecular,
                          WorldResourceId::OutFirstHitClear,
                          WorldResourceId::OutFirstHitBaseEmission,
                          WorldResourceId::OutFogImage,
                          WorldResourceId::OutFirstHitRefraction,
                          WorldResourceId::OutReflectionGuide,
                          WorldResourceId::OutReflectionMotionDepth,
                          WorldResourceId::OutTransmissionGuide,
                          WorldResourceId::OutTransmissionMotionDepth,
                          WorldResourceId::OutReflectionMaterialFactor,
                          WorldResourceId::OutTransmissionMaterialFactor,
                          WorldResourceId::GuideInputBuffer});

    if (options.useSharc) {
        frame.commandBuffer->barriersMemory({{
            .srcStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
            .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
        }});
    }

    if (frame.gpuProfiling) {
        mcvr::profile::emit(mcvr::profile::frame, 5, "pt.dispatch/world/width", frame.renderWidth, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "pt.dispatch/world/height", frame.renderHeight, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "pt.dispatch/world/depth", 1, 0);
    }

    frame.commandBuffer->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR)
        ->bindRTPipeline(worldPass_.pipeline);
    const uint32_t outputWriteMask = resources.outputWriteMask();
    vkCmdPushConstants(frame.commandBuffer->vkCommandBuffer(), frame.descriptorTable->vkPipelineLayout(),
                       VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, sizeof(outputWriteMask), &outputWriteMask);
    frame.commandBuffer->raytracing(worldPass_.sbts.at(f), frame.renderWidth, frame.renderHeight, 1);
}

void PrimaryHitStage::releaseWorldScene() {
    for (auto &layout : worldPass_.hitGroupLayouts) { layout.reset(); }
}

void PrimaryHitStage::preClose() {
    worldPass_ = {};
}

} // namespace mcvr::world
