#include "core/render/geometry_partitions.hpp"
#include <cassert>
#include <string>
#include <vector>

int main() {
    using namespace mcvr;
    const auto key = hitgroups::builtinRole;
    assert(modelPartitions({}, key).empty());
    const std::vector<std::string> aliases{"lightning", "beacon_beam", "crumbling"};
    auto single = modelPartitions(aliases, key);
    assert(single.size() == 1 && single[0].firstGeometry == 0 && single[0].geometryCount == 3);
    const std::vector<std::string> mixed{"default", "text", "text_intensity", "text_background", "default"};
    auto parts = modelPartitions(mixed, key);
    assert(parts.size() == 4);
    uint32_t covered = 0;
    for (const auto &part : parts) {
        assert(part.firstGeometry == covered && part.geometryCount);
        const auto group = key(mixed[covered]);
        for (uint32_t i = 0; i < part.geometryCount; ++i) assert(key(mixed[covered++]) == group);
    }
    assert(covered == mixed.size());
    // Unknown product layers use the built-in default without losing original
    // names, which an external adapter can still classify independently.
    const std::vector<std::string> external{"custom:a", "custom:b"};
    assert(modelPartitions(external, key).size() == 1);
    assert(modelPartitions(external, hitgroups::canonicalize).size() == 2);
}
