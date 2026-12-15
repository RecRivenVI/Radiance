#pragma once

#include "core/render/hit_groups.hpp"
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace vk {
class BLAS;
}
namespace mcvr {
struct ModelBlasPartition {
    std::shared_ptr<vk::BLAS> blas;
    uint32_t firstGeometry = 0, geometryCount = 0;
};

// Keep metadata and medium-contact geometry indices in original order. A
// contiguous canonical run owns one BLAS; an entirely single-group model always
// owns exactly one. No per-frame permutation or geometry remap lookup is needed.
template <class CanonicalKey>
std::vector<ModelBlasPartition> modelPartitions(std::span<const std::string> names, CanonicalKey key) {
    if (names.size() > UINT32_MAX) throw std::length_error("Too many model geometries");
    std::vector<ModelBlasPartition> result;
    for (uint32_t first = 0; first < names.size();) {
        const auto group = key(names[first]);
        uint32_t end = first + 1;
        while (end < names.size() && key(names[end]) == group) ++end;
        result.push_back({{}, first, end - first});
        first = end;
    }
    return result;
}
} // namespace mcvr
