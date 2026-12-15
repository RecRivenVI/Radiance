#include "core/render/modules/world/shader_pack/shader_pack.hpp"
#include "core/world_pipeline/world_options.hpp"
#include <nlohmann/json.hpp>

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

namespace {

void writeFile(const fs::path &path, const std::string &content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
}

fs::path createMinimalExternalPack(const fs::path &dir,
                                   const std::string &radianceJson,
                                   const std::string &extraPassOut = "out:radiance") {
    std::error_code ec;
    fs::remove_all(dir, ec);
    writeFile(dir / "world/world.rgen", "#version 460\nvoid main() {}\n");
    writeFile(dir / "world/default.rchit", "#version 460\nvoid main() {}\n");
    writeFile(dir / "world/world.rmiss", "#version 460\nvoid main() {}\n");
    writeFile(
        dir / "configs.json",
        std::string("{\n") + radianceJson +
            "  \"supports_compact_geometry\": true,\n"
            "  \"passes\": [\n"
            "    {\n"
            "      \"type\": \"ray_tracing\",\n"
            "      \"name\": \"world\",\n"
            "      \"rgen\": \"world/world.rgen\",\n"
            "      \"default_hit_group\": \"default\",\n"
            "      \"outputs\": {\"images\": [\"" +
            extraPassOut +
            "\"]},\n"
            "      \"hit_groups\": {\"default\": {\"type\": \"triangle\", \"shaders\": {\"rchit\": \"world/default.rchit\"}}},\n"
            "      \"miss\": [{\"name\": \"world\", \"shader\": \"world/world.rmiss\"}]\n"
            "    }\n"
            "  ]\n"
            "}\n");
    return dir;
}

std::string validRadianceBlock(std::string coordinateSpace = "world_camera_relative",
                               std::string stage = "world_path_tracing",
                               int version = 1) {
    return "  \"radiance\": {\n"
           "    \"shader_pack\": true,\n"
           "    \"display_name\": \"Test External\",\n"
           "    \"contract_version\": " +
           std::to_string(version) +
           ",\n"
           "    \"stage\": \"" +
           stage +
           "\",\n"
           "    \"capabilities\": {\"compact_geometry\": true, \"distant_lod_materials\": false, \"near_field_mask_generation\": false, \"requires_emission\": false, \"optical_guides\": false, \"sharc\": false},\n"
           "    \"contract\": {\n"
           "      \"coordinate_space\": \"" +
           coordinateSpace +
           "\",\n"
           "      \"color_space\": \"linear_hdr_rec709\",\n"
           "      \"motion_vector_space\": \"uv_previous_minus_current\",\n"
           "      \"extent_policy\": \"reference_render_extent\",\n"
           "      \"sync_policy\": \"explicit_stage_barriers\",\n"
           "      \"fallback_policy\": \"preserve_active_or_default\"\n"
           "    }\n"
           "  },\n";
}

} // namespace

int main() {
    using V = ExpressionEvaluator::Variable;
    const std::vector<V> variables{{"RENDER_WIDTH", 1485}, {"ENABLE", 1}};
    assert(ExpressionEvaluator::evaluate("ceil(RENDER_WIDTH / 8)", variables) == 186);
    assert(ExpressionEvaluator::evaluate("if(ENABLE && RENDER_WIDTH >= 1e3, 2^3+4%3, 0)", variables) == 9);
    assert(ExpressionEvaluator::evaluate("1 + 2 * 3 == 7 && !false || false", {}) == 1);
    bool invalid = false;
    try {
        ExpressionEvaluator::evaluate("ceil(UNKNOWN)", variables);
    } catch (const std::runtime_error &) { invalid = true; }
    assert(invalid);

    const fs::path defaultDir(MCVR_DEFAULT_PACK_DIR);
    {
        std::ifstream input(defaultDir / "configs.json");
        const auto schema = nlohmann::json::parse(input);
        assert(!schema.contains("passes") && !schema.contains("execution") && !schema.contains("execution_post"));
        const auto options = mcvr::world::BuiltInWorldOptions::fromPackPath(defaultDir, {}, "en_us");
        assert(!options.attributeSpecs.empty() && options.attributeSpecs.size() == schema.at("attributes").size());
        const auto &capabilities = schema.at("radiance").at("capabilities");
        for (const auto *capability :
             {"compact_geometry", "distant_lod_materials", "near_field_mask_generation", "optical_guides", "sharc"})
            assert(capabilities.at(capability).get<bool>());
        // Built-in metadata is not an executable external graph. Keep external parsing strict.
        const auto external = ShaderPackLoader::loadStrict(defaultDir, "en_us");
        assert(!external.success && external.error.find("root.passes") != std::string::npos);
    }

    const fs::path tmpRoot = fs::temp_directory_path() / "mcvr_algorithm_pack_contract_test";
    {
        const fs::path okDir = createMinimalExternalPack(tmpRoot / "ok", validRadianceBlock());
        const auto loaded = ShaderPackLoader::loadStrict(okDir, "en_us");
        assert(loaded.success);
        std::string err;
        assert(ShaderPackLoader::validateAlgorithmContract(loaded.shaderPack, err));
    }
    {
        const fs::path badVersion = createMinimalExternalPack(
            tmpRoot / "bad_ver", validRadianceBlock("world_camera_relative", "world_path_tracing", 99));
        const auto loaded = ShaderPackLoader::loadStrict(badVersion, "en_us");
        assert(loaded.success);
        std::string err;
        assert(!ShaderPackLoader::validateAlgorithmContract(loaded.shaderPack, err));
    }
    {
        const fs::path badSpace = createMinimalExternalPack(tmpRoot / "bad_space", validRadianceBlock("object_space"));
        const auto loaded = ShaderPackLoader::loadStrict(badSpace, "en_us");
        assert(loaded.success);
        std::string err;
        assert(!ShaderPackLoader::validateAlgorithmContract(loaded.shaderPack, err));
    }
    {
        const fs::path badOut =
            createMinimalExternalPack(tmpRoot / "bad_out", validRadianceBlock(), "out:unknown_target");
        const auto loaded = ShaderPackLoader::loadStrict(badOut, "en_us");
        assert(loaded.success);
        std::string err;
        assert(!ShaderPackLoader::validateAlgorithmContract(loaded.shaderPack, err));
    }
    {
        const fs::path traversal = tmpRoot / "traversal";
        fs::remove_all(traversal);
        writeFile(tmpRoot / "outside.rgen", "#version 460\nvoid main() {}\n");
        writeFile(traversal / "world/default.rchit", "#version 460\nvoid main() {}\n");
        writeFile(traversal / "world/world.rmiss", "#version 460\nvoid main() {}\n");
        writeFile(
            traversal / "configs.json",
            std::string("{\n") + validRadianceBlock() +
                "  \"supports_compact_geometry\": true,\n"
                "  \"passes\": [{\"type\":\"ray_tracing\",\"name\":\"world\",\"rgen\":\"../outside.rgen\",\"default_hit_group\":\"default\",\"hit_groups\":{\"default\":{\"type\":\"triangle\",\"shaders\":{\"rchit\":\"world/default.rchit\"}}},\"miss\":[{\"name\":\"world\",\"shader\":\"world/world.rmiss\"}]}]\n}\n");
        const auto loaded = ShaderPackLoader::loadStrict(traversal, "en_us");
        assert(!loaded.success);
    }

    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    return 0;
}
