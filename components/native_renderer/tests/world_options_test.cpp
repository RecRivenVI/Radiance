#include "core/world_pipeline/world_options.hpp"
#include "core/render/pipeline_settings.hpp"
#include "core/render/modules/world/shader_pack/shader_pack.hpp"

#include <cassert>
#include <filesystem>
#include <iostream>

static void runtimeChanges() {
    using namespace mcvr::world;
    const std::vector<std::string> modules{"render_pipeline.module.tone_mapping.name",
                                           "render_pipeline.module.fsr_upscaler.name"};
    const ParameterLists original{{"render_pipeline.module.tone_mapping.attribute.saturation", "1"},
                                  {"render_pipeline.module.fsr_upscaler.attribute.sharpness", "0.7",
                                   "render_pipeline.module.fsr_upscaler.attribute.quality_mode", "quality"}};
    auto edited = original;
    assert(runtimeEdits(modules, original, edited)->empty());
    edited[0][1] = "0";
    edited[1][1] = "0.2";
    auto patch = runtimeEdits(modules, original, edited);
    assert(patch && patch->size() == 2 && patch->at(1).index == 1);
    assert(patch->at(1).pairs.size() == 2 && patch->at(1).pairs[1] == "0.2");
    edited[1][3] = "performance";
    assert(!runtimeEdits(modules, original, edited));
    edited[1][3] = "quality";
    edited[1][1] = "nan";
    assert(!runtimeEdits(modules, original, edited));
    edited[1][1] = "0.2";
    edited[1][0] = edited[0][0];
    assert(!runtimeEdits(modules, original, edited));
    assert(!runtimeEdits(modules, original, {}));
    assert(!runtimeSetting(modules[1], edited[0][0], "1"));
    assert(!runtimeSetting(modules[0], "render_pipeline.module.tone_mapping.attribute.unknown", "1"));
    assert(runtimeSetting("render_pipeline.module.xess_sr.name",
                          "render_pipeline.module.xess_sr.attribute.pre_exposure", "0.75"));
}

int main() {
    runtimeChanges();
    const std::filesystem::path packDir(MCVR_DEFAULT_PACK_DIR);
    assert(std::filesystem::is_directory(packDir));

    const uint64_t before = ExpressionEvaluator::evaluationCount();
    const auto options = mcvr::world::BuiltInWorldOptions::fromPackPath(
        packDir,
        {
            "render_pipeline.module.ray_tracing.attribute.coverage_mode",
            "render_pipeline.module.ray_tracing.attribute.coverage_mode.stochastic",
            "render_pipeline.module.ray_tracing.attribute.cloud_mode",
            "render_pipeline.module.ray_tracing.attribute.cloud_mode.vanilla",
            "render_pipeline.module.ray_tracing.attribute.use_sharc",
            "render_pipeline.true",
        },
        "en_us");
    const uint64_t after = ExpressionEvaluator::evaluationCount();

    if (before != 0 || after != 0) {
        std::cerr << "Built-in options evaluated pack expressions: before=" << before << " after=" << after
                  << std::endl;
        return 1;
    }

    assert(options.useSharc);
    assert(options.opticalGuides);
    assert(options.stagedOpticalGuides);
    assert(options.stagedOpticalGuidesActive());
    assert(!options.volumetricCloudTemporalActive());
    assert(!options.layeredCoverageActive());

    assert(options.shaderDefinitions.at("RADIANCE_REFLECTION_LIMIT") == "3");
    assert(options.shaderDefinitions.at("RADIANCE_TRANSMISSION_LIMIT") == "8");
    assert(!options.shaderDefinitions.contains("RADIANCE_PHYSICAL_REFRACTION_LIMIT"));
    assert(options.shaderDefinitions.at("VPT_RECONSTRUCTION_GUIDES") == "1");
    assert(options.shaderDefinitions.at("VPT_STAGED_OPTICAL_GUIDES") == "1");
    assert(options.shaderDefinitions.at("RADIANCE_LABPBR_NORMAL_STRENGTH") == "1.0");
    assert(options.shaderDefinitions.at("VPT_TRANSPARENT_SPLIT_MODE") == "uint(2)");

    const auto tempOptions = mcvr::world::BuiltInWorldOptions::fromPackPath(
        packDir,
        {
            "render_pipeline.module.ray_tracing.attribute.coverage_mode",
            "render_pipeline.module.ray_tracing.attribute.coverage_mode.layered",
            "render_pipeline.module.ray_tracing.attribute.cloud_mode",
            "render_pipeline.module.ray_tracing.attribute.cloud_mode.volumetric",
            "render_pipeline.module.ray_tracing.attribute.volumetric_cloud_temporal_accumulation",
            "render_pipeline.true",
            "render_pipeline.module.ray_tracing.attribute.num_refractions",
            "16",
            "render_pipeline.module.ray_tracing.attribute.num_reflections",
            "4",
        },
        "en_us");
    assert(tempOptions.volumetricCloudTemporalActive());
    assert(tempOptions.layeredCoverageActive());
    assert(tempOptions.stagedOpticalGuidesActive());
    assert(tempOptions.shaderDefinitions.at("RADIANCE_TRANSMISSION_LIMIT") == "16");
    assert(tempOptions.shaderDefinitions.at("RADIANCE_REFLECTION_LIMIT") == "4");
    assert(!tempOptions.shaderDefinitions.contains("RADIANCE_PHYSICAL_REFRACTION_LIMIT"));
    const auto guidesDisabled = mcvr::world::BuiltInWorldOptions::fromPackPath(
        packDir,
        {
            "render_pipeline.module.ray_tracing.attribute.optical_guides",
            "render_pipeline.false",
        },
        "en_us");
    assert(!guidesDisabled.opticalGuides);
    assert(!guidesDisabled.stagedOpticalGuidesActive());
    assert(guidesDisabled.shaderDefinitions.at("VPT_RECONSTRUCTION_GUIDES") == "0");
    const auto stagedDisabled = mcvr::world::BuiltInWorldOptions::fromPackPath(
        packDir,
        {
            "render_pipeline.module.ray_tracing.attribute.staged_optical_guides",
            "render_pipeline.false",
        },
        "en_us");
    assert(stagedDisabled.opticalGuides);
    assert(!stagedDisabled.stagedOpticalGuidesActive());
    assert(ExpressionEvaluator::evaluationCount() == 0);
    return 0;
}
