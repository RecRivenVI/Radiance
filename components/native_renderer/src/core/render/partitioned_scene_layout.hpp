#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <glm/glm.hpp>

namespace mcvr {
inline glm::dvec3 sectionReferenceOrigin(glm::dvec3 camera) {
    return glm::floor(camera / 256.0) * 256.0;
}

// Static addresses occupy a reserved prefix. Dense TLAS order is independent of
// instanceCustomIndex; vacant resident slots never require dummy TLAS geometry.
struct PartitionedSceneLayout {
    uint32_t staticGeometries = 0, staticInstances = 0;
    static uint32_t capacity(uint32_t count) {
        if (count >= (1u << 23u)) throw std::length_error("Static scene capacity exhausted");
        return count ? std::bit_ceil(std::max(4096u, count)) : 0;
    }
    void reserve(uint32_t geometries, uint32_t instances) {
        if (geometries > staticGeometries) staticGeometries = capacity(geometries);
        if (instances > staticInstances) staticInstances = capacity(instances);
    }
    uint32_t geometry(uint32_t old, uint32_t staticFirst, uint32_t staticCount) const {
        if (old >= staticFirst && old - staticFirst < staticCount) return old - staticFirst;
        const uint64_t value = uint64_t(staticGeometries) + old - (old >= staticFirst ? staticCount : 0);
        if (value >= (1u << 24u)) throw std::length_error("Partitioned geometry index exhausted");
        return uint32_t(value);
    }
    uint32_t instance(uint32_t old, uint32_t staticFirst, uint32_t staticCount) const {
        if (old >= staticFirst && old - staticFirst < staticCount) return old - staticFirst;
        const uint64_t value = uint64_t(staticInstances) + old - (old >= staticFirst ? staticCount : 0);
        if (value >= (1u << 24u)) throw std::length_error("Partitioned instance index exhausted");
        return uint32_t(value);
    }
};
} // namespace mcvr
