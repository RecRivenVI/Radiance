#pragma once
#include "core/render/hit_groups.hpp"
#include <map>
#include <tuple>

namespace mcvr {
// Normalize only the in-memory load plan. Original v2 manifests and blob hashes
// remain untouched. Geometry columns/contact proofs retain their original order.
template <class Json>
void partitionReplayHitGroups(Json &manifest) {
    const auto oldBlases = manifest.at("blases");
    const auto oldFlags = manifest.at("blas_flags");
    const auto oldInstances = manifest.at("instances");
    const auto oldGroups = manifest.at("hit_groups");
    auto blases = Json::array(), flags = Json::array(), instances = Json::array(), groups = Json::array();
    std::map<std::tuple<size_t, uint32_t, uint32_t>, size_t> models;
    for (const auto &old : oldInstances) {
        const size_t model = old.at("blas").template get<size_t>();
        const auto &geometry = oldBlases.at(model);
        const auto sbt = old.at("sbt").template get<uint32_t>();
        const auto custom = old.at("custom").template get<uint32_t>();
        const auto base = manifest.at("offsets").at(custom).template get<uint32_t>();
        for (uint32_t first = 0; first < geometry.size();) {
            const auto role = hitgroups::builtinRole(oldGroups.at(sbt + 1 + first).template get<std::string>());
            uint32_t end = first + 1;
            while (end < geometry.size() &&
                   hitgroups::builtinRole(oldGroups.at(sbt + 1 + end).template get<std::string>()) == role)
                ++end;
            const auto key = std::tuple(model, first, end);
            auto found = models.find(key);
            if (found == models.end()) {
                const auto index = blases.size();
                auto geos = Json::array();
                for (auto g = first; g < end; ++g) geos.push_back(geometry.at(g));
                blases.push_back(std::move(geos));
                flags.push_back(oldFlags.at(model));
                found = models.emplace(key, index).first;
            }
            auto instance = old;
            instance["blas"] = found->second;
            instance["sbt"] = groups.size();
            groups.push_back("shadow");
            for (auto g = first; g < end; ++g) groups.push_back(oldGroups.at(sbt + 1 + g));
            if (first) {
                const auto slot = manifest.at("offsets").size();
                if (slot >= (1u << 24u)) throw std::length_error("Replay custom index exhausted");
                instance["custom"] = slot;
                manifest["offsets"].push_back(base + first);
                if (manifest.contains("sample_keys")) {
                    auto sample = manifest.at("sample_keys").at(custom);
                    manifest["sample_keys"].push_back(std::move(sample));
                }
            }
            instances.push_back(std::move(instance));
            first = end;
        }
    }
    manifest["blases"] = std::move(blases);
    manifest["blas_flags"] = std::move(flags);
    manifest["instances"] = std::move(instances);
    manifest["hit_groups"] = std::move(groups);
}
} // namespace mcvr
