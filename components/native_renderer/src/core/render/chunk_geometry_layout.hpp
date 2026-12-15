#pragma once

#include "common/primitive_policy.hpp"
#include "common/render_abi.hpp"
#include "core/render/quad_topology.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <numeric>
#include <vector>

namespace mcvr::chunkGeometry {

enum class ChunkTraversalBucket : uint8_t {
    opaqueBack = 0,
    opaqueFront = 1,
    opaqueTwoSided = 2,
    nonOpaque = 3,
};

inline constexpr bool isOpaqueBucket(ChunkTraversalBucket bucket) {
    return bucket != ChunkTraversalBucket::nonOpaque;
}

struct PartitionRange {
    uint32_t first, count;
    uint8_t bucket;
};
struct Partitions {
    std::vector<uint32_t> order;
    std::vector<PartitionRange> ranges;
};

// Classify once before moving any geometry payload. Local geometry indices and
// metadata follow this same stable order; one canonical group adds no BLAS.
template <class CanonicalKey>
Partitions partition(std::span<const uint8_t> buckets,
                     std::span<const std::string> names,
                     bool splitBuckets,
                     CanonicalKey canonical) {
    if (buckets.size() != names.size() || buckets.size() > UINT32_MAX)
        throw std::invalid_argument("Incomplete chunk partition classification");
    Partitions result;
    if (buckets.empty()) return result;
    uint8_t uniform = buckets.front();
    for (auto bucket : buckets) {
        if (bucket > uint8_t(ChunkTraversalBucket::nonOpaque)) throw std::invalid_argument("Unknown traversal bucket");
        if (bucket != buckets.front()) uniform = uint8_t(ChunkTraversalBucket::nonOpaque);
    }
    std::vector<std::string_view> keys;
    keys.reserve(names.size());
    for (const auto &name : names) keys.push_back(canonical(name));
    result.order.resize(names.size());
    std::iota(result.order.begin(), result.order.end(), 0u);
    auto bucketOf = [&](uint32_t i) { return splitBuckets ? buckets[i] : uniform; };
    std::stable_sort(result.order.begin(), result.order.end(), [&](uint32_t a, uint32_t b) {
        return bucketOf(a) != bucketOf(b) ? bucketOf(a) < bucketOf(b) : keys[a] < keys[b];
    });
    for (uint32_t first = 0; first < result.order.size();) {
        const auto owner = result.order[first];
        uint32_t end = first + 1;
        while (end < result.order.size() && bucketOf(result.order[end]) == bucketOf(owner) &&
               keys[result.order[end]] == keys[owner])
            ++end;
        result.ranges.push_back({first, end - first, bucketOf(owner)});
        first = end;
    }
    return result;
}

inline constexpr uint32_t effectiveFaces(uint32_t materialFlags) {
    const uint32_t rawFaces = materialFlags & (mcvr::abi::FACE_BACK_BIT | mcvr::abi::FACE_FRONT_BIT);
    return (materialFlags & mcvr::abi::FACE_CLOCKWISE_BIT) != 0u ?
               ((rawFaces & mcvr::abi::FACE_BACK_BIT ? mcvr::abi::FACE_FRONT_BIT : 0u) |
                (rawFaces & mcvr::abi::FACE_FRONT_BIT ? mcvr::abi::FACE_BACK_BIT : 0u)) :
               rawFaces;
}

inline constexpr ChunkTraversalBucket
classifyChunkGeometry(uint32_t geometryType, uint32_t materialFlags, bool bilateral, bool backfaceView) {
    if (geometryType != mcvr::abi::GEOMETRY_WORLD_SOLID ||
        (materialFlags & (mcvr::abi::FACE_MEDIUM_BOUNDARY_BIT | mcvr::abi::FACE_SURFACE_LAYERS_BIT)) != 0u ||
        ((bilateral || backfaceView) && (materialFlags & mcvr::abi::FACE_PAIRED_BIT) != 0u))
        return ChunkTraversalBucket::nonOpaque;
    const uint32_t effective = effectiveFaces(materialFlags);
    if (!backfaceView && effective == mcvr::abi::FACE_BACK_BIT) return ChunkTraversalBucket::opaqueBack;
    if (!backfaceView && effective == mcvr::abi::FACE_FRONT_BIT) return ChunkTraversalBucket::opaqueFront;
    if (effective == 0u) return ChunkTraversalBucket::opaqueTwoSided;
    return ChunkTraversalBucket::nonOpaque;
}

// Returns true when an unsplit chunk would contaminate any opaque solid
// geometry into needing AnyHit under ModelRules (mixed facing, medium/paired poison).
inline bool chunkNeedsBlasSplit(std::span<const uint32_t> geometryTypes,
                                std::span<const uint32_t> materialFlags,
                                bool bilateral,
                                bool backfaceView) {
    if (geometryTypes.size() != materialFlags.size() || materialFlags.empty()) return false;
    uint32_t uniformFace = effectiveFaces(materialFlags.front());
    if (uniformFace != mcvr::abi::FACE_BACK_BIT && uniformFace != mcvr::abi::FACE_FRONT_BIT) {
        uniformFace = 0u;
    } else {
        for (uint32_t flags : materialFlags) {
            if ((flags & mcvr::abi::FACE_MEDIUM_BOUNDARY_BIT) != 0u || effectiveFaces(flags) != uniformFace) {
                uniformFace = 0u;
                break;
            }
        }
    }
    for (size_t g = 0; g < geometryTypes.size(); ++g) {
        if (geometryTypes[g] != mcvr::abi::GEOMETRY_WORLD_SOLID) continue;
        const uint32_t flags = materialFlags[g];
        if ((flags & (mcvr::abi::FACE_MEDIUM_BOUNDARY_BIT | mcvr::abi::FACE_SURFACE_LAYERS_BIT)) != 0u) continue;
        const bool pairedPoison = (bilateral || backfaceView) && (flags & mcvr::abi::FACE_PAIRED_BIT) != 0u;
        const bool facingPoison = effectiveFaces(flags) != 0u && (backfaceView || uniformFace == 0u);
        if (pairedPoison || facingPoison) return true;
    }
    return false;
}

template <class Vertex>
struct SplitPairedQuadsResult {
    bool split = false;
    std::vector<Vertex> unpairedVertices, pairedVertices;
    std::vector<uint32_t> unpairedIndices, pairedIndices;
    std::vector<uint32_t> pairedVertexFlags, pairedSheetPairs;
};

// Separates unpaired solid quads from paired thin-sheet quads inside a
// canonical 4-vertex / 6-index quad stream while keeping 4*q / 6*q invariants
// intact for ChunkBuildData::buildLightInfos().
template <class Vertex>
inline SplitPairedQuadsResult<Vertex> splitPairedSolidQuads(uint32_t geometryType,
                                                            uint32_t materialFlags,
                                                            std::span<const Vertex> vertices,
                                                            std::span<const uint32_t> indices,
                                                            std::span<const uint32_t> vertexFlags,
                                                            std::span<const uint32_t> sheetPairs) {
    SplitPairedQuadsResult<Vertex> result;
    if (geometryType != mcvr::abi::GEOMETRY_WORLD_SOLID ||
        (materialFlags & (mcvr::abi::FACE_MEDIUM_BOUNDARY_BIT | mcvr::abi::FACE_SURFACE_LAYERS_BIT)) != 0u ||
        (materialFlags & mcvr::abi::FACE_PAIRED_BIT) == 0u || vertexFlags.size() != vertices.size() ||
        vertices.empty() || vertices.size() % 4u != 0u || indices.size() != (vertices.size() / 4u) * 6u)
        return result;

    const size_t quadCount = vertices.size() / 4u;
    if (!sheetPairs.empty() && sheetPairs.size() != quadCount * 2u) return result;
    for (size_t q = 0; q < quadCount; ++q) {
        const size_t at = q * 6u;
        if (indices[at + 3u] != indices[at + 2u] || indices[at + 5u] != indices[at]) return result;
        const uint32_t vertexBase = static_cast<uint32_t>(q * 4u);
        for (size_t k = 0; k < 6u; ++k) {
            if (indices[at + k] < vertexBase || indices[at + k] >= vertexBase + 4u) return result;
        }
    }

    size_t pairedQuads = 0;
    for (size_t q = 0; q < quadCount; ++q) {
        const size_t at = q * 6u;
        const bool isPaired = (vertexFlags[indices[at]] & mcvr::topology::paired) != 0u ||
                              (vertexFlags[indices[at + 3u]] & mcvr::topology::paired) != 0u;
        if (isPaired) ++pairedQuads;
    }
    if (pairedQuads == 0u || pairedQuads == quadCount) return result;

    const size_t unpairedQuads = quadCount - pairedQuads;
    result.split = true;
    result.unpairedVertices.reserve(unpairedQuads * 4u);
    result.unpairedIndices.reserve(unpairedQuads * 6u);
    result.pairedVertices.reserve(pairedQuads * 4u);
    result.pairedIndices.reserve(pairedQuads * 6u);
    result.pairedVertexFlags.reserve(pairedQuads * 4u);
    if (!sheetPairs.empty()) result.pairedSheetPairs.reserve(pairedQuads * 2u);

    for (size_t q = 0; q < quadCount; ++q) {
        const size_t at = q * 6u;
        const uint32_t srcBase = static_cast<uint32_t>(q * 4u);
        const bool isPaired = (vertexFlags[indices[at]] & mcvr::topology::paired) != 0u ||
                              (vertexFlags[indices[at + 3u]] & mcvr::topology::paired) != 0u;
        auto &dstVerts = isPaired ? result.pairedVertices : result.unpairedVertices;
        auto &dstIdx = isPaired ? result.pairedIndices : result.unpairedIndices;
        const uint32_t dstBase = static_cast<uint32_t>(dstVerts.size());
        for (size_t c = 0; c < 4u; ++c) dstVerts.push_back(vertices[srcBase + c]);
        for (size_t k = 0; k < 6u; ++k) dstIdx.push_back(dstBase + (indices[at + k] - srcBase));
        if (isPaired) {
            for (size_t c = 0; c < 4u; ++c) result.pairedVertexFlags.push_back(vertexFlags[srcBase + c]);
            if (!sheetPairs.empty()) {
                result.pairedSheetPairs.push_back(sheetPairs[q * 2u]);
                result.pairedSheetPairs.push_back(sheetPairs[q * 2u + 1u]);
            }
        }
    }
    return result;
}

// Upload layout of one chunk-build batch. The batch packs all position, material and index
// streams into one transient staging buffer, but every chunk gets its own device-local streams
// (and its own BLAS storage), so unloading or replacing a chunk frees exactly its memory instead
// of pinning every buffer shared with the other chunks of the batch it was built in.

struct Geometry {
    uint64_t vertices = 0, indices = 0;
    uint64_t materialBytes = 0;
    bool compactPosition = false, narrowIndex = false;
};

struct Strides {
    uint64_t position = 0, material = 0, index = 0;
};

// Byte range in the shared staging buffer; the destination is offset 0 of the chunk's own buffer.
struct Copy {
    uint64_t stagingOffset = 0, bytes = 0;
};

struct Chunk {
    uint64_t vertexCount = 0, indexCount = 0;
    Copy positions, materials, indices;
    // Per geometry, in bytes, relative to the start of this chunk's own buffers.
    std::vector<uint64_t> positionOffsets, indexOffsets, materialOffsets;
};

struct Batch {
    std::vector<Chunk> chunks;
    uint64_t geometryCount = 0, vertexCount = 0, indexCount = 0;
    uint64_t positionBytes = 0, materialBytes = 0, indexBytes = 0;
    // Staging holds [all positions][all materials][all indices] in batch order.
    uint64_t stagingBytes = 0;
};

// Vulkan buffers cannot be empty; a chunk whose geometries carry no data still needs a handle.
inline uint64_t allocationBytes(uint64_t bytes) {
    return std::max<uint64_t>(bytes, 16);
}

// counts[c][g] describes geometry g of chunk c in the order the batch packs them.
inline Batch plan(std::span<const std::vector<Geometry>> counts, Strides strides) {
    if (strides.position == 0 || strides.material == 0 || strides.index == 0)
        throw std::invalid_argument("Chunk geometry strides must be nonzero");
    Batch batch;
    batch.chunks.resize(counts.size());
    for (size_t c = 0; c < counts.size(); ++c) {
        auto &chunk = batch.chunks[c];
        chunk.positionOffsets.reserve(counts[c].size());
        chunk.indexOffsets.reserve(counts[c].size());
        chunk.materialOffsets.reserve(counts[c].size());
        chunk.positions.stagingOffset = batch.positionBytes;
        chunk.indices.stagingOffset = batch.indexBytes;
        for (const auto &geometry : counts[c]) {
            chunk.positionOffsets.push_back(chunk.positions.bytes);
            chunk.indexOffsets.push_back(chunk.indices.bytes);
            chunk.materialOffsets.push_back(chunk.materials.bytes);
            chunk.vertexCount += geometry.vertices;
            chunk.indexCount += geometry.indices;
            chunk.positions.bytes += geometry.vertices * (geometry.compactPosition ? 12 : strides.position);
            // Odd numbers of 16-bit indices need a full final word for shader reads and copies.
            chunk.indices.bytes +=
                geometry.narrowIndex ? (geometry.indices + 1) / 2 * 4 : geometry.indices * strides.index;
            chunk.materials.bytes +=
                geometry.materialBytes ? geometry.materialBytes : geometry.vertices * strides.material;
        }
        chunk.materials.stagingOffset = batch.materialBytes;
        batch.geometryCount += counts[c].size();
        batch.vertexCount += chunk.vertexCount;
        batch.indexCount += chunk.indexCount;
        batch.positionBytes += chunk.positions.bytes;
        batch.materialBytes += chunk.materials.bytes;
        batch.indexBytes += chunk.indices.bytes;
    }
    const uint64_t materialBase = batch.positionBytes;
    const uint64_t indexBase = materialBase + batch.materialBytes;
    for (auto &chunk : batch.chunks) {
        chunk.materials.stagingOffset += materialBase;
        chunk.indices.stagingOffset += indexBase;
    }
    batch.stagingBytes = indexBase + batch.indexBytes;
    return batch;
}

} // namespace mcvr::chunkGeometry
