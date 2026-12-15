#pragma once
#include <cstdint>
#include "common/shared.hpp"
namespace mcvr::medium {
class Mesh;
}
#include "core/render/chunk_geometry_layout.hpp"
#include "core/render/material_faces.hpp"
#include "core/render/hit_groups.hpp"
#include "core/render/scene_metadata.hpp"
#include <array>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace vk {
class BLAS;
}

namespace mcvr {
struct ChunkBlasPartition {
    std::shared_ptr<vk::BLAS> blas;
    uint32_t firstGeometry = 0;
    uint32_t geometryCount = 0;
    uint8_t bucket = 0;
    uint64_t blasAddress = 0;
};

// One entry per published Chunk1, protected by the existing Chunks mutex. All
// referenced arrays are immutable after publication and kept alive by owner.
struct ChunkSceneKey {
    int64_t version = -1;
    uint32_t count = 0;
    // Publication invalidates the cache before replacing any partition list.
    // The immutable snapshot owns every partition; the key has no fixed BLAS cap.
    std::array<const void *, 11> resources{};
    bool operator==(const ChunkSceneKey &) const = default;
};

struct ChunkSceneMetadata {
    struct Partition {
        uint32_t firstGeometry = 0;
        uint32_t geometryCount = 0;
        bool forceOpaque = false;
        faces::ModelRules faces;
        std::shared_ptr<vk::BLAS> blas;
        uint64_t blasAddress = 0;
        Partition(uint32_t first,
                  uint32_t count,
                  bool opaque,
                  std::span<const uint32_t> flags,
                  std::shared_ptr<vk::BLAS> partitionBlas,
                  uint64_t partitionBlasAddress)
            : firstGeometry(first),
              geometryCount(count),
              forceOpaque(opaque),
              faces(flags),
              blas(std::move(partitionBlas)),
              blasAddress(partitionBlasAddress) {}

        VkGeometryInstanceFlagsKHR instanceFlags(const VkTransformMatrixKHR &transform) const {
            return faces.instanceFlags(transform) | (forceOpaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR : 0u);
        }
    };

    std::shared_ptr<void> owner;
    std::shared_ptr<const medium::Mesh> mediumMesh;
    std::vector<std::pair<const void *, uint64_t>> memoryFootprint;

    // Arena slices share a VkBuffer but not their lifetime or byte range.
    uint64_t accountStorage(auto &seen) const {
        uint64_t total = 0;
        for (const auto &[identity, bytes] : memoryFootprint)
            if (identity && seen.insert(identity).second) total += bytes;
        return total;
    }
    std::vector<Partition> partitions;
    std::vector<hitgroups::Id> groups;
    std::span<const uint64_t> indices, positions, materials;
    std::vector<vk::VertexFormat::InstanceAppearance> appearances;

    ChunkSceneMetadata(std::shared_ptr<void> retainedOwner,
                       uint32_t count,
                       std::span<const uint64_t> indexAddresses,
                       std::span<const uint64_t> positionAddresses,
                       std::span<const uint64_t> materialAddresses,
                       std::span<const std::string> names,
                       std::span<const uint32_t> materialFlags,
                       std::span<const ChunkBlasPartition> blasPartitions)
        : owner(std::move(retainedOwner)) {
        if (!owner || indexAddresses.size() < count || positionAddresses.size() < count ||
            materialAddresses.size() < count || materialFlags.size() < count)
            throw std::invalid_argument("Incomplete published chunk scene metadata");
        indices = indexAddresses.first(count);
        positions = positionAddresses.first(count);
        materials = materialAddresses.first(count);
        // The build publishes one partition even for a single unsplit mesh.
        if (blasPartitions.empty()) throw std::invalid_argument("Missing chunk BLAS partitions");
        partitions.reserve(blasPartitions.size());
        groups.reserve(count);
        appearances.resize(count);
        const auto fallbackGroup = hitgroups::intern("default");
        uint32_t covered = 0;
        for (const auto &part : blasPartitions) {
            if (!part.blas || !part.blasAddress) throw std::invalid_argument("Unpublished chunk BLAS partition");
            if (part.firstGeometry != covered || part.geometryCount == 0u || part.geometryCount > count - covered)
                throw std::invalid_argument("Invalid chunk BLAS partition range");
            covered += part.geometryCount;
            const auto sliceFlags = materialFlags.subspan(part.firstGeometry, part.geometryCount);
            const auto bucket = static_cast<chunkGeometry::ChunkTraversalBucket>(part.bucket);
            const bool forceOpaque = chunkGeometry::isOpaqueBucket(bucket);
            partitions.emplace_back(part.firstGeometry, part.geometryCount, forceOpaque, sliceFlags, part.blas,
                                    part.blasAddress);
            const auto &partRules = partitions.back().faces;
            for (uint32_t j = 0; j < part.geometryCount; ++j) {
                const uint32_t i = part.firstGeometry + j;
                groups.push_back(i < names.size() ? hitgroups::intern(names[i]) : fallbackGroup);
                vk::VertexFormat::InstanceAppearance appearance{};
                appearance.colorMultiply = glm::vec4(1.0f);
                appearance.colorReplace = glm::vec4(1.0f);
                appearance.fluidProgress = 1.0f;
                appearance.materialFlags = partRules.shaderFlags(materialFlags[i]);
                appearances[i] = appearance;
            }
        }
        if (covered != count) throw std::invalid_argument("Incomplete chunk BLAS partition coverage");
    }

    template <class Columns>
    void append(bool customTransform, Columns &out, std::vector<hitgroups::Id> *names = nullptr) const {
        if (names) names->insert(names->end(), groups.begin(), groups.end());
        const auto append = [](auto &target, const auto &values) {
            std::vector<typename std::decay_t<decltype(values)>::value_type> &column = target;
            column.insert(column.end(), values.begin(), values.end());
        };
        append(out.indices, indices);
        append(out.positions, positions);
        append(out.materials, materials);
        append(out.appearances, appearances);
        if (customTransform) {
            append(out.lastIndices, indices);
            append(out.lastPositions, positions);
        } else {
            std::vector<uint64_t> &lastIndices = out.lastIndices, &lastPositions = out.lastPositions;
            lastIndices.insert(lastIndices.end(), indices.size(), 0);
            lastPositions.insert(lastPositions.end(), positions.size(), 0);
        }
    }
};

class ChunkSceneCache {
    ChunkSceneKey key_{};
    std::shared_ptr<ChunkSceneMetadata> value_;
    uint64_t builds_ = 0;

  public:
    template <class Factory>
    const std::shared_ptr<ChunkSceneMetadata> &get(const ChunkSceneKey &key, Factory &&factory) {
        if (!value_ || !(key == key_)) {
            auto next = factory(); // Failure leaves the previous frame's owner intact.
            if (!next) throw std::invalid_argument("Missing chunk scene snapshot");
            value_ = std::move(next);
            key_ = key;
            ++builds_;
        }
        return value_;
    }
    void reset() noexcept {
        value_.reset();
    }
    uint64_t builds() const noexcept {
        return builds_;
    }
};

template <class Map, class Key>
glm::dmat4 previousChunkTransform(const Map &history, const Key &key, const glm::dmat4 &current, bool custom) {
    if (custom) {
        auto previous = history.find(key);
        if (previous != history.end()) return previous->second;
    }
    return current;
}
} // namespace mcvr
