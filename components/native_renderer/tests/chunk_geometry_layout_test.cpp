#include "core/render/chunk_geometry_layout.hpp"
#include "core/render/hit_groups.hpp"

#include <stdexcept>
#include <vector>

using namespace mcvr::chunkGeometry;

namespace {
void require(bool value, const char *what) {
    if (!value) throw std::runtime_error(what);
}
} // namespace

int main() {
    auto canonical = mcvr::hitgroups::canonicalize;
    const auto mixed = partition(std::vector<uint8_t>{0, 0, 0}, std::vector<std::string>{"default", "text", "default"},
                                 false, canonical);
    require(mixed.ranges.size() == 2 && mixed.order == std::vector<uint32_t>{0, 2, 1},
            "mixed programs split with stable local geometry order");
    const auto same =
        partition(std::vector<uint8_t>{3, 3}, std::vector<std::string>{"lightning", "beacon_beam"}, false, canonical);
    require(same.ranges.size() == 1 && same.ranges.front().count == 2, "identical canonical group adds no BLAS");
    std::vector<uint8_t> manyBuckets;
    std::vector<std::string> manyNames;
    for (uint8_t bucket : {0, 1})
        for (auto name : mcvr::hitgroups::builtinNames) {
            manyBuckets.push_back(bucket);
            manyNames.emplace_back(name);
        }
    const auto many = partition(manyBuckets, manyNames, true, canonical);
    require(many.ranges.size() == 24 && many.order.size() == 24, "partition storage has no four-slot ceiling");
    bool incomplete = false;
    try {
        partition(std::vector<uint8_t>{0}, {}, true, canonical);
    } catch (const std::invalid_argument &) { incomplete = true; }
    require(incomplete && partition({}, {}, true, canonical).ranges.empty(), "incomplete and empty classifications");
    // Distinct strides so a position/material/index mix-up changes every offset.
    const Strides strides{16, 32, 4};
    const std::vector<std::vector<Geometry>> counts{
        {{3, 6}, {4, 6}}, // chunk 0: two geometries
        {},               // chunk 1: nothing to draw
        {{5, 9}},         // chunk 2
    };
    const auto batch = plan(counts, strides);
    require(batch.chunks.size() == 3, "one plan per chunk, including empty ones");
    require(batch.geometryCount == 3 && batch.vertexCount == 12 && batch.indexCount == 21, "batch totals");
    require(batch.stagingBytes == 12 * 16 + 12 * 32 + 21 * 4, "staging holds every stream once");

    const auto &first = batch.chunks[0];
    require(first.vertexCount == 7 && first.indexCount == 12, "chunk totals");
    require(first.positionOffsets == std::vector<uint64_t>{0, 48}, "geometry position offsets are chunk-relative");
    require(first.indexOffsets == std::vector<uint64_t>{0, 24}, "geometry index offsets are chunk-relative");
    require(first.positions.stagingOffset == 0 && first.positions.bytes == 7 * 16, "first positions");
    require(first.materials.stagingOffset == 12 * 16 && first.materials.bytes == 7 * 32, "first materials");
    require(first.indices.stagingOffset == 12 * 16 + 12 * 32 && first.indices.bytes == 12 * 4, "first indices");

    const auto &empty = batch.chunks[1];
    require(empty.vertexCount == 0 && empty.indexCount == 0 && empty.positionOffsets.empty(), "empty chunk");
    require(empty.positions.bytes == 0 && empty.materials.bytes == 0 && empty.indices.bytes == 0,
            "an empty chunk copies nothing");

    // A later chunk starts where the previous one ended in every stream, and its geometry
    // offsets restart at zero because it owns separate buffers.
    const auto &last = batch.chunks[2];
    require(last.positionOffsets == std::vector<uint64_t>{0} && last.indexOffsets == std::vector<uint64_t>{0},
            "offsets restart per chunk");
    require(last.positions.stagingOffset == 7 * 16 && last.positions.bytes == 5 * 16, "last positions");
    require(last.materials.stagingOffset == 12 * 16 + 7 * 32 && last.materials.bytes == 5 * 32, "last materials");
    require(last.indices.stagingOffset == 12 * 16 + 12 * 32 + 12 * 4 && last.indices.bytes == 9 * 4, "last indices");

    // The copies tile the staging buffer exactly: no gaps, no overlap, nothing past the end.
    uint64_t covered = 0;
    for (const auto &chunk : batch.chunks)
        covered += chunk.positions.bytes + chunk.materials.bytes + chunk.indices.bytes;
    require(covered == batch.stagingBytes, "copies cover staging exactly once");
    require(last.indices.stagingOffset + last.indices.bytes == batch.stagingBytes, "last copy ends at staging end");

    require(allocationBytes(0) > 0 && allocationBytes(4096) == 4096, "allocation size is never zero");
    require(plan({}, strides).stagingBytes == 0, "empty batch");
    const std::vector<std::vector<Geometry>> encodedCounts{{{20, 30, 128}, {7, 9, 0}}, {{16, 24, 256}}};
    const auto encoded = plan(encodedCounts, strides);
    require(encoded.chunks[0].materialOffsets == std::vector<uint64_t>{0, 128}, "mixed dictionary/raw offsets");
    require(encoded.chunks[1].materialOffsets == std::vector<uint64_t>{0}, "dictionary resets per owner");
    require(encoded.materialBytes == 128 + 7 * 32 + 256, "variable material bytes");
    require(encoded.chunks[1].materials.stagingOffset == 43 * 16 + 128 + 7 * 32, "dictionary upload source");
    require(encoded.stagingBytes == 43 * 16 + encoded.materialBytes + 63 * 4, "variable staging streams exactly tile");

    const auto compact = plan(std::vector<std::vector<Geometry>>{{{3, 3, 0, true, true}, {4, 6}}}, strides);
    require(compact.positionBytes == 3 * 12 + 4 * 16 && compact.indexBytes == 8 + 6 * 4, "mixed stream formats");
    require(compact.chunks.front().positionOffsets[1] == 36 && compact.chunks.front().indexOffsets[1] == 8,
            "compact streams preserve next geometry alignment and pad odd index counts");

    bool rejected = false;
    try {
        (void)plan(counts, {0, 32, 4});
    } catch (const std::invalid_argument &) { rejected = true; }
    require(rejected, "zero strides are rejected");

    require(classifyChunkGeometry(mcvr::abi::GEOMETRY_WORLD_SOLID, mcvr::abi::FACE_BACK_BIT, true, false) ==
                ChunkTraversalBucket::opaqueBack,
            "solid back-culled geometry classifies to opaqueBack");
    require(classifyChunkGeometry(mcvr::abi::GEOMETRY_WORLD_SOLID, mcvr::abi::FACE_FRONT_BIT, true, false) ==
                ChunkTraversalBucket::opaqueFront,
            "solid front-culled geometry classifies to opaqueFront");
    require(classifyChunkGeometry(mcvr::abi::GEOMETRY_WORLD_SOLID,
                                  mcvr::abi::FACE_BACK_BIT | mcvr::abi::FACE_CLOCKWISE_BIT, true,
                                  false) == ChunkTraversalBucket::opaqueFront,
            "clockwise back bit flips effective facing to opaqueFront");
    require(classifyChunkGeometry(mcvr::abi::GEOMETRY_WORLD_SOLID, 0u, true, false) ==
                ChunkTraversalBucket::opaqueTwoSided,
            "two-sided solid geometry classifies to opaqueTwoSided");
    require(classifyChunkGeometry(mcvr::abi::GEOMETRY_WORLD_SOLID, mcvr::abi::FACE_BACK_BIT, true, true) ==
                ChunkTraversalBucket::nonOpaque,
            "backfaceView forces solid facing geometry into nonOpaque");
    require(classifyChunkGeometry(mcvr::abi::GEOMETRY_WORLD_SOLID,
                                  mcvr::abi::FACE_BACK_BIT | mcvr::abi::FACE_MEDIUM_BOUNDARY_BIT, true,
                                  false) == ChunkTraversalBucket::nonOpaque,
            "mediumBoundary keeps geometry in nonOpaque");
    require(classifyChunkGeometry(mcvr::abi::GEOMETRY_WORLD_SOLID,
                                  mcvr::abi::FACE_BACK_BIT | mcvr::abi::FACE_PAIRED_BIT, true,
                                  false) == ChunkTraversalBucket::nonOpaque,
            "paired solid geometry stays in nonOpaque when bilateral");
    require(classifyChunkGeometry(mcvr::abi::GEOMETRY_WORLD_TRANSPARENT, mcvr::abi::FACE_BACK_BIT, true, false) ==
                ChunkTraversalBucket::nonOpaque,
            "non-solid geometry always stays nonOpaque");

    struct TestVertex {
        uint32_t id = 0;
    };
    const uint32_t solidPaired = mcvr::abi::FACE_BACK_BIT | mcvr::abi::FACE_PAIRED_BIT;
    std::vector<TestVertex> verts(40);
    for (uint32_t i = 0; i < 40; ++i) verts[i].id = i + 100u;
    std::vector<uint32_t> idx;
    for (uint32_t q = 0; q < 10; ++q) {
        const uint32_t b = q * 4u;
        idx.insert(idx.end(), {b, b + 1u, b + 2u, b + 2u, b + 3u, b});
    }
    std::vector<uint32_t> vflags(40, 0u);
    vflags[28] = mcvr::topology::paired; // quad 7 leading corner
    std::vector<uint32_t> spairs(20, 0u);
    spairs[14] = 9u;
    spairs[15] = 9u;
    const auto split =
        splitPairedSolidQuads<TestVertex>(mcvr::abi::GEOMETRY_WORLD_SOLID, solidPaired, verts, idx, vflags, spairs);
    require(split.split, "mixed unpaired/paired solid quads must split");
    require(split.unpairedVertices.size() == 36u && split.unpairedIndices.size() == 54u, "9 unpaired quads");
    require(split.pairedVertices.size() == 4u && split.pairedIndices.size() == 6u, "1 paired quad");
    require(split.pairedVertices[0].id == 128u && split.pairedVertexFlags == std::vector<uint32_t>{1u, 0u, 0u, 0u} &&
                split.pairedSheetPairs == std::vector<uint32_t>{9u, 9u},
            "paired attributes and vertex order preserved");
    require(split.unpairedIndices[53] == 32u && split.pairedIndices == std::vector<uint32_t>{0u, 1u, 2u, 2u, 3u, 0u},
            "canonical 4v/6i quad expansion preserved in both splits");
    std::vector<uint32_t> allZeroFlags(40, 0u);
    require(
        !splitPairedSolidQuads<TestVertex>(mcvr::abi::GEOMETRY_WORLD_SOLID, solidPaired, verts, idx, allZeroFlags, {})
             .split,
        "all-unpaired does not split");
    std::vector<uint32_t> allPairedFlags(40, mcvr::topology::paired);
    require(
        !splitPairedSolidQuads<TestVertex>(mcvr::abi::GEOMETRY_WORLD_SOLID, solidPaired, verts, idx, allPairedFlags, {})
             .split,
        "all-paired does not split");

    require(!chunkNeedsBlasSplit(std::vector<uint32_t>{mcvr::abi::GEOMETRY_WORLD_SOLID},
                                 std::vector<uint32_t>{mcvr::abi::FACE_BACK_BIT}, true, false),
            "pure opaque back-culled solid does not need BLAS split");
    require(
        !chunkNeedsBlasSplit(std::vector<uint32_t>{mcvr::abi::GEOMETRY_WORLD_SOLID, mcvr::abi::GEOMETRY_WORLD_SOLID},
                             std::vector<uint32_t>{mcvr::abi::FACE_BACK_BIT, mcvr::abi::FACE_BACK_BIT}, true, false),
        "uniform back-culled solid + back-culled cutout does not need BLAS split");
    require(chunkNeedsBlasSplit(std::vector<uint32_t>{mcvr::abi::GEOMETRY_WORLD_SOLID, mcvr::abi::GEOMETRY_WORLD_SOLID},
                                std::vector<uint32_t>{mcvr::abi::FACE_BACK_BIT, 0u}, true, false),
            "back-culled solid + two-sided cutout needs BLAS split");
    require(chunkNeedsBlasSplit(
                std::vector<uint32_t>{mcvr::abi::GEOMETRY_WORLD_SOLID, mcvr::abi::GEOMETRY_WORLD_TRANSPARENT},
                std::vector<uint32_t>{mcvr::abi::FACE_BACK_BIT, mcvr::abi::FACE_MEDIUM_BOUNDARY_BIT}, true, false),
            "back-culled solid + translucent needs BLAS split");
    require(chunkNeedsBlasSplit(std::vector<uint32_t>{mcvr::abi::GEOMETRY_WORLD_SOLID},
                                std::vector<uint32_t>{mcvr::abi::FACE_BACK_BIT | mcvr::abi::FACE_PAIRED_BIT}, true,
                                false),
            "paired solid under bilateral needs BLAS split");
    return 0;
}
