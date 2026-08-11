#include "core/world_pipeline/world_options.hpp"
#include "core/render/renderer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>

namespace mcvr::world {
namespace {

    using json = nlohmann::json;

    constexpr std::string_view kAttrPrefix = "render_pipeline.module.ray_tracing.attribute.";

    constexpr std::array<std::string_view, 7> kBuiltInAndRetiredPackPaths = {
        "shaders/world/ray_tracing/default.zip",         "shaders/world/ray_tracing/vanilla-pt.zip",
        "shaders/world/ray_tracing/advanced.zip",        "shaders/world/ray_tracing/wavefront.zip",
        "shaders/world/ray_tracing/wavefront-media.zip", "shaders/world/ray_tracing/wavefront-nrd.zip",
        "shaders/world/ray_tracing/restir-di.zip",
    };

    std::string normalizePathForCompare(std::string_view raw) {
        size_t start = 0;
        while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) { ++start; }
        size_t end = raw.size();
        while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) { --end; }
        std::string out(raw.substr(start, end - start));
        std::replace(out.begin(), out.end(), '\\', '/');
#ifdef _WIN32
        std::transform(out.begin(), out.end(), out.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
#endif
        return out;
    }

    std::string findRequestedPackPath(const std::vector<std::string> &attributeKVs) {
        for (size_t i = 0; i + 1 < attributeKVs.size(); i += 2) {
            if (attributeKVs[i] == "render_pipeline.module.ray_tracing.attribute.shader_pack_path") {
                return attributeKVs[i + 1];
            }
        }
        return {};
    }

    uint32_t parseSharcDebugMode(std::string_view value) {
        if (value == "off" || value == "0" || value == "render_pipeline.false") return 0;
        if (value == "hash_grid" || value == "1") return 1;
        if (value == "occupancy" || value == "2") return 2;
        if (value == "heatmap" || value == "3") return 3;
        if (value == "query_state" || value == "4") return 4;
        if (value == "query_cache" || value == "5") return 5;
        if (value == "surface_cache" || value == "6") return 6;
        try {
            return static_cast<uint32_t>(std::max(0, std::stoi(std::string(value))));
        } catch (...) { return 0; }
    }

    bool parseBoolAttr(std::string_view value) {
        return value == "render_pipeline.true" || value == "true" || value == "1";
    }

} // namespace

bool BuiltInWorldOptions::volumetricCloudTemporalActive() const {
    return cloudMode == "render_pipeline.module.ray_tracing.attribute.cloud_mode.volumetric" && volumetricCloudTemporal;
}

bool BuiltInWorldOptions::layeredCoverageActive() const {
    return coverageMode == "render_pipeline.module.ray_tracing.attribute.coverage_mode.layered";
}

bool BuiltInWorldOptions::stagedOpticalGuidesActive() const {
    return opticalGuides && stagedOpticalGuides;
}

bool BuiltInWorldOptions::isBuiltInDefaultPath(std::string_view shaderPackPath) {
    const std::string normalized = normalizePathForCompare(shaderPackPath);
    if (normalized.empty()) { return true; }
    for (const auto candidate : kBuiltInAndRetiredPackPaths) {
        if (normalized == candidate) { return true; }
    }
    const std::string builtIn =
        normalizePathForCompare(ShaderPack::builtInShaderPackPath().lexically_normal().generic_string());
    if (!builtIn.empty() && normalized == builtIn) { return true; }
    if (!Renderer::folderPath.empty()) {
        for (const auto candidate : kBuiltInAndRetiredPackPaths) {
            const std::string resolved = normalizePathForCompare(
                (Renderer::folderPath / std::filesystem::path(candidate)).lexically_normal().generic_string());
            if (normalized == resolved) { return true; }
        }
    }
    return false;
}

bool BuiltInWorldOptions::isBuiltInDefaultSelected(const std::vector<std::string> &attributeKVs) {
    return isBuiltInDefaultPath(findRequestedPackPath(attributeKVs));
}

BuiltInWorldOptions BuiltInWorldOptions::fromAttributes(const std::vector<std::string> &attributeKVs,
                                                        std::string language) {
    return fromPackPath(ShaderPack::builtInShaderPackPath(), attributeKVs, std::move(language));
}

