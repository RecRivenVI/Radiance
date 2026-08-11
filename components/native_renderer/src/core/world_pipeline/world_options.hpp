#pragma once

#include "core/core_export.hpp"
#include "core/render/modules/world/shader_pack/shader_pack.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mcvr::world {

// Parsed static options for the built-in world path tracing pipeline.
// All attribute resolution uses nlohmann::json and string lookup tables without expression evaluation.
struct BuiltInWorldOptions {
    static constexpr std::string_view kDefaultPackPath = "shaders/world/ray_tracing/default.zip";
    static constexpr std::string_view kLegacyVanillaPackPath = "shaders/world/ray_tracing/vanilla-pt.zip";

    std::filesystem::path packRoot;
    std::string language = "en_us";
    std::unordered_map<std::string, std::string> staticAttributes;
    std::unordered_map<std::string, std::string> shaderDefinitions;
    std::vector<ShaderPackLoader::AttributeConfig> attributeSpecs;

    bool useJitter = true;
    bool useSharc = true;
    uint32_t sharcDebugMode = 0;
    float sharcSceneScale = 64.0f;
    uint32_t sharcAccumulationFrameNum = 64;
    uint32_t sharcStaleFrameNumMax = 256;
    uint32_t sharcUpdateDownsampleFactor = 5;

    std::string coverageMode = "render_pipeline.module.ray_tracing.attribute.coverage_mode.stochastic";
    std::string cloudMode = "render_pipeline.module.ray_tracing.attribute.cloud_mode.vanilla";
    bool volumetricCloudTemporal = false;
    bool opticalGuides = true;
    bool stagedOpticalGuides = true;
    bool splitSecondaryPaths = false;

    MCVR_CORE_API bool volumetricCloudTemporalActive() const;
    MCVR_CORE_API bool layeredCoverageActive() const;
    MCVR_CORE_API bool stagedOpticalGuidesActive() const;

    MCVR_CORE_API static bool isBuiltInDefaultPath(std::string_view shaderPackPath);
    MCVR_CORE_API static bool isBuiltInDefaultSelected(const std::vector<std::string> &attributeKVs);

    MCVR_CORE_API static BuiltInWorldOptions fromAttributes(const std::vector<std::string> &attributeKVs,
                                                            std::string language = "en_us");
    MCVR_CORE_API static BuiltInWorldOptions fromPackPath(const std::filesystem::path &packZipOrDir,
                                                          const std::vector<std::string> &attributeKVs,
                                                          std::string language = "en_us");

    MCVR_CORE_API static std::string attributesJson(const std::vector<std::string> &attributes,
                                                    const std::string &language);
};

} // namespace mcvr::world
