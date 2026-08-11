#include "core/world_pipeline/world_options.hpp"
#include "core/render/modules/world/shader_pack/shader_pack.hpp"

#include <cassert>
#include <filesystem>
#include <iostream>

int main() {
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
    assert(ExpressionEvaluator::evaluationCount() == 0);
    return 0;
}