BuiltInWorldOptions BuiltInWorldOptions::fromPackPath(const std::filesystem::path &packZipOrDir,
                                                      const std::vector<std::string> &attributeKVs,
                                                      std::string language) {
    BuiltInWorldOptions options;
    options.language = language.empty() ? "en_us" : std::move(language);

    std::string error;
    options.packRoot = ShaderPackLoader::extractBuiltInPackRoot(packZipOrDir, error);
    if (options.packRoot.empty()) { throw std::runtime_error("Failed to prepare built-in shader root: " + error); }

    options.attributeSpecs = ShaderPackLoader::loadAttributesFromRoot(options.packRoot);
    for (const auto &spec : options.attributeSpecs) { options.staticAttributes[spec.name] = spec.defaultValue; }

    for (size_t i = 0; i + 1 < attributeKVs.size(); i += 2) {
        options.staticAttributes[attributeKVs[i]] = attributeKVs[i + 1];
    }

    // full PT always enables optical reconstruction guides on the built-in path.
    options.staticAttributes[std::string(kAttrPrefix) + "optical_guides"] = "render_pipeline.true";
    options.staticAttributes[std::string(kAttrPrefix) + "staged_optical_guides"] = "render_pipeline.true";

    auto getAttr = [&](std::string_view suffix, std::string_view fallback = "") -> std::string_view {
        const auto iter = options.staticAttributes.find(std::string(kAttrPrefix) + std::string(suffix));
        if (iter == options.staticAttributes.end()) return fallback;
        return iter->second;
    };

    options.useJitter = parseBoolAttr(getAttr("use_jitter", "render_pipeline.true"));
    options.useSharc = parseBoolAttr(getAttr("use_sharc", "render_pipeline.true"));
    options.sharcDebugMode = parseSharcDebugMode(getAttr("sharc_debug_mode", "off"));

    try {
        options.sharcSceneScale = std::max(0.001f, std::stof(std::string(getAttr("sharc_scene_scale", "64.0"))));
    } catch (...) { options.sharcSceneScale = 64.0f; }
    try {
        options.sharcAccumulationFrameNum = std::max(
            1u,
            static_cast<uint32_t>(std::max(0, std::stoi(std::string(getAttr("sharc_accumulation_frame_num", "64"))))));
    } catch (...) { options.sharcAccumulationFrameNum = 64; }
    try {
        options.sharcStaleFrameNumMax = std::max(
            8u,
            static_cast<uint32_t>(std::max(0, std::stoi(std::string(getAttr("sharc_stale_frame_num_max", "256"))))));
    } catch (...) { options.sharcStaleFrameNumMax = 256; }
    try {
        options.sharcUpdateDownsampleFactor = std::max(
            1u,
            static_cast<uint32_t>(std::max(0, std::stoi(std::string(getAttr("sharc_update_downsample_factor", "5"))))));
    } catch (...) { options.sharcUpdateDownsampleFactor = 5; }

    options.coverageMode =
        std::string(getAttr("coverage_mode", "render_pipeline.module.ray_tracing.attribute.coverage_mode.stochastic"));
    options.cloudMode =
        std::string(getAttr("cloud_mode", "render_pipeline.module.ray_tracing.attribute.cloud_mode.vanilla"));
    options.volumetricCloudTemporal =
        parseBoolAttr(getAttr("volumetric_cloud_temporal_accumulation", "render_pipeline.false"));
    options.opticalGuides = parseBoolAttr(getAttr("optical_guides", "render_pipeline.true"));
    options.stagedOpticalGuides = parseBoolAttr(getAttr("staged_optical_guides", "render_pipeline.true"));

    options.shaderDefinitions =
        ShaderPackLoader::buildAttributeDefinitions(options.attributeSpecs, options.staticAttributes);
    return options;
}

std::string BuiltInWorldOptions::attributesJson(const std::vector<std::string> &attributes,
                                                const std::string &language) {
    json result = json::object();
    result["attributes"] = json::array();
    result["translations"] = json::object();

    const std::string shaderPackPath = findRequestedPackPath(attributes);
    if (isBuiltInDefaultPath(shaderPackPath)) {
        std::string error;
        const std::filesystem::path rootPath =
            ShaderPackLoader::extractBuiltInPackRoot(ShaderPack::builtInShaderPackPath(), error);
        if (rootPath.empty()) return result.dump();

        try {
            const auto specs = ShaderPackLoader::loadAttributesFromRoot(rootPath);
            const auto translations = ShaderPackLoader::loadTranslationsFromRoot(rootPath, language);
            for (const auto &attribute : specs) {
                result["attributes"].push_back({
                    {"name", attribute.name},
                    {"type", attribute.type},
                    {"default_value", attribute.defaultValue},
                });
            }
            for (const auto &[key, value] : translations) { result["translations"][key] = value; }
        } catch (...) {}
        return result.dump();
    }

    ShaderPackLoader::LoadResult loadResult =
        ShaderPackLoader::loadStrict(std::filesystem::path(shaderPackPath), language);
    std::string contractError;
    if (!loadResult.success || !ShaderPackLoader::validateAlgorithmContract(loadResult.shaderPack, contractError)) {
        return attributesJson({}, language);
    }

    for (const auto &attribute : loadResult.shaderPack.attributes) {
        result["attributes"].push_back({
            {"name", attribute.name},
            {"type", attribute.type},
            {"default_value", attribute.defaultValue},
        });
    }
    for (const auto &[key, value] : loadResult.shaderPack.translations) { result["translations"][key] = value; }
    return result.dump();
}

} // namespace mcvr::world
