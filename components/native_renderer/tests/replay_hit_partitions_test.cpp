#include <nlohmann/json.hpp>
#include "core/render/replay_hit_partitions.hpp"
#include <stdexcept>
using Json = nlohmann::json;
static void require(bool value) {
    if (!value) throw std::runtime_error("Replay canonical partition");
}
int main() {
    Json m{{"blases", Json::array({Json::array({1, 2, 3, 4})})},
           {"blas_flags", {9}},
           {"instances", Json::array({{{"blas", 0}, {"custom", 0}, {"sbt", 0}, {"mask", 1}, {"flags", 0}},
                                      {{"blas", 0}, {"custom", 1}, {"sbt", 0}, {"mask", 2}, {"flags", 0}}})},
           {"hit_groups", {"shadow", "default", "text", "text_intensity", "default"}},
           {"offsets", {100, 200}},
           {"sample_keys", {{7, 8}, {9, 10}}}};
    mcvr::partitionReplayHitGroups(m);
    require(m["blases"].size() == 3 && m["instances"].size() == 6);
    require(m["blases"][1] == Json::array({2, 3}));
    require(m["offsets"] == Json::array({100, 200, 101, 103, 201, 203}));
    require(m["sample_keys"][4] == Json::array({9, 10}));
    require(m["instances"][1]["custom"] == 2 && m["instances"][4]["blas"] == 1);
    for (const auto &i : m["instances"]) {
        const auto &geometry = m["blases"].at(i["blas"].get<size_t>());
        const auto sbt = i["sbt"].get<size_t>();
        const auto group = mcvr::hitgroups::builtinIndex(m["hit_groups"][sbt + 1].get<std::string>());
        for (size_t g = 0; g < geometry.size(); ++g)
            require(mcvr::hitgroups::builtinIndex(m["hit_groups"][sbt + 1 + g].get<std::string>()) == group);
    }
    auto invalid = m;
    invalid["hit_groups"] = Json::array();
    bool rejected = false;
    try {
        mcvr::partitionReplayHitGroups(invalid);
    } catch (const std::exception &) { rejected = true; }
    require(rejected);
}
