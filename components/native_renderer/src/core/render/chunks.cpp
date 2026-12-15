#include "core/diagnostics/frame_profile.hpp"
#include "core/render/chunk_trace.hpp"
#include "core/render/section_handoff_state.hpp"
#include "core/render/material_faces.hpp"
#include "core/render/geometry_topology.hpp"
#include "core/diagnostics/geometry_audit.hpp"
#include "core/render/chunk_scheduling.hpp"
#include "core/render/chunk_geometry_layout.hpp"
#include "core/render/compact_material.hpp"
#include "core/render/material_palette.hpp"
#include "core/render/chunks.hpp"
#include "core/render/geometry_partitions.hpp"
#include "core/diagnostics/scene_replay.hpp"
#include "core/render/medium_contact_mesh.hpp"
#include "core/render/chunk_build_submission.hpp"
#include "core/failure_state.hpp"

#include "core/diagnostics/alloc_trace.hpp"
#include "core/diagnostics/device_loss_trace.hpp"
#include "core/render/buffers.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/vulkan/buffer_arena.hpp"
#include "core/vulkan/staging_ring.hpp"
#include "core/vulkan/vertex.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>

struct mcvr::ChunkBufferArenas {
    static constexpr VkBufferUsageFlags materialUsage =
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    static constexpr VkBufferUsageFlags geometryUsage =
        materialUsage | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    static constexpr VkBufferUsageFlags blasUsage =
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR;
    static constexpr VkDeviceSize geometryPage = 32 * 1024 * 1024;
    static constexpr VkDeviceSize blasPage = 64 * 1024 * 1024;

    ChunkBufferArenas(const std::shared_ptr<vk::VMA> &vma,
                      const std::shared_ptr<vk::Device> &device,
                      bool smallFirstPage)
        : positions(vma, device, geometryUsage, 16, smallFirstPage ? geometryPage / 4 : geometryPage, geometryPage),
          materials(vma, device, materialUsage, 16, smallFirstPage ? geometryPage / 4 : geometryPage, geometryPage),
          indices(vma, device, geometryUsage, 16, smallFirstPage ? geometryPage / 4 : geometryPage, geometryPage),
          accelerationStructures(vma, device, blasUsage, 256, smallFirstPage ? blasPage / 4 : blasPage, blasPage),
          compactedStructures(vma, device, blasUsage, 256, blasPage / 4, blasPage) {}

    vk::DeviceBufferArena positions, materials, indices, accelerationStructures, compactedStructures;
};

namespace {
void profileBatch(ChunkBuildDataBatch &batch, const char *event, uint64_t value) {
    if (!mcvr::profile::enabled()) return;
    if (!batch.profileBatchId) batch.profileBatchId = mcvr::profile::now();
    mcvr::profile::emit(mcvr::profile::frame, 5, event, batch.profileBatchId, value);
}

struct ChunkPerformanceStats {
    std::atomic<uint64_t> buildInputCount{0};
    std::atomic<uint64_t> buildInputCpuNs{0};
    std::atomic<uint64_t> batchBuildCount{0};
    std::atomic<uint64_t> batchBuildCpuNs{0};
    std::atomic<uint64_t> batchSubmitCount{0};
    std::atomic<uint64_t> batchSubmitCpuNs{0};
    std::atomic<uint64_t> batchCompleteCount{0};
    std::atomic<uint64_t> batchQueueGpuWallNs{0};
    std::atomic<uint64_t> batchGpuSamples{0}, batchGpuNs{0};
    std::atomic<uint64_t> batchGpuPeakNs{0}, batchGpuOver2ms{0};
    std::atomic<uint64_t> unpublishedRelocations{0};
    std::atomic<uint64_t> stagedRelocations{0};
    std::atomic<uint64_t> stagedPublishedRelocations{0};
    std::atomic<uint64_t> unpublishedInvalidations{0};
    std::atomic<uint64_t> materialRawBytes{0}, materialStoredBytes{0}, materialPackCpuNs{0};
    std::atomic<uint64_t> compactedSections{0}, compactedBytes{0};
};

ChunkPerformanceStats chunkPerformance;
const bool chunkPerformanceEnabled = std::getenv("RADIANCE_CHUNK_PERF") != nullptr;
const bool staticBlas = [] {
    const auto *value = std::getenv("RADIANCE_STATIC_BLAS");
    return value == nullptr || std::string_view(value) != "0";
}();

enum class Flow { initial, update, replaceQueued, admitted, complete, published, held, stale, empty, relocated, count };
constexpr const char *flowNames[]{"chunk.input.initial", "chunk.input.update",  "chunk.input.replace-queued",
                                  "chunk.admitted",      "chunk.gpu-completed", "chunk.published",
                                  "chunk.publish-held",  "chunk.stale",         "chunk.empty",
                                  "chunk.relocated"};
std::array<std::atomic<uint64_t>, size_t(Flow::count)> flowCounts{};
std::atomic<uint64_t> flowPublishNs{0}, flowPublishMaxNs{0};
void noteFlow(Flow event, uint64_t count = 1) {
    if (mcvr::profile::flowAuditEnabled()) flowCounts[size_t(event)].fetch_add(count, std::memory_order_relaxed);
}

// Worker events are drained into the next render-frame interval, not falsely attributed
// to the frame that originally requested them. The first interval of a capture is partial.
void drainFlow() {
    if (!mcvr::profile::flowAuditEnabled()) return;
    static uint64_t observedEpoch = 0;
    const auto epoch = mcvr::profile::epoch.load();
    const bool cold = observedEpoch != epoch;
    observedEpoch = epoch;
    for (size_t i = 0; i < flowCounts.size(); ++i) {
        const auto count = flowCounts[i].exchange(0);
        if (!cold) mcvr::profile::emit(mcvr::profile::frame, 5, flowNames[i], count, 0);
    }
    const auto sum = flowPublishNs.exchange(0), maximum = flowPublishMaxNs.exchange(0);
    if (!cold) {
        mcvr::profile::emit(mcvr::profile::frame, 6, "chunk.enqueue-to-publish.sum", sum, sum);
        mcvr::profile::emit(mcvr::profile::frame, 6, "chunk.enqueue-to-publish.max", maximum, maximum);
    }
}

uint64_t elapsedNs(std::chrono::steady_clock::time_point start) {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
}

// Diagnostics only (RADIANCE_CHUNK_CENSUS=1): weak references to every device buffer a chunk batch
// creates, with the section and version it was built for, so the census can find memory that
// outlives both its published slot and its build batch.
template <class Chunk>
std::array<vk::DeviceBufferArena::Slice, 4> chunkStorage(const Chunk &chunk) {
    return {chunk.indexBuffer, chunk.positionBuffer, chunk.materialBuffer,
            vk::DeviceBufferArena::Slice{chunk.lightBuffer, 0, chunk.lightBuffer ? chunk.lightBuffer->size() : 0}};
}

struct TrackedChunkBuffer {
    std::weak_ptr<vk::DeviceLocalBuffer> buffer;
    VkDeviceSize offset, size;
    int64_t id, version;
};
const bool chunkCensusEnabled = [] {
    const char *value = std::getenv("RADIANCE_CHUNK_CENSUS");
    return value && std::string_view(value) == "1";
}();
std::mutex trackedChunkBuffersMutex;
std::vector<TrackedChunkBuffer> trackedChunkBuffers;

void trackChunkBuffer(const vk::DeviceBufferArena::Slice &slice, int64_t id, int64_t version) {
    if (!chunkCensusEnabled || !slice) return;
    std::lock_guard lock(trackedChunkBuffersMutex);
    trackedChunkBuffers.push_back({slice.buffer, slice.offset, slice.size, id, version});
}
} // namespace

struct LightData {
    glm::vec4 p0Area;
    glm::vec4 p1;
    glm::vec4 p2;
    glm::vec4 p3;
    glm::vec4 normal;
    glm::vec4 radiance;
    glm::vec4 sourceIDData;
};
static_assert(sizeof(LightData) == sizeof(glm::vec4) * 7);

static uint64_t hashCombine64(uint64_t seed, uint64_t value) {
    seed ^= value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
    return seed;
}

static float packUintBits(uint32_t value) {
    float packed = 0.0f;
    std::memcpy(&packed, &value, sizeof(uint32_t));
    return packed;
}

static float triangleArea(const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c) {
    return 0.5f * glm::length(glm::cross(b - a, c - a));
}

static float cross2D(const glm::vec2 &a, const glm::vec2 &b) {
    return a.x * b.y - a.y * b.x;
}

static void clipUvPolygonAgainstEdge(
    const std::vector<glm::vec2> &input, std::vector<glm::vec2> &output, int axis, float value, bool keepGreater) {
    output.clear();
    if (input.empty()) { return; }

    auto coordinate = [&](const glm::vec2 &uv) -> float { return axis == 0 ? uv.x : uv.y; };
    auto inside = [&](const glm::vec2 &uv) -> bool {
        return keepGreater ? coordinate(uv) >= value : coordinate(uv) <= value;
    };
    auto intersect = [&](const glm::vec2 &a, const glm::vec2 &b) -> glm::vec2 {
        float delta = coordinate(b) - coordinate(a);
        if (std::abs(delta) <= 1e-8f) { return a; }
        float t = (value - coordinate(a)) / delta;
        return glm::mix(a, b, std::clamp(t, 0.0f, 1.0f));
    };

    glm::vec2 previous = input.back();
    bool previousInside = inside(previous);
    for (const glm::vec2 &current : input) {
        bool currentInside = inside(current);
        if (currentInside != previousInside) { output.push_back(intersect(previous, current)); }
        if (currentInside) { output.push_back(current); }
        previous = current;
        previousInside = currentInside;
    }
}

static void clipUvTriangleToRect(const std::array<glm::vec2, 3> &triangle,
                                 const glm::vec2 &rectMin,
                                 const glm::vec2 &rectMax,
                                 std::vector<glm::vec2> &polygon,
                                 std::vector<glm::vec2> &scratch) {
    polygon.assign(triangle.begin(), triangle.end());
    clipUvPolygonAgainstEdge(polygon, scratch, 0, rectMin.x, true);
    polygon.swap(scratch);
    clipUvPolygonAgainstEdge(polygon, scratch, 0, rectMax.x, false);
    polygon.swap(scratch);
    clipUvPolygonAgainstEdge(polygon, scratch, 1, rectMin.y, true);
    polygon.swap(scratch);
    clipUvPolygonAgainstEdge(polygon, scratch, 1, rectMax.y, false);
    polygon.swap(scratch);
}

static void releaseChunkBuildDataStaging(const std::shared_ptr<ChunkBuildData> &chunkBuildData) {
    if (chunkBuildData->indexBuffer.buffer != nullptr) { chunkBuildData->indexBuffer->releaseStaging(); }
    if (chunkBuildData->positionBuffer.buffer != nullptr) { chunkBuildData->positionBuffer->releaseStaging(); }
    if (chunkBuildData->materialBuffer.buffer != nullptr) { chunkBuildData->materialBuffer->releaseStaging(); }
    if (chunkBuildData->lightBuffer != nullptr) { chunkBuildData->lightBuffer->releaseStaging(); }
}

static bool
barycentricFromUv(const glm::vec2 &uv, const std::array<glm::vec2, 3> &triangleUv, glm::vec3 &outBarycentric) {
    glm::vec2 e0 = triangleUv[1] - triangleUv[0];
    glm::vec2 e1 = triangleUv[2] - triangleUv[0];
    float denominator = cross2D(e0, e1);
    if (std::abs(denominator) <= 1e-8f) { return false; }

    glm::vec2 relative = uv - triangleUv[0];
    float b1 = cross2D(relative, e1) / denominator;
    float b2 = cross2D(e0, relative) / denominator;
    outBarycentric = glm::vec3(1.0f - b1 - b2, b1, b2);
    return true;
}

static bool uvToTrianglePosition(const glm::vec2 &uv,
                                 const std::array<glm::vec2, 3> &triangleUv,
                                 const std::array<glm::vec3, 3> &trianglePos,
                                 glm::vec3 &outPosition) {
    glm::vec3 barycentric;
    if (!barycentricFromUv(uv, triangleUv, barycentric)) { return false; }

    outPosition = trianglePos[0] * barycentric.x + trianglePos[1] * barycentric.y + trianglePos[2] * barycentric.z;
    return true;
}

static bool uvToTriangleTint(const glm::vec2 &uv,
                             const std::array<glm::vec2, 3> &triangleUv,
                             const std::array<glm::vec3, 3> &triangleTint,
                             glm::vec3 &outTint) {
    glm::vec3 barycentric;
    if (!barycentricFromUv(uv, triangleUv, barycentric)) { return false; }

    outTint = triangleTint[0] * barycentric.x + triangleTint[1] * barycentric.y + triangleTint[2] * barycentric.z;
    return true;
}

static glm::vec3 emissionVertexTint(const vk::VertexFormat::PBRVertex &vertex) {
    if (vertex.useColorLayer == 0) { return glm::vec3(1.0f); }

    return glm::clamp(glm::vec3(vertex.colorLayer), glm::vec3(0.0f), glm::vec3(1.0f));
}

static uint64_t buildChunkLightStableID(
    int64_t chunkId, glm::ivec3 origin, uint32_t geometryIndex, uint32_t quadIndex, uint64_t cellStableKey) {
    uint64_t seed = 0xcbf29ce484222325ull;
    seed = hashCombine64(seed, static_cast<uint64_t>(chunkId));
    for (int axis = 0; axis < 3; ++axis) seed = hashCombine64(seed, static_cast<uint32_t>(origin[axis]));
    seed = hashCombine64(seed, static_cast<uint64_t>(geometryIndex));
    seed = hashCombine64(seed, static_cast<uint64_t>(quadIndex));
    seed = hashCombine64(seed, cellStableKey);
    return seed;
}

static ChunkPackedData makeChunkPackedData(
    int32_t x, int32_t y, int32_t z, uint32_t geometryCount, uint32_t lightCount, VkDeviceAddress lightBufferAddress) {
    return {
        .x = x,
        .y = y,
        .z = z,
        .geometryCount = geometryCount,
        .lightCount = lightCount,
        .lightBufferAddress = lightBufferAddress,
    };
}

static void storeChunkPackedData(std::vector<ChunkPackedData> &chunkPackedData,
                                 uint64_t &revision,
                                 int64_t id,
                                 int32_t x,
                                 int32_t y,
                                 int32_t z,
                                 uint32_t geometryCount,
                                 uint32_t lightCount,
                                 VkDeviceAddress lightBufferAddress) {
    if (uint64_t(id) >= chunkPackedData.size()) { return; }

    const auto next = makeChunkPackedData(x, y, z, geometryCount, lightCount, lightBufferAddress);
    if (chunkPackedData[id] != next) {
        chunkPackedData[id] = next;
        ++revision;
    }
}

static LightData packLight(const LightInfo &light) {
    LightData gpuLight{};
    gpuLight.p0Area = glm::vec4(light.p0, light.area);
    // Spare lanes retain exact source UVs for water-emitter exclusion; the packed
    // record stays seven vec4s. Texture IDs occupy bits 8..19, outside face bits.
    gpuLight.p1 = glm::vec4(light.p1, light.uv0.x);
    gpuLight.p2 = glm::vec4(light.p2, light.uv0.y);
    gpuLight.p3 = glm::vec4(light.p3, light.uv1.x);
    const uint32_t source = light.sourceFaceFlags | (light.textureID << 8u) |
                            (light.evaluateTexture ? mcvr::abi::CHUNK_EMITTER_TEXTURE_EVAL_BIT : 0u) |
                            (light.neutralOverlay ? mcvr::abi::CHUNK_EMITTER_NEUTRAL_OVERLAY_BIT : 0u);
    gpuLight.normal = glm::vec4(light.normal, packUintBits(source));
    gpuLight.radiance = glm::vec4(light.radiance, light.uv2.y);
    uint32_t stableIDLow = static_cast<uint32_t>(light.stableID & 0xffffffffull);
    uint32_t stableIDHigh = static_cast<uint32_t>((light.stableID >> 32u) & 0xffffffffull);
    gpuLight.sourceIDData = glm::vec4(packUintBits(stableIDLow), packUintBits(stableIDHigh), light.uv1.y, light.uv2.x);
    return gpuLight;
}

void ChunkBuildData::buildLightBuffer(const std::shared_ptr<vk::VMA> &vma,
                                      const std::shared_ptr<vk::Device> &device,
                                      bool persistStaging) {
    lightBuffer = nullptr;
    lightCount = 0;

    if (!collectChunkEmission) {
        (void)vma;
        (void)device;
        return;
    }

    if (lightInfos.empty()) { return; }

    std::vector<LightData> gpuLights;
    gpuLights.reserve(lightInfos.size());

    for (const auto &light : lightInfos) {
        float maxRadiance = std::max({light.radiance.r, light.radiance.g, light.radiance.b});
        if (light.area <= 1e-6f || maxRadiance <= 1e-6f) { continue; }

        gpuLights.push_back(packLight(light));
    }

    if (gpuLights.empty()) { return; }

    lightCount = static_cast<uint32_t>(gpuLights.size());

    size_t lightBytes = static_cast<size_t>(lightCount) * sizeof(LightData);
    lightBuffer =
        vk::DeviceLocalBuffer::create(vma, device, persistStaging, lightBytes,
                                      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0,
                                      VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 16);
#ifdef DEBUG
    if ((lightBuffer->bufferAddress() & (16 - 1)) != 0) {
        throw std::runtime_error("Chunk light buffer address is not 16-byte aligned");
    }
#endif
    lightBuffer->uploadToStagingBuffer(gpuLights.data(), lightBytes, 0);
}

ChunkBuildData::ChunkBuildData(int64_t id,
                               int x,
                               int y,
                               int z,
                               int64_t version,
                               uint32_t slotGeneration,
                               bool collectChunkEmission,
                               uint32_t allVertexCount,
                               uint32_t allIndexCount,
                               uint32_t geometryCount,
                               std::vector<World::GeometryTypes> &&geometryTypes,
                               std::vector<std::string> &&geometryGroupNames,
                               std::vector<uint32_t> &&geometryMaterialFlags,
                               std::vector<std::vector<vk::VertexFormat::PBRVertex>> &&vertices,
                               std::vector<std::vector<uint32_t>> &&indices)
    : id(id),
      slotGeneration(slotGeneration),
      x(x),
      y(y),
      z(z),
      version(version),
      collectChunkEmission(collectChunkEmission),
      allVertexCount(allVertexCount),
      allIndexCount(allIndexCount),
      geometryCount(geometryCount),
      geometryTypes(std::move(geometryTypes)),
      geometryGroupNames(std::move(geometryGroupNames)),
      geometryMaterialFlags(std::move(geometryMaterialFlags)),
      vertices(std::move(vertices)),
      indices(std::move(indices)),
      indexBufferAddresses(),
      positionBufferAddresses(),
      materialBufferAddresses(),
      indexBuffer(),
      positionBuffer(),
      materialBuffer(),
      blas(nullptr),
      lightInfos(),
      lightBuffer(nullptr),
      lightCount(0) {
    mcvr::profile::Scope topologyProfile("chunk-input-topology");
    const size_t rawCount = this->vertices.size();
    topologyVertexFlags.resize(rawCount);
    std::vector<std::vector<uint32_t>> mediumSheetPairs(rawCount);
    this->allVertexCount = 0;
    this->allIndexCount = 0;
    for (size_t g = 0; g < rawCount; ++g) {
        for (const auto &vertex : this->vertices[g])
            this->geometryMaterialFlags[g] =
                mcvr::faces::withAlphaMode(this->geometryMaterialFlags[g], vertex.alphaMode);
        auto result = mcvr::geometry::prepare(this->vertices[g], this->indices[g], true);
        topologyVertexFlags[g] = std::move(result.vertexFlags);
        mediumSheetPairs[g] = std::move(result.sheetPairs);
        if (result.report.pairedQuads || result.report.pairedTriangles)
            this->geometryMaterialFlags[g] |= mcvr::geometry::pairedGeometryBit;
        mcvr::audit::geometry("chunk/" + this->geometryGroupNames[g], id, g, this->vertices[g], this->indices[g],
                              topologyVertexFlags[g], this->geometryMaterialFlags[g], result.report);
        this->allVertexCount += static_cast<uint32_t>(this->vertices[g].size());
        this->allIndexCount += static_cast<uint32_t>(this->indices[g].size());
    }

    const auto prepareMediumMesh = [&](const std::vector<std::vector<uint32_t>> &sheetPairs) {
        auto mesh = mcvr::medium::makeMesh(this->vertices, this->indices, topologyVertexFlags,
                                           this->geometryMaterialFlags, sheetPairs);
        if (mesh)
            mcvr::medium::markOpaqueReceivers(*mesh, this->vertices, this->indices,
                                              std::span<const World::GeometryTypes>(this->geometryTypes),
                                              this->geometryMaterialFlags, slotGeneration == 0);
        mediumMesh = std::move(mesh);
    };
    const bool splitStatic = staticBlas && slotGeneration == 0;
    if (!splitStatic) {
        blasPartitions.clear();
        for (const auto &part : mcvr::modelPartitions(geometryGroupNames, mcvr::hitgroups::builtinRole))
            blasPartitions.push_back({nullptr, part.firstGeometry, part.geometryCount,
                                      uint8_t(mcvr::chunkGeometry::ChunkTraversalBucket::nonOpaque)});
        prepareMediumMesh(mediumSheetPairs);
        return;
    }

    std::vector<World::GeometryTypes> expandedTypes;
    std::vector<std::string> expandedNames;
    std::vector<uint32_t> expandedFlags;
    std::vector<std::vector<vk::VertexFormat::PBRVertex>> expandedVertices;
    std::vector<std::vector<uint32_t>> expandedIndices;
    std::vector<std::vector<uint32_t>> expandedVFlags;
    std::vector<std::vector<uint32_t>> expandedSheetPairs;
    std::vector<uint8_t> expandedBuckets;
    expandedTypes.reserve(rawCount * 2);
    expandedNames.reserve(rawCount * 2);
    expandedFlags.reserve(rawCount * 2);
    expandedVertices.reserve(rawCount * 2);
    expandedIndices.reserve(rawCount * 2);
    expandedVFlags.reserve(rawCount * 2);
    expandedSheetPairs.reserve(rawCount * 2);
    expandedBuckets.reserve(rawCount * 2);

    // opaque TLAS instances may not contain paired sheets, even when
    // rendering the front view only.
    const bool pairedNeedsAnyHit = splitStatic || mcvr::geometry::twoSided();
    const bool backfaceView = mcvr::geometry::backfaceView();
    for (size_t g = 0; g < rawCount; ++g) {
        auto split = mcvr::chunkGeometry::splitPairedSolidQuads<vk::VertexFormat::PBRVertex>(
            uint32_t(this->geometryTypes[g]), this->geometryMaterialFlags[g], this->vertices[g], this->indices[g],
            topologyVertexFlags[g], mediumSheetPairs[g]);
        if (split.split) {
            const uint32_t unpairedFlags = this->geometryMaterialFlags[g] & ~mcvr::geometry::pairedGeometryBit;
            expandedTypes.push_back(this->geometryTypes[g]);
            expandedNames.push_back(this->geometryGroupNames[g]);
            expandedFlags.push_back(unpairedFlags);
            expandedVertices.push_back(std::move(split.unpairedVertices));
            expandedIndices.push_back(std::move(split.unpairedIndices));
            expandedVFlags.emplace_back();
            expandedSheetPairs.emplace_back();
            expandedBuckets.push_back(uint8_t(mcvr::chunkGeometry::classifyChunkGeometry(
                uint32_t(this->geometryTypes[g]), unpairedFlags, pairedNeedsAnyHit, backfaceView)));

            expandedTypes.push_back(this->geometryTypes[g]);
            expandedNames.push_back(this->geometryGroupNames[g]);
            expandedFlags.push_back(this->geometryMaterialFlags[g]);
            expandedVertices.push_back(std::move(split.pairedVertices));
            expandedIndices.push_back(std::move(split.pairedIndices));
            expandedVFlags.push_back(std::move(split.pairedVertexFlags));
            expandedSheetPairs.push_back(std::move(split.pairedSheetPairs));
            expandedBuckets.push_back(uint8_t(mcvr::chunkGeometry::classifyChunkGeometry(
                uint32_t(this->geometryTypes[g]), this->geometryMaterialFlags[g], pairedNeedsAnyHit, backfaceView)));
        } else {
            expandedTypes.push_back(this->geometryTypes[g]);
            expandedNames.push_back(std::move(this->geometryGroupNames[g]));
            expandedFlags.push_back(this->geometryMaterialFlags[g]);
            expandedVertices.push_back(std::move(this->vertices[g]));
            expandedIndices.push_back(std::move(this->indices[g]));
            expandedVFlags.push_back(std::move(topologyVertexFlags[g]));
            expandedSheetPairs.push_back(std::move(mediumSheetPairs[g]));
            expandedBuckets.push_back(uint8_t(mcvr::chunkGeometry::classifyChunkGeometry(
                uint32_t(this->geometryTypes[g]), this->geometryMaterialFlags[g], pairedNeedsAnyHit, backfaceView)));
        }
    }

    const size_t totalGeometries = expandedVertices.size();
    std::vector<World::GeometryTypes> reorderedTypes;
    std::vector<std::string> reorderedNames;
    std::vector<uint32_t> reorderedFlags;
    std::vector<std::vector<vk::VertexFormat::PBRVertex>> reorderedVertices;
    std::vector<std::vector<uint32_t>> reorderedIndices;
    std::vector<std::vector<uint32_t>> reorderedSheetPairs;
    topologyVertexFlags.clear();
    blasPartitions.clear();
    reorderedTypes.reserve(totalGeometries);
    reorderedNames.reserve(totalGeometries);
    reorderedFlags.reserve(totalGeometries);
    reorderedVertices.reserve(totalGeometries);
    reorderedIndices.reserve(totalGeometries);
    topologyVertexFlags.reserve(totalGeometries);
    reorderedSheetPairs.reserve(totalGeometries);

    this->allVertexCount = 0;
    this->allIndexCount = 0;
    bool needsSplit = splitStatic;
    if (!splitStatic) {
        std::vector<uint32_t> expandedTypesU32;
        expandedTypesU32.reserve(totalGeometries);
        for (auto type : expandedTypes) expandedTypesU32.push_back(static_cast<uint32_t>(type));
        needsSplit =
            mcvr::chunkGeometry::chunkNeedsBlasSplit(expandedTypesU32, expandedFlags, pairedNeedsAnyHit, backfaceView);
    }

    auto appendExpanded = [&](size_t g) {
        this->allVertexCount += static_cast<uint32_t>(expandedVertices[g].size());
        this->allIndexCount += static_cast<uint32_t>(expandedIndices[g].size());
        reorderedTypes.push_back(expandedTypes[g]);
        reorderedNames.push_back(std::move(expandedNames[g]));
        reorderedFlags.push_back(expandedFlags[g]);
        reorderedVertices.push_back(std::move(expandedVertices[g]));
        reorderedIndices.push_back(std::move(expandedIndices[g]));
        topologyVertexFlags.push_back(std::move(expandedVFlags[g]));
        reorderedSheetPairs.push_back(std::move(expandedSheetPairs[g]));
    };

    const auto partitions =
        mcvr::chunkGeometry::partition(expandedBuckets, expandedNames, needsSplit, mcvr::hitgroups::builtinRole);
    for (const auto &part : partitions.ranges) {
        for (uint32_t i = part.first; i < part.first + part.count; ++i) appendExpanded(partitions.order[i]);
        blasPartitions.push_back({nullptr, part.first, part.count, part.bucket});
    }

    this->geometryCount = static_cast<uint32_t>(reorderedVertices.size());
    this->geometryTypes = std::move(reorderedTypes);
    this->geometryGroupNames = std::move(reorderedNames);
    this->geometryMaterialFlags = std::move(reorderedFlags);
    this->vertices = std::move(reorderedVertices);
    this->indices = std::move(reorderedIndices);
    prepareMediumMesh(reorderedSheetPairs);
}

void ChunkBuildData::buildLightInfos(const Emission &emission) {
    lightInfos.clear();

    if (!collectChunkEmission) {
        (void)emission;
        return;
    }

    for (uint32_t geometryIndex = 0; geometryIndex < vertices.size(); geometryIndex++) {
        const uint32_t authoredFaces = geometryMaterialFlags.at(geometryIndex) & mcvr::faces::mask;
        auto &geometryVertices = vertices[geometryIndex];
        if (geometryVertices.size() < 4) { continue; }

        uint32_t quadIndex = 0;
        for (size_t vertexIndex = 0; vertexIndex + 3 < geometryVertices.size(); vertexIndex += 4, quadIndex++) {
            const auto &v0 = geometryVertices[vertexIndex + 0];
            const auto &v1 = geometryVertices[vertexIndex + 1];
            const auto &v2 = geometryVertices[vertexIndex + 2];
            const auto &v3 = geometryVertices[vertexIndex + 3];
            const size_t firstIndex = static_cast<size_t>(quadIndex) * 6;
            if (firstIndex + 5 >= indices[geometryIndex].size()) throw std::logic_error("Emission quad topology range");
            const uint32_t leading = indices[geometryIndex][firstIndex];
            const uint32_t policy =
                topologyVertexFlags[geometryIndex].empty() ? 0 : topologyVertexFlags[geometryIndex].at(leading);
            uint32_t sourceFaces = authoredFaces;
            if (mcvr::geometry::twoSided()) {
                if ((policy & mcvr::topology::paired) == 0)
                    sourceFaces = authoredFaces & mcvr::faces::clockwise;
                else if (mcvr::faces::effective(sourceFaces) == 0 ||
                         mcvr::faces::effective(sourceFaces) == (mcvr::faces::back | mcvr::faces::front))
                    sourceFaces = (sourceFaces & mcvr::faces::clockwise) | mcvr::faces::back;
            }
            if (mcvr::faces::effective(sourceFaces) == (mcvr::faces::back | mcvr::faces::front)) continue;

            if (v0.useTexture == 0 || v1.useTexture == 0 || v2.useTexture == 0 || v3.useTexture == 0) { continue; }

            std::array<glm::vec2, 4> quadUv = {v0.textureUV, v1.textureUV, v2.textureUV, v3.textureUV};
            glm::vec2 uvMin(std::numeric_limits<float>::max());
            glm::vec2 uvMax(std::numeric_limits<float>::lowest());
            for (glm::vec2 uv : quadUv) {
                uvMin = glm::min(uvMin, uv);
                uvMax = glm::max(uvMax, uv);
            }

            glm::vec2 uvSize = uvMax - uvMin;
            if (uvSize.x <= 1e-6f || uvSize.y <= 1e-6f) { continue; }

            thread_local std::vector<std::shared_ptr<const EmissionCell>> candidateCells;
            emission.collectCells(v0.textureID, uvMin, uvMax, candidateCells);
            if (candidateCells.empty()) continue;

            glm::vec3 triNormal0 = glm::cross(v1.pos - v0.pos, v2.pos - v0.pos);
            glm::vec3 triNormal1 = glm::cross(v2.pos - v0.pos, v3.pos - v0.pos);
            glm::vec3 baseNormal = triNormal0 + triNormal1;
            float baseNormalLength = glm::length(baseNormal);
            if (baseNormalLength <= 1e-6f) { continue; }

            glm::vec3 normal = baseNormal / baseNormalLength;
            float quadArea = triangleArea(v0.pos, v1.pos, v2.pos) + triangleArea(v0.pos, v2.pos, v3.pos);
            if (quadArea <= 1e-6f) { continue; }

            std::array<std::array<glm::vec2, 3>, 2> triangleUv;
            std::array<std::array<glm::vec3, 3>, 2> trianglePos, triangleTint;
            std::array<bool, 2> evaluateTexture{true, true}, neutralOverlay{};
            for (size_t tri = 0; tri < 2; ++tri)
                for (size_t corner = 0; corner < 3; ++corner) {
                    const auto &vertex = geometryVertices.at(indices[geometryIndex][firstIndex + tri * 3 + corner]);
                    triangleUv[tri][corner] = vertex.textureUV;
                    trianglePos[tri][corner] = vertex.pos;
                    triangleTint[tri][corner] = emissionVertexTint(vertex);
                    const bool defaultOverlay = vertex.useOverlay != 0 && vertex.overlayUV == glm::ivec2(0, 10);
                    if (corner == 0) neutralOverlay[tri] = defaultOverlay;
                    evaluateTexture[tri] = evaluateTexture[tri] && vertex.alphaMode == mcvr::abi::ALPHA_OPAQUE &&
                                           vertex.useColorLayer <= 1u && (vertex.useOverlay == 0u || defaultOverlay) &&
                                           vertex.useGlint == 0u && vertex.albedoEmission == 0.0f &&
                                           vertex.textureID == v0.textureID &&
                                           triangleTint[tri][corner] == glm::vec3(1.0f);
                }
            thread_local std::vector<glm::vec2> clippedPolygon, clipScratch;
            for (const auto &candidateCell : candidateCells) {
                if (candidateCell == nullptr) { continue; }

                const auto &cell = *candidateCell;
                glm::vec2 overlapMin = glm::max(uvMin, cell.uvMin);
                glm::vec2 overlapMax = glm::min(uvMax, cell.uvMax);
                glm::vec2 overlapSize = overlapMax - overlapMin;
                if (overlapSize.x <= 1e-6f || overlapSize.y <= 1e-6f || cell.avgEmission <= 0.0f) { continue; }

                uint64_t baseStableID =
                    buildChunkLightStableID(id, {x, y, z}, geometryIndex, quadIndex, cell.stableKey);
                baseStableID = hashCombine64(baseStableID, policy);
                uint64_t trianglePieceIndex = 0;
                for (int triangleIndex = 0; triangleIndex < 2; ++triangleIndex) {
                    clipUvTriangleToRect(triangleUv[triangleIndex], overlapMin, overlapMax, clippedPolygon,
                                         clipScratch);
                    if (clippedPolygon.size() < 3) { continue; }

                    glm::vec3 fanOrigin;
                    glm::vec3 fanOriginTint;
                    if (!uvToTrianglePosition(clippedPolygon[0], triangleUv[triangleIndex], trianglePos[triangleIndex],
                                              fanOrigin) ||
                        !uvToTriangleTint(clippedPolygon[0], triangleUv[triangleIndex], triangleTint[triangleIndex],
                                          fanOriginTint)) {
                        continue;
                    }

                    for (size_t polygonIndex = 1; polygonIndex + 1 < clippedPolygon.size(); ++polygonIndex) {
                        glm::vec3 p1;
                        glm::vec3 p2;
                        glm::vec3 p1Tint;
                        glm::vec3 p2Tint;
                        if (!uvToTrianglePosition(clippedPolygon[polygonIndex], triangleUv[triangleIndex],
                                                  trianglePos[triangleIndex], p1) ||
                            !uvToTriangleTint(clippedPolygon[polygonIndex], triangleUv[triangleIndex],
                                              triangleTint[triangleIndex], p1Tint) ||
                            !uvToTrianglePosition(clippedPolygon[polygonIndex + 1], triangleUv[triangleIndex],
                                                  trianglePos[triangleIndex], p2) ||
                            !uvToTriangleTint(clippedPolygon[polygonIndex + 1], triangleUv[triangleIndex],
                                              triangleTint[triangleIndex], p2Tint)) {
                            continue;
                        }

                        float triangleLightArea = triangleArea(fanOrigin, p1, p2);
                        if (triangleLightArea <= 1e-6f) { continue; }

                        glm::vec3 lightNormal = glm::cross(p1 - fanOrigin, p2 - fanOrigin);
                        float lightNormalLength = glm::length(lightNormal);
                        lightNormal = lightNormalLength > 1e-6f ? lightNormal / lightNormalLength : normal;
                        glm::vec3 avgTint = glm::max((fanOriginTint + p1Tint + p2Tint) / 3.0f, glm::vec3(0.0f));

                        LightInfo info{
                            .p0 = fanOrigin,
                            .p1 = p1,
                            .p2 = p2,
                            .p3 = p2,
                            .normal = lightNormal,
                            .radiance = cell.avgColor * avgTint * cell.avgEmission,
                            .area = triangleLightArea,
                            .textureID = v0.textureID,
                            .uv0 = clippedPolygon[0],
                            .uv1 = clippedPolygon[polygonIndex],
                            .uv2 = clippedPolygon[polygonIndex + 1],
                            .sourceFaceFlags = sourceFaces,
                            .evaluateTexture = evaluateTexture[triangleIndex],
                            .neutralOverlay = evaluateTexture[triangleIndex] && neutralOverlay[triangleIndex],
                            .stableID = hashCombine64(hashCombine64(baseStableID, sourceFaces), trianglePieceIndex++),
                        };
                        lightInfos.push_back(info);
                    }
                }
            }
        }
    }
}

ChunkBuildDataBatch::ChunkBuildDataBatch(std::vector<std::shared_ptr<ChunkBuildData>> &&batchData)
    : batchData(std::move(batchData)) {}

ChunkBuildDataBatch::ChunkBuildDataBatch(uint32_t maxBatchSize,
                                         mcvr::chunkInput::Queue &queuedIndexSet,
                                         std::vector<std::shared_ptr<Chunk1>> &chunks,
                                         std::vector<std::shared_ptr<ChunkBuildData>> &chunkBuildDatas,
                                         glm::dvec3 cameraPos,
                                         uint64_t inFlightBytes,
                                         uint64_t admissionSequence,
                                         uint64_t byteBudget,
                                         uint64_t &sourceCursor,
                                         std::vector<mcvr::chunkScheduling::QueuedSection> *selectionScratch) {
    auto currentTime = std::chrono::steady_clock::now();
    auto key = [&](int64_t id) {
        const auto &data = chunkBuildDatas[id];
        if (!data->schedulingPosition) return mcvr::chunkScheduling::Key{data->priority, data->queuedAt, 0, 0, false};
        const auto &p = *data->schedulingPosition;
        return mcvr::chunkScheduling::positionKey(
            data->priority, data->queuedAt, {p.x, p.y, p.z}, {cameraPos.x, cameraPos.y, cameraPos.z},
            {data->schedulingHalfExtents.x, data->schedulingHalfExtents.y, data->schedulingHalfExtents.z},
            data->schedulingSource);
    };
    auto bytesOf = [&](int64_t id) { return chunkBuildDatas[id]->inputBytes(); };
    std::vector<int64_t> selected;
    if (selectionScratch) {
        // Score each queued section once. Heap comparisons and band checks
        // can then read the same immutable row without repeating the pose math.
        selectionScratch->clear();
        selectionScratch->reserve(queuedIndexSet.size());
        for (auto id : queuedIndexSet.slots()) selectionScratch->push_back({id, key(id), bytesOf(id)});
        selected = mcvr::chunkScheduling::selectPreparedBatch(
            *selectionScratch, maxBatchSize, currentTime, inFlightBytes, admissionSequence, byteBudget, &sourceCursor);
        if (mcvr::profile::flowAuditEnabled())
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scheduler.key-rows", selectionScratch->size(),
                                selected.size());
    } else {
        selected = mcvr::chunkScheduling::selectBatch(queuedIndexSet.slots(), maxBatchSize, currentTime, key, bytesOf,
                                                      inFlightBytes, admissionSequence, byteBudget, &sourceCursor);
    }
    for (auto id : selected) {
        if (mcvr::chunkTrace::enabled) {
            const auto selectedKey = key(id);
            mcvr::chunkTrace::note("build-admit-band", id,
                                   int64_t(mcvr::chunkScheduling::distanceRing(selectedKey.distance)),
                                   selectedKey.source, uint32_t(selectedKey.priority));
        }
        queuedIndexSet.erase(id);
        batchData.push_back(std::exchange(chunkBuildDatas[id], nullptr));
    }
}

void ChunkBuildDataBatch::build(bool compact, mcvr::ChunkBufferArenas *arenas) {
    mcvr::profile::Scope auditProfile("chunk-batch-build-record");
    // Own allocation tag so Audit reports separate chunk geometry from per-frame scene data.
    mcvr::diag::AllocTraceTagScope allocationTag("Chunk batch build");
    auto framework = Renderer::instance().framework();
    auto vma = framework->vma();
    auto device = framework->device();
    auto physicalDevice = framework->physicalDevice();

    for (auto &data : batchData) {
        if (data == nullptr) { continue; }
        data->buildLightBuffer(vma, device, false);
    }

    std::vector<std::vector<mcvr::chunkGeometry::Geometry>> geometryCounts(batchData.size());
    for (size_t chunkIndex = 0; chunkIndex < batchData.size(); chunkIndex++) {
        const auto &data = batchData[chunkIndex];
        if (data == nullptr) { continue; }
        auto &counts = geometryCounts[chunkIndex];
        counts.reserve(data->geometryCount);
        for (int i = 0; i < data->geometryCount; i++) {
            counts.push_back({data->vertices[i].size(), data->indices[i].size(), 0, false, false});
        }
    }
    auto layout =
        mcvr::chunkGeometry::plan(geometryCounts, {sizeof(vk::VertexFormat::PositionVertex),
                                                   sizeof(vk::VertexFormat::MaterialVertex), sizeof(uint32_t)});

    if (layout.geometryCount == 0) {
        for (const auto &data : batchData) {
            data->indexBufferAddresses.clear();
            data->positionBufferAddresses.clear();
            data->materialBufferAddresses.clear();
            data->indexBuffer = {};
            data->positionBuffer = {};
            data->materialBuffer = {};
            data->blas = nullptr;
            data->blasPartitions.clear();
        }
        return;
    }

    std::vector<vk::VertexFormat::MaterialVertex> packedMaterials;
    std::vector<std::byte> materialBytes;
    std::vector<std::vector<uint64_t>> materialTags(batchData.size());
    const auto materialPackStarted = std::chrono::steady_clock::now();
    for (size_t c = 0; c < geometryCounts.size(); ++c) {
        for (size_t g = 0; g < geometryCounts[c].size(); ++g) {
            auto &geometry = geometryCounts[c][g];
            const auto &vertices = batchData[c]->vertices[g];
            packedMaterials.clear();
            packedMaterials.reserve(vertices.size());
            for (const auto &v : vertices) packedMaterials.push_back(vk::Vertex::makeMaterialVertex(v));
            const auto packed = mcvr::materialPalette::pack<vk::VertexFormat::MaterialVertex>(packedMaterials);
            const uint64_t materialTag = packed.dictionary ? mcvr::materialPalette::addressTag : 0;
            materialTags[c].push_back(materialTag);
            geometry.materialBytes = packed.bytes.size();
            materialBytes.insert(materialBytes.end(), packed.bytes.begin(), packed.bytes.end());
        }
    }
    layout = mcvr::chunkGeometry::plan(geometryCounts, {sizeof(vk::VertexFormat::PositionVertex),
                                                        sizeof(vk::VertexFormat::MaterialVertex), sizeof(uint32_t)});
    if (chunkPerformanceEnabled) {
        chunkPerformance.materialRawBytes.fetch_add(layout.vertexCount * sizeof(packedMaterials[0]),
                                                    std::memory_order_relaxed);
        chunkPerformance.materialStoredBytes.fetch_add(materialBytes.size(), std::memory_order_relaxed);
        chunkPerformance.materialPackCpuNs.fetch_add(elapsedNs(materialPackStarted), std::memory_order_relaxed);
    }

    geometryStaging = vma->allocateStaging(mcvr::chunkGeometry::allocationBytes(layout.stagingBytes),
                                           vk::StagingQueueScope::secondary());
    auto *staging = static_cast<std::byte *>(geometryStaging->mappedPtr());
    auto stage = [&](uint64_t offset, const void *source, uint64_t bytes) {
        if (bytes != 0) { std::memcpy(staging + offset, source, bytes); }
    };
    stage(layout.positionBytes, materialBytes.data(), materialBytes.size());
    static_assert(sizeof(glm::vec3) == 12);
    for (size_t c = 0; c < geometryCounts.size(); ++c) {
        const auto &chunk = layout.chunks[c];
        for (size_t g = 0; g < geometryCounts[c].size(); ++g) {
            const auto &geometry = geometryCounts[c][g];
            const auto &vertices = batchData[c]->vertices[g];
            const auto &indices = batchData[c]->indices[g];
            const auto pos = chunk.positions.stagingOffset + chunk.positionOffsets[g];
            if (geometry.compactPosition) {
                for (size_t i = 0; i < vertices.size(); ++i)
                    stage(pos + sizeof(glm::vec3) * i, &vertices[i].pos, sizeof(glm::vec3));
            } else {
                const auto &flags = batchData[c]->topologyVertexFlags;
                for (size_t i = 0; i < vertices.size(); ++i) {
                    auto value = vk::Vertex::makePositionVertex(vertices[i]);
                    if (g < flags.size() && !flags[g].empty()) value.pad0 = flags[g].at(i);
                    stage(pos + sizeof(value) * i, &value, sizeof(value));
                }
            }
            const auto offset = chunk.indices.stagingOffset + chunk.indexOffsets[g];
            if (geometry.narrowIndex) {
                auto *words = reinterpret_cast<uint32_t *>(staging + offset);
                for (size_t i = 0; i < indices.size(); i += 2) {
                    const uint32_t hi = i + 1 < indices.size() ? indices[i + 1] << 16 : 0;
                    words[i / 2] = indices[i] | hi;
                }
            } else {
                stage(offset, indices.data(), indices.size() * sizeof(uint32_t));
            }
        }
    }
    geometryStaging->flush(geometryStaging->size());

    blasBatchBuilder = vk::BLASBatchBuilder::create();
    struct BuiltPartitionRef {
        size_t chunkIndex = 0;
        size_t partitionIndex = 0;
    };
    std::vector<BuiltPartitionRef> builtPartitions;
    builtPartitions.reserve(batchData.size() * 2);
    geometryUploads.reserve(batchData.size() * 3);

    for (size_t chunkIndex = 0; chunkIndex < batchData.size(); chunkIndex++) {
        const auto &data = batchData[chunkIndex];
        if (data == nullptr) { continue; }
        const auto &chunk = layout.chunks[chunkIndex];
        data->indexBufferAddresses.clear();
        data->positionBufferAddresses.clear();
        data->materialBufferAddresses.clear();
        data->indexBufferAddresses.reserve(data->geometryCount);
        data->positionBufferAddresses.reserve(data->geometryCount);
        data->materialBufferAddresses.reserve(data->geometryCount);

        if (data->geometryCount == 0) {
            data->indexBuffer = {};
            data->positionBuffer = {};
            data->materialBuffer = {};
            data->blas = nullptr;
            data->blasPartitions.clear();
            continue;
        }

        auto createStream = [&](const mcvr::chunkGeometry::Copy &copy, VkBufferUsageFlags usage,
                                vk::DeviceBufferArena *arena) {
            const auto length = mcvr::chunkGeometry::allocationBytes(copy.bytes);
            auto slice = arena ? arena->allocate(length) :
                                 vk::DeviceBufferArena::Slice{
                                     vk::DeviceLocalBuffer::create(vma, device, false, length, usage), 0, length};
            if (copy.bytes != 0) {
                geometryUploads.push_back({slice.buffer, copy.stagingOffset, copy.bytes, slice.offset});
            }
            return slice;
        };
        const auto indices =
            createStream(chunk.indices, mcvr::ChunkBufferArenas::geometryUsage, arenas ? &arenas->indices : nullptr);
        const auto positions = createStream(chunk.positions, mcvr::ChunkBufferArenas::geometryUsage,
                                            arenas ? &arenas->positions : nullptr);
        const auto materials = createStream(chunk.materials, mcvr::ChunkBufferArenas::materialUsage,
                                            arenas ? &arenas->materials : nullptr);
        data->indexBuffer = indices;
        data->positionBuffer = positions;
        data->materialBuffer = materials;

        if (data->blasPartitions.empty() && data->geometryCount > 0)
            data->blasPartitions.push_back(
                {nullptr, 0u, data->geometryCount, uint8_t(mcvr::chunkGeometry::ChunkTraversalBucket::nonOpaque)});

        for (size_t partitionIndex = 0; partitionIndex < data->blasPartitions.size(); ++partitionIndex) {
            const auto &partition = data->blasPartitions[partitionIndex];
            auto blasBuilder = blasBatchBuilder->defineBLASBuilder();
            auto blasGeometryBuilder = blasBuilder->beginGeometries();
            const mcvr::faces::ModelRules faceRules(std::span<const uint32_t>(data->geometryMaterialFlags)
                                                        .subspan(partition.firstGeometry, partition.geometryCount));
            const auto bucket = static_cast<mcvr::chunkGeometry::ChunkTraversalBucket>(partition.bucket);
            for (uint32_t i = partition.firstGeometry; i < partition.firstGeometry + partition.geometryCount; ++i) {
                const auto &geometry = geometryCounts[chunkIndex][i];
                const VkDeviceAddress geometryIndexAddress =
                    indices.buffer->bufferAddress() + indices.offset + chunk.indexOffsets[i];
                const VkDeviceAddress geometryPositionAddress =
                    positions.buffer->bufferAddress() + positions.offset + chunk.positionOffsets[i];
                const VkDeviceAddress geometryMaterialAddress =
                    (materials.buffer->bufferAddress() + materials.offset + chunk.materialOffsets[i]) |
                    materialTags[chunkIndex][i];

                data->indexBufferAddresses.push_back(geometryIndexAddress |
                                                     (geometry.narrowIndex ? RADIANCE_COMPACT_MESH_STREAM : 0));
                data->positionBufferAddresses.push_back(geometryPositionAddress |
                                                        (geometry.compactPosition ? RADIANCE_COMPACT_MESH_STREAM : 0));
                data->materialBufferAddresses.push_back(geometryMaterialAddress);

                const bool opaque = mcvr::chunkGeometry::isOpaqueBucket(bucket) ||
                                    (data->geometryTypes[i] == World::WORLD_SOLID &&
                                     !faceRules.needsAnyHit(data->geometryMaterialFlags[i]));
                const auto type = geometry.narrowIndex ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
                if (geometry.compactPosition)
                    blasGeometryBuilder->defineTriangleGeomrtry<glm::vec3>(geometryPositionAddress, geometry.vertices,
                                                                           geometryIndexAddress, geometry.indices,
                                                                           opaque, type);
                else
                    blasGeometryBuilder->defineTriangleGeomrtry<vk::VertexFormat::PositionVertex>(
                        geometryPositionAddress, geometry.vertices, geometryIndexAddress, geometry.indices, opaque,
                        type);
            }

            blasGeometryBuilder->endGeometries();
            VkBuildAccelerationStructureFlagsKHR flags = staticBlas && data->slotGeneration == 0 ?
                                                             VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR :
                                                             VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
            if (compact && data->slotGeneration == 0) flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
            blasBuilder->defineBuildProperty(flags)->querySizeInfo(device);
            builtPartitions.push_back({chunkIndex, partitionIndex});
        }
    }

    // Free each chunk's storage range at retirement, independently of batch scratch.
    auto blases = blasBatchBuilder
                      ->allocateBuffers(physicalDevice, device, vma, vk::BLASBatchBuilder::Storage::separate,
                                        arenas ? &arenas->accelerationStructures : nullptr)
                      ->build(device);
    for (size_t i = 0; i < builtPartitions.size(); i++) {
        const auto &ref = builtPartitions[i];
        auto &part = batchData[ref.chunkIndex]->blasPartitions[ref.partitionIndex];
        part.blas = blases[i];
        part.blasAddress = part.blas ? part.blas->blasDeviceAddress() : 0;
    }
    for (const auto &data : batchData) {
        if (data == nullptr || data->blasPartitions.empty()) continue;
        data->blas = data->blasPartitions.front().blas;
    }
    if (chunkCensusEnabled) {
        for (const auto &data : batchData) {
            if (data == nullptr) continue;
            for (const auto &buffer : chunkStorage(*data)) trackChunkBuffer(buffer, data->id, data->version);
            for (const auto &part : data->blasPartitions)
                if (part.blas)
                    trackChunkBuffer({part.blas->blasBuffer(), part.blas->storageOffset(), part.blas->storageBytes()},
                                     data->id, data->version);
        }
    }
    // After staging and AS descriptors exist, no GPU command references these
    // CPU arrays. Their lifetime must not grow with publication/frame retirement.
    for (const auto &data : batchData) {
        decltype(data->vertices){}.swap(data->vertices);
        decltype(data->indices){}.swap(data->indices);
        decltype(data->topologyVertexFlags){}.swap(data->topologyVertexFlags);
    }
}

struct ChunkBuildScheduler::BuildTimestamps {
    std::shared_ptr<vk::Device> device;
    VkQueryPool pool = VK_NULL_HANDLE;
    const uint64_t mask;
    const double period;
    std::map<VkFence, uint32_t> offsets;

    BuildTimestamps(std::shared_ptr<vk::Device> queueDevice, uint32_t validBits, double period, uint32_t slots)
        : device(std::move(queueDevice)),
          mask(validBits >= 64 ? UINT64_MAX : (uint64_t{1} << validBits) - 1),
          period(period) {
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = slots * 2;
        const auto result = vkCreateQueryPool(device->vkDevice(), &info, nullptr, &pool);
        if (result != VK_SUCCESS)
            mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "create chunk build timestamps");
    }

    ~BuildTimestamps() {
        vkDestroyQueryPool(device->vkDevice(), pool, nullptr);
    }

    void begin(VkCommandBuffer commands, VkFence fence) const {
        const auto index = offsets.at(fence);
        vkCmdResetQueryPool(commands, pool, index, 2);
        vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, index);
    }

    void end(VkCommandBuffer commands, VkFence fence) const {
        vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, offsets.at(fence) + 1);
    }

    std::optional<uint64_t> collect(VkFence fence, uint64_t batchId, bool compaction = false) const {
        std::array<uint64_t, 2> ticks{};
        const auto result = vkGetQueryPoolResults(device->vkDevice(), pool, offsets.at(fence), 2, sizeof(ticks),
                                                  ticks.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
        if (result == VK_NOT_READY) return std::nullopt;
        if (result != VK_SUCCESS)
            mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "read chunk build timestamps");
        const auto elapsed = static_cast<uint64_t>(((ticks[1] - ticks[0]) & mask) * period);
        if (mcvr::profile::enabled()) {
            mcvr::profile::emit(mcvr::profile::frame, 5,
                                compaction ? "chunk.batch.compaction-gpu-begin" : "chunk.batch.build-gpu-begin",
                                batchId, static_cast<uint64_t>((ticks[0] & mask) * period));
            mcvr::profile::emit(mcvr::profile::frame, 5,
                                compaction ? "chunk.batch.compaction-gpu-end" : "chunk.batch.build-gpu-end", batchId,
                                static_cast<uint64_t>((ticks[1] & mask) * period));
        }
        if (chunkPerformanceEnabled) {
            chunkPerformance.batchGpuNs += elapsed;
            ++chunkPerformance.batchGpuSamples;
            if (elapsed > 2'000'000) ++chunkPerformance.batchGpuOver2ms;
            auto peak = chunkPerformance.batchGpuPeakNs.load(std::memory_order_relaxed);
            while (elapsed > peak &&
                   !chunkPerformance.batchGpuPeakNs.compare_exchange_weak(peak, elapsed, std::memory_order_relaxed)) {}
        }
        return elapsed;
    }
};

ChunkBuildScheduler::ChunkBuildScheduler(mcvr::chunkInput::Queue &queuedIndex,
                                         std::vector<std::shared_ptr<Chunk1>> &chunks,
                                         std::vector<std::shared_ptr<ChunkBuildData>> &chunkBuildDatas,
                                         std::recursive_mutex &mutex,
                                         std::vector<ChunkPackedData> &chunkPackedData,
                                         uint64_t &chunkPackedRevision,
                                         mcvr::ExternalChunkHandleTable &externalHandles,
                                         uint32_t chunkBuildingBatchSize,
                                         uint32_t chunkBuildingTotalBatches)
    : queuedIndex_(queuedIndex),
      chunks_(chunks),
      chunkBuildDatas_(chunkBuildDatas),
      mutex_(mutex),
      chunkPackedData_(chunkPackedData),
      chunkPackedRevision_(chunkPackedRevision),
      externalHandles_(externalHandles),
      chunkBuildingBatchSize_(chunkBuildingBatchSize),
      chunkBuildingTotalBatches_(chunkBuildingTotalBatches) {
    auto framework = Renderer::instance().framework();
    auto device = framework->device();
    auto physicalDevice = framework->physicalDevice();


    bufferArenas_ = std::make_unique<mcvr::ChunkBufferArenas>(framework->vma(), device, true);

    const auto *singleQueue = std::getenv("RADIANCE_CHUNK_SINGLE_QUEUE");
    const bool forceSingleQueue = singleQueue && std::string_view(singleQueue) == "1";
    useSecondaryQueue_ = !forceSingleQueue && physicalDevice->hasSecondaryQueue() &&
                         physicalDevice->mainQueueIndex() == physicalDevice->secondaryQueueIndex();
    mcvr::log::info("ChunkBuildScheduler")
        << "secondary=" << useSecondaryQueue_ << " forced-single=" << forceSingleQueue << "; timeline completion"
        << std::endl;
    const auto family = useSecondaryQueue_ ? physicalDevice->secondaryQueueIndex() : physicalDevice->mainQueueIndex();
    commandPool_ = vk::CommandPool::create(physicalDevice, device, family);
    const auto *budgetOption = std::getenv("RADIANCE_GPU_BUILD_BUDGET");
    gpuBudgetEnabled_ = !budgetOption || std::string_view(budgetOption) != "0";
    if ((chunkPerformanceEnabled || gpuBudgetEnabled_) && chunkBuildingTotalBatches_ != 0) {
        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice->vkPhysicalDevice(), &count, nullptr);
        std::vector<VkQueueFamilyProperties> properties(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice->vkPhysicalDevice(), &count, properties.data());
        const auto validBits = properties.at(family).timestampValidBits;
        if (validBits)
            buildTimestamps_ = std::make_unique<BuildTimestamps>(
                device, validBits, physicalDevice->properties().limits.timestampPeriod, chunkBuildingTotalBatches_);
    }

    uint32_t numFences = chunkBuildingTotalBatches_;
    for (int i = 0; i < numFences; i++) {
        auto fence = vk::Fence::create(device);
        if (buildTimestamps_) buildTimestamps_->offsets.emplace(fence->vkFence(), uint32_t(i) * 2);
        freeFences_.push(std::move(fence));
        freeCommandBuffers_.push(vk::CommandBuffer::create(device, commandPool_));
    }
}

ChunkBuildScheduler::~ChunkBuildScheduler() {
    stopWorker();
}

void ChunkBuildScheduler::stopWorker() {
    worker_.stop();
}

void ChunkBuildScheduler::notifyWork() {
    worker_.notify();
}

mcvr::ChunkBuildWorker::Pause ChunkBuildScheduler::pauseWorker() {
    return worker_.pause();
}

VkResult ChunkBuildScheduler::compactBatch(ChunkBuildDataBatch &batch,
                                           const std::shared_ptr<vk::CommandBuffer> &commands,
                                           const std::shared_ptr<vk::Fence> &fence,
                                           uint32_t maximum) {
    mcvr::diag::AllocTraceTagScope allocationTag("Chunk BLAS compaction");
    auto framework = Renderer::instance().framework();
    auto device = framework->device();
    if (batch.compactionQueries) {
        uint32_t count = 0;
        for (const auto &data : batch.batchData) {
            if (data->slotGeneration != 0) continue;
            for (const auto &part : data->blasPartitions)
                if (part.blas) ++count;
        }
        batch.compactionSizes = batch.compactionQueries->read(count);
        batch.compactionQueries.reset();
    }
    const auto &sizes = batch.compactionSizes;
    batch.compactionUnits = 0;
    batch.profileCollected = false;
    // The build fence has completed. Hold only resources read by the copy.
    batch.blasBatchBuilder.reset();
    batch.geometryStaging.reset();
    batch.geometryUploads.clear();
    const auto reset = vkResetCommandBuffer(commands->vkCommandBuffer(), 0);
    if (reset != VK_SUCCESS) return reset;
    commands->begin(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
    if (buildTimestamps_) buildTimestamps_->begin(commands->vkCommandBuffer(), fence->vkFence());
    commands->barriersMemory({{.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                               .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                               .dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                               .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR}});
    auto *arena = bufferArenas_ ? &bufferArenas_->compactedStructures : nullptr;
    size_t index = 0;
    uint64_t savedBytes = 0;
    const auto previousCompacted = batch.compactionSources.size();
    batch.compactionSources.reserve(sizes.size());
    for (const auto &data : batch.batchData) {
        if (data->slotGeneration != 0) continue;
        for (auto &part : data->blasPartitions) {
            if (!part.blas) continue;
            const auto current = index++;
            if (current < batch.compactionCursor || batch.compactionUnits >= maximum) continue;
            batch.compactionCursor = current + 1;
            ++batch.compactionUnits;
            const auto size = sizes[current];
            const auto originalBytes = part.blas->storageBytes();
            if (!size || size >= originalBytes) continue;
            auto compacted = part.blas->recordCompaction(framework->vma(), commands, size, arena);
            batch.compactionSources.push_back(std::exchange(part.blas, std::move(compacted)));
            part.blasAddress = part.blas ? part.blas->blasDeviceAddress() : 0;
            savedBytes += originalBytes - size;
            if (chunkCensusEnabled)
                trackChunkBuffer({part.blas->blasBuffer(), part.blas->storageOffset(), part.blas->storageBytes()},
                                 data->id, data->version);
        }
        if (!data->blasPartitions.empty()) data->blas = data->blasPartitions.front().blas;
    }
    device->checkpoint(commands->vkCommandBuffer(), "chunk.BLAS.compact");
    if (buildTimestamps_) buildTimestamps_->end(commands->vkCommandBuffer(), fence->vkFence());
    commands->end();
    // Each prefix completes on the queue timeline. Publication remains held
    // until every partition has completed its final copy.
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands->vkCommandBuffer();
    auto result = vkResetFences(device->vkDevice(), 1, &fence->vkFence());
    if (result != VK_SUCCESS) return result;
    const auto queue = useSecondaryQueue_ ? device->secondaryQueue() : device->mainVkQueue();
    result = device->submit(queue, 1, &submit, fence->vkFence(), &batch.completionValue);
    profileBatch(batch, "chunk.batch.compaction-submit", mcvr::profile::enabled() ? mcvr::profile::now() : 0);
    profileBatch(batch, "chunk.batch.signal-timeline", batch.completionValue);
    if (result == VK_SUCCESS && chunkPerformanceEnabled) {
        chunkPerformance.compactedSections.fetch_add(batch.compactionSources.size() - previousCompacted,
                                                     std::memory_order_relaxed);
        chunkPerformance.compactedBytes.fetch_add(savedBytes, std::memory_order_relaxed);
    }
    return result;
}

void ChunkBuildScheduler::pollBatches(bool wait, bool allowCompaction) {
    auto framework = Renderer::instance().framework();
    auto device = framework->device();
    std::lock_guard pipeline(pipelineMutex_);
    auto fence = buildingFences_.begin();
    auto commands = buildingCommandBuffers_.begin();
    auto batch = buildingBatches_.begin();
    while (fence != buildingFences_.end()) {
        const auto queue = useSecondaryQueue_ ? device->secondaryQueue() : device->mainVkQueue();
        const VkResult result = device->waitSubmission(queue, (*batch)->completionValue, wait ? UINT64_MAX : 0);
        if (result == VK_TIMEOUT || result == VK_NOT_READY) {
            ++fence;
            ++commands;
            ++batch;
            continue;
        }
        if (result != VK_SUCCESS) {
            framework->recordFailure(result, "vkWaitForFences(chunk worker)");
            return;
        }
        // Timeline completion covers every command. The pool fence may finish signaling
        // just after that signal operation, so settle it before resetting/reusing the fence.
        const auto fenceResult = vkWaitForFences(device->vkDevice(), 1, &(*fence)->vkFence(), VK_TRUE, UINT64_MAX);
        if (fenceResult != VK_SUCCESS) {
            framework->recordFailure(fenceResult, "settle chunk pool fence after timeline");
            return;
        }
        mcvr::diagnostics::device_loss::note("chunk-fence-completed", result, 0, 0,
                                             (uint64_t)(*commands)->vkCommandBuffer(), (uint64_t)(*fence)->vkFence());
        const bool copying = !(*batch)->compactionSizes.empty();
        using Work = mcvr::chunkScheduling::FrameGpuBudget::Work;
        if (!(*batch)->profileCollected) {
            if (buildTimestamps_) {
                const auto elapsed = buildTimestamps_->collect((*fence)->vkFence(), (*batch)->profileBatchId, copying);
                if (!elapsed) {
                    ++fence;
                    ++commands;
                    ++batch;
                    continue;
                }
                if ((*batch)->reservedGpuNs) {
                    gpuBudget_.beginFrame(gpuBudgetFrame_.load(std::memory_order_relaxed));
                    gpuBudget_.complete((*batch)->reservedGpuNs, *elapsed,
                                        copying ? (*batch)->compactionUnits : (*batch)->batchData.size(),
                                        copying ? Work::compaction : Work::build);
                }
            }
            (*batch)->reservedGpuNs = 0;
            (*batch)->profileCollected = true;
        }
        if ((*batch)->compactionQueries || (copying && (*batch)->compactionCursor < (*batch)->compactionSizes.size())) {
            const bool budgeted = !wait && !useSecondaryQueue_ && gpuBudgetFrame_.load(std::memory_order_relaxed);
            const auto maximum =
                budgeted ? gpuBudget_.admissionLimit(UINT32_MAX, (*batch)->interactive, Work::compaction) : UINT32_MAX;
            if (!allowCompaction || maximum == 0) {
                ++fence;
                ++commands;
                ++batch;
                continue;
            }
            const auto compact = compactBatch(**batch, *commands, *fence, maximum);
            if (compact != VK_SUCCESS) {
                framework->recordFailure(compact, "submit compacted chunk BLAS prefix");
                return;
            }
            if (budgeted)
                (*batch)->reservedGpuNs =
                    gpuBudget_.charge((*batch)->compactionUnits, (*batch)->interactive, Work::compaction);
            if (!wait) {
                ++fence;
                ++commands;
                ++batch;
            }
            continue;
        }
        if (chunkPerformanceEnabled) {
            ++chunkPerformance.batchCompleteCount;
            if ((*batch)->submittedAt.time_since_epoch().count())
                chunkPerformance.batchQueueGpuWallNs += elapsedNs((*batch)->submittedAt);
        }
        for (const auto &data : (*batch)->batchData) {
            noteFlow(Flow::complete);
            mcvr::chunkTrace::note("gpu-complete", data->id, data->version, 0, data->slotGeneration);
            data->completion = mcvr::scene::Completion::gpuComplete;
        }
        const VkResult reset = vkResetFences(device->vkDevice(), 1, &(*fence)->vkFence());
        if (reset != VK_SUCCESS) {
            framework->recordFailure(reset, "vkResetFences(chunk worker)");
            return;
        }
        const VkResult resetCommands = vkResetCommandBuffer((*commands)->vkCommandBuffer(), 0);
        if (resetCommands != VK_SUCCESS) {
            framework->recordFailure(resetCommands, "vkResetCommandBuffer(chunk worker)");
            return;
        }
        // The fence completed every transfer/build use. Keep only publication
        // owners, not the upload and BLAS scratch allocation for another frame.
        (*batch)->blasBatchBuilder.reset();
        (*batch)->geometryStaging.reset();
        (*batch)->geometryUploads.clear();
        (*batch)->compactionSources.clear();
        profileBatch(**batch, "chunk.batch.complete", mcvr::profile::enabled() ? mcvr::profile::now() : 0);
        auto ready = *batch;
        // GPU completion releases recording capacity independently of the next
        // render frame. Publication data still holds section/byte credits.
        freeFences_.push(*fence);
        freeCommandBuffers_.push(*commands);
        fence = buildingFences_.erase(fence);
        commands = buildingCommandBuffers_.erase(commands);
        batch = buildingBatches_.erase(batch);
        {
            std::lock_guard completed(completedMutex_);
            completed_.push_back({std::move(ready)});
        }
    }
}

void ChunkBuildScheduler::publishCompleted(FrameworkContext *context, bool drainAll) {
    std::vector<Completed> ready;
    {
        mcvr::profile::Scope waiting("chunk.publish.completed-lock");
        std::lock_guard lock(completedMutex_);
        if (drainAll || completed_.empty()) {
            ready.swap(completed_);
        } else {
            // Drain all interactive chunks immediately and pace background batches (up to 2/frame)
            // so a burst of completed background sections publishes smoothly across frames.
            std::vector<Completed> deferred;
            size_t backgroundCount = 0;
            ready.reserve(completed_.size());
            for (auto &entry : completed_) {
                const bool isInteractive = entry.batch && entry.batch->interactive;
                if (isInteractive || backgroundCount < 2) {
                    if (!isInteractive) ++backgroundCount;
                    ready.push_back(std::move(entry));
                } else {
                    deferred.push_back(std::move(entry));
                }
            }
            completed_.swap(deferred);
        }
    }
    if (ready.empty()) return;
    auto framework = Renderer::instance().framework();
    auto device = framework->device();
    uint64_t completedValue = 0;
    for (const auto &entry : ready) {
        profileBatch(*entry.batch, "chunk.batch.publish", mcvr::profile::enabled() ? mcvr::profile::now() : 0);
        profileBatch(*entry.batch, "chunk.batch.publish-timeline", entry.batch->completionValue);
        framework->frameResourceRetainer().retainAsync(entry.batch);
        completedValue = std::max(completedValue, entry.batch->completionValue);
    }
    if (completedValue) {
        const auto buildQueue = useSecondaryQueue_ ? device->secondaryQueue() : device->mainVkQueue();
        const auto semaphore = device->submissionTimeline(buildQueue);
        if (context) {
            context->pendingChunkWaits.push_back({semaphore, completedValue});
        } else {
            constexpr VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                                                   VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR |
                                                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
            const VkTimelineSemaphoreSubmitInfo value{.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
                                                      .waitSemaphoreValueCount = 1,
                                                      .pWaitSemaphoreValues = &completedValue};
            const VkSubmitInfo wait{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                    .pNext = &value,
                                    .waitSemaphoreCount = 1,
                                    .pWaitSemaphores = &semaphore,
                                    .pWaitDstStageMask = &stage};
            const auto result = device->submit(device->mainVkQueue(), 1, &wait, VK_NULL_HANDLE);
            if (result != VK_SUCCESS) {
                framework->recordFailure(result, "submit chunk publication timeline wait");
                return;
            }
        }
    }
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    for (const auto &entry : ready) {
        for (const auto &data : entry.batch->batchData) {
            releaseChunkBuildDataStaging(data);
            if (externalHandles_.isCurrent(uint32_t(data->id), data->slotGeneration) &&
                chunks_[data->id]->enqueue(data))
                storeChunkPackedData(chunkPackedData_, chunkPackedRevision_, data->id, data->x, data->y, data->z,
                                     data->geometryCount, data->lightCount,
                                     data->lightBuffer ? data->lightBuffer->bufferAddress() : 0);
        }
        selectedCount_.fetch_sub(entry.batch->batchData.size());
        selectedBytes_.fetch_sub(entry.batch->reservedInputBytes);
    }
    notifyWork();
}

void ChunkBuildScheduler::tryCheckBatchesFinish(FrameworkContext *context) {
    if (!useSecondaryQueue_) pollBatches(false, false);
    publishCompleted(context, false);
}

void ChunkBuildScheduler::waitAllBatchesFinish() {
    stopWorker();
    pollBatches(true);
    publishCompleted(nullptr, true);
    // World leave/reload may clear the frame retainer immediately after this
    // boundary. Consume the publication waits before their semaphore owners retire.
    auto framework = Renderer::instance().framework();
    if (!framework->isDeviceLost()) framework->waitRenderQueueIdle();
}

void ChunkBuildScheduler::tryScheduleBatches(uint32_t maxBatchSize, uint64_t recordingFrame) {
    if (gpuBudgetEnabled_ && buildTimestamps_ && recordingFrame)
        gpuBudgetFrame_.store(recordingFrame, std::memory_order_relaxed);
    bool wakeWorker;
    {
        std::lock_guard lock(mutex_);

        if (mcvr::profile::flowAuditEnabled()) {
            drainFlow();
            auto physicalDevice = Renderer::instance().framework()->physicalDevice();
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scheduler.background", useSecondaryQueue_ ? 1 : 0, 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scheduler.main-family",
                                physicalDevice->mainQueueIndex(), 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scheduler.secondary-family",
                                physicalDevice->secondaryQueueIndex(), 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.backlog.queued", queuedIndex_.size(), 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.backlog.selected", selectedCount_.load(),
                                selectedBytes_.load());
        }
        auto world = Renderer::instance().world();
        auto next = glm::dvec3(world->getCameraPos());
        bool moved = next != camera_;
        camera_ = next;
        // Spaces belong to the render thread. Workers only consume this immutable value
        // under mutex_; plot coordinates must never be compared to the world camera.
        uint64_t inspected = 0;
        // Only external slots can have a space transform. Main-world positions
        // already belong to their immutable prepared input.
        for (auto id : queuedIndex_.slotsFrom(externalHandles_.primaryCount())) {
            ++inspected;
            const auto &chunk = chunks_[id];
            auto &data = chunkBuildDatas_[id];
            if (!data || !chunk->hasCustomTransform) continue;
            const auto *pose = chunk->space ?
                                   (chunk->retiredSpace                        ? &*chunk->retiredSpace :
                                    world->spaceState().contains(chunk->space) ? &world->spaceState().at(chunk->space) :
                                                                                 nullptr) :
                                   nullptr;
            if (chunk->space && !pose) {
                data->schedulingPosition.reset();
                continue;
            }
            auto matrix = pose ? pose->matrix * chunk->customTransform : chunk->customTransform;
            auto position = glm::dvec3(matrix * glm::dvec4(8, 8, 8, 1));
            auto halfExtents =
                (glm::abs(glm::dvec3(matrix[0])) + glm::abs(glm::dvec3(matrix[1])) + glm::abs(glm::dvec3(matrix[2]))) *
                8.0;
            moved |= !data->schedulingPosition || *data->schedulingPosition != position;
            moved |= data->schedulingHalfExtents != halfExtents || data->schedulingSource != chunk->space;
            data->schedulingPosition = position;
            data->schedulingHalfExtents = halfExtents;
            data->schedulingSource = chunk->space;
        }
        if (mcvr::profile::flowAuditEnabled())
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scheduler.reposition-entries", inspected,
                                queuedIndex_.size());
        wakeWorker = moved && !queuedIndex_.empty();
    }
    if (!useSecondaryQueue_) return;
    auto framework = Renderer::instance().framework();
    if (!worker_.running())
        worker_.start(
            [this, framework](std::stop_token stop) -> mcvr::ChunkBuildWorker::Result {
                if (!framework->isRunning()) return mcvr::ChunkBuildWorker::State::stop;
                mcvr::failure::throwIfFatal();
                pollBatches(false);
                if (stop.stop_requested()) return mcvr::ChunkBuildWorker::State::stop;
                mcvr::failure::throwIfFatal();
                scheduleBatches(chunkBuildingBatchSize_);
                uint64_t submitted = 0;
                {
                    std::lock_guard pipeline(pipelineMutex_);
                    if (!buildingBatches_.empty()) submitted = buildingBatches_.front()->completionValue;
                }
                if (submitted) {
                    const auto result =
                        framework->device()->waitSubmission(framework->device()->secondaryQueue(), submitted);
                    if (result != VK_SUCCESS) {
                        framework->recordFailure(result, "wait background chunk timeline");
                        return mcvr::ChunkBuildWorker::State::stop;
                    }
                    return mcvr::ChunkBuildWorker::State::busy;
                }
                std::lock_guard lock(mutex_);
                if (!queuedIndex_.empty())
                    return {mcvr::ChunkBuildWorker::State::idle,
                            mcvr::chunkScheduling::Clock::now() + mcvr::chunkScheduling::backgroundWait};
                return mcvr::ChunkBuildWorker::State::idle;
            },
            [framework](std::exception_ptr failure) noexcept {
                try {
                    std::rethrow_exception(failure);
                } catch (const mcvr::failure::FatalError &error) {
                    mcvr::failure::record(error.kind(), error.result(), error.operation(), error.what());
                    framework->recordFailure(error.result(), "chunk worker");
                } catch (const std::exception &error) {
                    mcvr::failure::record(mcvr::failure::Kind::runtime, VK_ERROR_UNKNOWN, "chunk worker", error.what());
                    framework->recordFailure(VK_ERROR_UNKNOWN, "chunk worker");
                } catch (...) {
                    mcvr::failure::record(mcvr::failure::Kind::runtime, VK_ERROR_UNKNOWN, "chunk worker",
                                          "unknown exception");
                    framework->recordFailure(VK_ERROR_UNKNOWN, "chunk worker");
                }
            });
    if (wakeWorker || recordingFrame) notifyWork();
}

void ChunkBuildScheduler::finishFrame(uint64_t frame) {
    if (useSecondaryQueue_) return;
    if (gpuBudgetEnabled_ && buildTimestamps_) {
        gpuBudgetFrame_.store(frame, std::memory_order_relaxed);
        gpuBudget_.beginFrame(frame);
    }
    pollBatches(false, true);
    scheduleBatches(chunkBuildingBatchSize_);
}

void ChunkBuildScheduler::scheduleBatches(uint32_t maxBatchSize) {
    if (!Renderer::instance().framework()->isRunning()) return;
    uint32_t submittedThisFrame = 0;
    uint64_t submittedBytes = 0;
    const auto roundStart = mcvr::chunkScheduling::Clock::now();
    while (mcvr::chunkScheduling::withinBudget(submittedThisFrame, submittedBytes,
                                               mcvr::chunkScheduling::Clock::now() - roundStart)) {
        std::shared_ptr<vk::Fence> fence;
        std::shared_ptr<vk::CommandBuffer> commandBuffer;
        std::shared_ptr<ChunkBuildDataBatch> chunkBuildDataBatch;
        {
            std::unique_lock<std::recursive_mutex> lock(mutex_);
            std::unique_lock pipeline(pipelineMutex_);
            auto remaining = mcvr::chunkScheduling::remainingSections(selectedCount_.load(), maxBatchSize);
            const auto budgetFrame = gpuBudgetFrame_.load(std::memory_order_relaxed);
            if (freeFences_.empty() || freeCommandBuffers_.empty() || remaining == 0) return;
            // Reject stale work before packing or reserving GPU storage. A slot generation and
            // its latest requested mesh revision must both still match.
            for (auto it = queuedIndex_.begin(); it != queuedIndex_.end();) {
                auto slot = it->first;
                auto &data = chunkBuildDatas_[slot];
                if (!data || !externalHandles_.isCurrent(uint32_t(slot), data->slotGeneration) ||
                    data->version != chunks_[slot]->desiredVersion) {
                    noteFlow(Flow::stale);
                    data = nullptr;
                    it = queuedIndex_.erase(it);
                } else
                    ++it;
            }
            if (queuedIndex_.empty()) return;
            bool interactive = false;
            auto oldest = mcvr::chunkScheduling::Clock::now();
            for (auto id : queuedIndex_.slots()) {
                interactive |= chunkBuildDatas_[id]->priority > 0;
                oldest = std::min(oldest, chunkBuildDatas_[id]->queuedAt);
            }
            if (budgetFrame) {
                gpuBudget_.beginFrame(budgetFrame);
                remaining = gpuBudget_.admissionLimit(remaining, interactive);
                if (!remaining) return;
            }
            if (!mcvr::chunkScheduling::ready(interactive, uint32_t(queuedIndex_.size()), maxBatchSize,
                                              mcvr::chunkScheduling::Clock::now() - oldest))
                return;
            // Small interactive batches do not wait to fill. Weighted admission keeps old
            // background owners progressing without placing the entire old queue before interaction.
            const uint64_t inFlightBytes = selectedBytes_.load();
            chunkBuildDataBatch =
                ChunkBuildDataBatch::create(interactive ? std::min(4u, remaining) : remaining, queuedIndex_, chunks_,
                                            chunkBuildDatas_, camera_, inFlightBytes, admissionSequence_,
                                            interactive ? mcvr::chunkScheduling::uploadBudget :
                                                          uploadPacer_.available(mcvr::chunkScheduling::Clock::now()),
                                            sourceCursor_, &selectionScratch_);
            if (chunkBuildDataBatch->batchData.empty()) return;
            chunkBuildDataBatch->interactive = interactive;
            admissionSequence_ += chunkBuildDataBatch->batchData.size();
            const auto previousBytes = submittedBytes;
            for (const auto &data : chunkBuildDataBatch->batchData) submittedBytes += data->inputBytes();
            selectedCount_ += chunkBuildDataBatch->batchData.size();
            noteFlow(Flow::admitted, chunkBuildDataBatch->batchData.size());
            chunkBuildDataBatch->reservedInputBytes = submittedBytes - previousBytes;
            if (budgetFrame)
                chunkBuildDataBatch->reservedGpuNs =
                    gpuBudget_.charge(chunkBuildDataBatch->batchData.size(), interactive);
            selectedBytes_ += chunkBuildDataBatch->reservedInputBytes;
            ++preparingBatches_;
            fence = freeFences_.front();
            freeFences_.pop();
            commandBuffer = freeCommandBuffers_.front();
            freeCommandBuffers_.pop();
        }

        const auto batchBuildStart = std::chrono::steady_clock::now();
        // Admission includes CPU batch assembly as well as GPU submission. This keeps a burst of
        // light-only or otherwise upload-free batches from consuming an unbounded frame budget.
        submittedThisFrame++;
        for (const auto &data : chunkBuildDataBatch->batchData)
            mcvr::chunkTrace::note("build-prepare", data->id, data->version, 0, data->slotGeneration);
        const bool compact = staticBlas;
        vk::StagingQueueScope stagingQueue(useSecondaryQueue_);
        chunkBuildDataBatch->build(compact, bufferArenas_.get());
        mcvr::failure::throwIfFatal();
        if (chunkPerformanceEnabled) {
            chunkPerformance.batchBuildCount.fetch_add(1, std::memory_order_relaxed);
            chunkPerformance.batchBuildCpuNs.fetch_add(elapsedNs(batchBuildStart), std::memory_order_relaxed);
        }

        {
            std::unique_lock owner(mutex_);
            const bool current = std::any_of(
                chunkBuildDataBatch->batchData.begin(), chunkBuildDataBatch->batchData.end(), [&](const auto &data) {
                    return externalHandles_.isCurrent(uint32_t(data->id), data->slotGeneration) &&
                           data->version == chunks_[data->id]->desiredVersion;
                });
            if (!current) {
                selectedCount_ -= chunkBuildDataBatch->batchData.size();
                selectedBytes_ -= chunkBuildDataBatch->reservedInputBytes;
                std::lock_guard pipeline(pipelineMutex_);
                if (chunkBuildDataBatch->reservedGpuNs) gpuBudget_.complete(chunkBuildDataBatch->reservedGpuNs, 0, 0);
                --preparingBatches_;
                freeFences_.push(fence);
                freeCommandBuffers_.push(commandBuffer);
                continue;
            }
        }

        bool hasLightUploads = false;
        for (const auto &chunkBuildData : chunkBuildDataBatch->batchData) {
            if (chunkBuildData->lightBuffer != nullptr) {
                hasLightUploads = true;
                break;
            }
        }

        if (chunkBuildDataBatch->blasBatchBuilder == nullptr && !hasLightUploads) {
            for (const auto &data : chunkBuildDataBatch->batchData) data->completion = mcvr::scene::Completion::empty;
            std::lock_guard pipeline(pipelineMutex_);
            if (chunkBuildDataBatch->reservedGpuNs) gpuBudget_.complete(chunkBuildDataBatch->reservedGpuNs, 0, 0);
            freeFences_.push(fence);
            freeCommandBuffers_.push(commandBuffer);
            --preparingBatches_;
            {
                std::lock_guard completed(completedMutex_);
                completed_.push_back({chunkBuildDataBatch});
            }
            continue;
        }

        auto framework = Renderer::instance().framework();
        auto device = framework->device();
        auto physicalDevice = framework->physicalDevice();
        const auto queueFamilyIndex =
            useSecondaryQueue_ ? physicalDevice->secondaryQueueIndex() : physicalDevice->mainQueueIndex();

        commandBuffer->begin();
        if (buildTimestamps_) buildTimestamps_->begin(commandBuffer->vkCommandBuffer(), fence->vkFence());
        // Every chunk's geometry streams are filled from the batch staging buffer.
        if (!chunkBuildDataBatch->geometryUploads.empty())
            chunkBuildDataBatch->geometryStaging->record(commandBuffer->vkCommandBuffer());
        for (const auto &upload : chunkBuildDataBatch->geometryUploads) {
            const VkBufferCopy region{chunkBuildDataBatch->geometryStaging->offset() + upload.stagingOffset,
                                      upload.destinationOffset, upload.bytes};
            vkCmdCopyBuffer(commandBuffer->vkCommandBuffer(), chunkBuildDataBatch->geometryStaging->buffer(),
                            upload.buffer->vkBuffer(), 1, &region);
        }
        for (const auto &chunkBuildData : chunkBuildDataBatch->batchData) {
            if (chunkBuildData->lightBuffer != nullptr) { chunkBuildData->lightBuffer->uploadToBuffer(commandBuffer); }
        }

        if (!chunkBuildDataBatch->geometryUploads.empty()) {
            // Same queue family on both sides, so one global barrier covers all chunk streams.
            commandBuffer->barriersMemory({{
                .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                                VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            }});
        }

        std::vector<vk::CommandBuffer::BufferMemoryBarrier> lightBarriers;
        for (const auto &chunkBuildData : chunkBuildDataBatch->batchData) {
            if (chunkBuildData->lightBuffer == nullptr) { continue; }

            lightBarriers.push_back({
                .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                .srcQueueFamilyIndex = queueFamilyIndex,
                .dstQueueFamilyIndex = queueFamilyIndex,
                .buffer = chunkBuildData->lightBuffer,
            });
        }
        if (!lightBarriers.empty()) { commandBuffer->barriersBufferImage(lightBarriers, {}); }

        if (chunkBuildDataBatch->blasBatchBuilder != nullptr) {
            device->checkpoint(commandBuffer->vkCommandBuffer(), "chunk.BLAS.build");
            chunkBuildDataBatch->blasBatchBuilder->submit(commandBuffer);
            if (compact) {
                std::vector<VkAccelerationStructureKHR> handles;
                for (const auto &data : chunkBuildDataBatch->batchData) {
                    if (data->slotGeneration != 0) continue;
                    for (const auto &part : data->blasPartitions)
                        if (part.blas) handles.push_back(part.blas->blas());
                }
                if (!handles.empty()) {
                    auto queries =
                        std::make_unique<vk::BLASCompactionQueries>(device, static_cast<uint32_t>(handles.size()));
                    queries->record(commandBuffer, handles);
                    chunkBuildDataBatch->compactionQueries = std::move(queries);
                }
            }
        }
        device->checkpoint(commandBuffer->vkCommandBuffer(), "chunk.batch.end");
        if (buildTimestamps_) buildTimestamps_->end(commandBuffer->vkCommandBuffer(), fence->vkFence());
        commandBuffer->end();

        VkSubmitInfo vkSubmitInfo = {};
        vkSubmitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        vkSubmitInfo.commandBufferCount = 1;
        vkSubmitInfo.pCommandBuffers = &commandBuffer->vkCommandBuffer();

        const auto submitStart = std::chrono::steady_clock::now();
        mcvr::failure::throwIfFatal();
        if (!framework->isRunning()) return;
        const auto queue = useSecondaryQueue_ ? device->secondaryQueue() : device->mainVkQueue();
        const VkResult submitResult =
            device->submit(queue, 1, &vkSubmitInfo, fence->vkFence(), &chunkBuildDataBatch->completionValue);
        profileBatch(*chunkBuildDataBatch, "chunk.batch.build-submit",
                     mcvr::profile::enabled() ? mcvr::profile::now() : 0);
        profileBatch(*chunkBuildDataBatch, "chunk.batch.signal-timeline", chunkBuildDataBatch->completionValue);
        mcvr::diagnostics::device_loss::note(
            "chunk-queue-submit", submitResult, static_cast<uint32_t>(chunkBuildDataBatch->batchData.size()), 0,
            (uint64_t)commandBuffer->vkCommandBuffer(), (uint64_t)fence->vkFence(), 0,
            (uint64_t)(useSecondaryQueue_ ? device->secondaryQueue() : device->mainVkQueue()));
        if (chunkPerformanceEnabled) {
            chunkPerformance.batchSubmitCount.fetch_add(1, std::memory_order_relaxed);
            chunkPerformance.batchSubmitCpuNs.fetch_add(elapsedNs(submitStart), std::memory_order_relaxed);
        }
        if (submitResult != VK_SUCCESS) {
            framework->recordFailure(submitResult, "vkQueueSubmit(chunk build)");
            commandBuffer->reset();
            std::lock_guard pipeline(pipelineMutex_);
            --preparingBatches_;
            freeFences_.push(fence);
            freeCommandBuffers_.push(commandBuffer);
            for (const auto &chunkBuildData : chunkBuildDataBatch->batchData) {
                releaseChunkBuildDataStaging(chunkBuildData);
            }
            return;
        }

        uploadPacer_.consumed(chunkBuildDataBatch->reservedInputBytes, mcvr::chunkScheduling::Clock::now());

        for (const auto &data : chunkBuildDataBatch->batchData)
            mcvr::chunkTrace::note("build-submit", data->id, data->version, 0, data->slotGeneration);
        if (mcvr::chunkTrace::enabled) {
            uint64_t bytes = 0;
            for (const auto &upload : chunkBuildDataBatch->geometryUploads) bytes += upload.bytes;
            for (const auto &data : chunkBuildDataBatch->batchData)
                if (data->lightBuffer) bytes += data->lightBuffer->size();
            // Payload buffers submitted by this chunk batch; excludes AS scratch/output, TLAS and SDK memory.
            mcvr::chunkTrace::note("upload-bytes", int64_t(bytes), int64_t(chunkBuildDataBatch->batchData.size()));
        }
        if (chunkPerformanceEnabled) chunkBuildDataBatch->submittedAt = std::chrono::steady_clock::now();
        std::lock_guard pipeline(pipelineMutex_);
        --preparingBatches_;
        buildingFences_.push_back(fence);
        buildingCommandBuffers_.push_back(commandBuffer);
        buildingBatches_.push_back(chunkBuildDataBatch);
    }
}

uint32_t ChunkBuildScheduler::chunkBuildingBatchSize() {
    return chunkBuildingBatchSize_;
}

uint32_t ChunkBuildScheduler::chunkBuildingTotalBatches() {
    return chunkBuildingTotalBatches_;
}

size_t ChunkBuildScheduler::pendingBuildCount() const {
    return preparingBatches_.load();
}

size_t ChunkBuildScheduler::activeBatchCount() const {
    std::lock_guard lock(pipelineMutex_);
    std::lock_guard completed(completedMutex_);
    return buildingBatches_.size() + completed_.size();
}

std::pair<uint64_t, uint64_t> ChunkBuildScheduler::pendingInput() const {
    return {selectedCount_.load(), selectedBytes_.load()};
}

void ChunkBuildScheduler::collectInFlightBuffers(
    std::set<std::weak_ptr<vk::DeviceLocalBuffer>, std::owner_less<std::weak_ptr<vk::DeviceLocalBuffer>>> &buffers)
    const {
    std::lock_guard pipeline(pipelineMutex_);
    auto collect = [&](const auto &batch) {
        for (const auto &source : batch->compactionSources) buffers.insert(source->blasBuffer());
        for (const auto &data : batch->batchData) {
            for (const auto &buffer : {data->indexBuffer, data->positionBuffer, data->materialBuffer})
                if (buffer) buffers.insert(buffer.buffer);
            if (data->lightBuffer) buffers.insert(data->lightBuffer);
            for (const auto &part : data->blasPartitions)
                if (part.blas) buffers.insert(part.blas->blasBuffer());
        }
    };
    for (const auto &batch : buildingBatches_) collect(batch);
    std::lock_guard completed(completedMutex_);
    for (const auto &entry : completed_) collect(entry.batch);
}

std::string Chunks::orphanCensus() {
    if (!chunkCensusEnabled) return {};
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    std::set<std::weak_ptr<vk::DeviceLocalBuffer>, std::owner_less<std::weak_ptr<vk::DeviceLocalBuffer>>> owned;
    for (const auto &chunk : chunks_) {
        if (chunk == nullptr) continue;
        for (const auto &buffer : chunkStorage(*chunk))
            if (buffer) owned.insert(buffer.buffer);
        for (const auto &part : chunk->blasPartitions)
            if (part.blas) owned.insert(part.blas->blasBuffer());
    }
    if (chunkBuildScheduler_ != nullptr) chunkBuildScheduler_->collectInFlightBuffers(owned);
    std::lock_guard trackedLock(trackedChunkBuffersMutex);
    uint64_t alive = 0, aliveBytes = 0, orphans = 0, orphanBytes = 0;
    std::map<long, uint64_t> owners;
    std::ostringstream samples;
    int sampled = 0;
    std::erase_if(trackedChunkBuffers, [&](const TrackedChunkBuffer &tracked) {
        auto buffer = tracked.buffer.lock();
        if (!buffer) return true;
        ++alive;
        aliveBytes += tracked.size;
        if (!owned.contains(tracked.buffer)) {
            const long others = buffer.use_count() - 1;
            ++orphans;
            orphanBytes += tracked.size;
            ++owners[others];
            if (sampled < 4 && tracked.id >= 0 && tracked.id < static_cast<int64_t>(chunks_.size())) {
                const auto &chunk = chunks_[tracked.id];
                samples << ' ' << tracked.id << ':' << tracked.version << "/blas" << chunk->blasVersion << "/desired"
                        << chunk->desiredVersion << "/owners" << others;
                ++sampled;
            }
        }
        return false;
    });
    std::ostringstream result;
    result << " tracked=" << alive << " trackedBytes=" << aliveBytes << " orphans=" << orphans
           << " orphanBytes=" << orphanBytes << " orphanOwners=";
    for (const auto &[count, buffers] : owners) result << count << 'x' << buffers << ',';
    result << " samples=" << samples.str();
    return result.str();
}

ChunkBuildScheduler::Census ChunkBuildScheduler::census() const {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    std::lock_guard pipeline(pipelineMutex_);
    Census result;
    result.queued = queuedIndex_.size();
    auto collect = [&](const auto &batch) {
        ++result.batches;
        result.chunks += batch->batchData.size();
        for (const auto &source : batch->compactionSources) result.bytes += source->storageBytes();
        for (const auto &data : batch->batchData) {
            for (const auto &buffer : chunkStorage(*data))
                if (buffer) result.bytes += buffer.size;
            for (const auto &part : data->blasPartitions)
                if (part.blas) result.bytes += part.blas->storageBytes();
        }
    };
    for (const auto &batch : buildingBatches_) collect(batch);
    std::lock_guard completed(completedMutex_);
    for (const auto &entry : completed_) collect(entry.batch);
    return result;
}

float Chunk1::buildFactor(std::chrono::steady_clock::time_point currentTime, glm::vec3 cameraPos, glm::vec3 chunkPos) {
    double tDiff = std::chrono::duration<double, std::milli>(currentTime - lastUpdate).count();
    double dDiff = glm::distance(cameraPos, chunkPos);

    double tScore = 1 - exp(-tDiff / T_HALF);
    double nearScore = 1 / (1 + pow(dDiff / D_HALF, D_SENSITIVITY));
    double dScore = D_PRIORITY_FLOOR + (1.0 - D_PRIORITY_FLOOR) * nearScore;
    double score = pow(tScore, T_WEIGHT) * pow(dScore, D_WEIGHT);

    return score;
}

bool Chunk1::enqueue(std::shared_ptr<ChunkBuildData> chunkBuildData) {
    auto framework = Renderer::instance().framework();
    auto &frr = framework->frameResourceRetainer();

    lastUpdate = std::chrono::steady_clock::now();

    const mcvr::scene::ResourceVersion built{chunkBuildData->slotGeneration, uint64_t(chunkBuildData->id),
                                             chunkBuildData->version};
    const mcvr::scene::ResourceVersion desired{chunkBuildData->slotGeneration, uint64_t(chunkBuildData->id),
                                               desiredVersion};
    if (mcvr::scene::mayPublish(desired, built, blasVersion, chunkBuildData->completion)) {
        if (publicationHeld) {
            noteFlow(Flow::held);
            mcvr::chunkTrace::note("publish-held", chunkBuildData->id, chunkBuildData->version, 0,
                                   chunkBuildData->slotGeneration);
            heldBuild = std::move(chunkBuildData);
            heldEmpty.reset();
            return false;
        }
        if (scenePublications) scenePublications->changed(sceneSlot, bool(chunkBuildData->blas));
        sceneMetadataCache.reset();
        blasVersion = chunkBuildData->version;
        settledVersion = blasVersion;
        if (mcvr::profile::flowAuditEnabled()) {
            noteFlow(Flow::published);
            const auto age = elapsedNs(chunkBuildData->queuedAt);
            flowPublishNs.fetch_add(age, std::memory_order_relaxed);
            auto maximum = flowPublishMaxNs.load();
            while (age > maximum && !flowPublishMaxNs.compare_exchange_weak(maximum, age)) {}
        }
        mcvr::chunkTrace::note("publish", chunkBuildData->id, blasVersion, 0, chunkBuildData->slotGeneration);
        x = chunkBuildData->x;
        y = chunkBuildData->y;
        z = chunkBuildData->z;

        frr.retainAsync(blas);
        for (auto &part : blasPartitions) frr.retainAsync(part.blas);
        blas = chunkBuildData->blas;
        blasPartitions = std::move(chunkBuildData->blasPartitions);

        frr.retainAsync(indexBufferAddresses);
        indexBufferAddresses =
            std::make_shared<std::vector<VkDeviceAddress>>(std::move(chunkBuildData->indexBufferAddresses));

        frr.retainAsync(positionBufferAddresses);
        positionBufferAddresses =
            std::make_shared<std::vector<VkDeviceAddress>>(std::move(chunkBuildData->positionBufferAddresses));

        frr.retainAsync(materialBufferAddresses);
        materialBufferAddresses =
            std::make_shared<std::vector<VkDeviceAddress>>(std::move(chunkBuildData->materialBufferAddresses));

        frr.retainAsync(indexBuffer.buffer);
        indexBuffer = chunkBuildData->indexBuffer;

        frr.retainAsync(positionBuffer.buffer);
        positionBuffer = chunkBuildData->positionBuffer;

        frr.retainAsync(materialBuffer.buffer);
        materialBuffer = chunkBuildData->materialBuffer;

        frr.retainAsync(lightInfos);
        lightInfos = std::make_shared<std::vector<LightInfo>>(std::move(chunkBuildData->lightInfos));

        frr.retainAsync(lightBuffer);
        lightBuffer = chunkBuildData->lightBuffer;
        lightCount = chunkBuildData->lightCount;

        geometryCount = chunkBuildData->geometryCount;

        frr.retainAsync(geometryGroupNames);
        geometryGroupNames = std::make_shared<std::vector<std::string>>(std::move(chunkBuildData->geometryGroupNames));

        frr.retainAsync(geometryMaterialFlags);
        geometryMaterialFlags =
            std::make_shared<std::vector<uint32_t>>(std::move(chunkBuildData->geometryMaterialFlags));
        mediumMesh = chunkBuildData->mediumMesh;
        return true;
    } else {
        noteFlow(Flow::stale);
        frr.retainAsync(chunkBuildData->blas);
        for (auto &part : chunkBuildData->blasPartitions) frr.retainAsync(part.blas);
        frr.retainAsync(chunkBuildData->indexBuffer.buffer);
        frr.retainAsync(chunkBuildData->positionBuffer.buffer);
        frr.retainAsync(chunkBuildData->materialBuffer.buffer);
        frr.retainAsync(chunkBuildData->lightBuffer);
        return false;
    }
}

void Chunk1::markDirty(int64_t generation) {
    if (generation >= 0) {
        desiredVersion = std::max(desiredVersion, generation);
        latestVersion = std::max(latestVersion, generation + 1);
        if (heldBuild && heldBuild->version < desiredVersion) heldBuild.reset();
        if (heldEmpty && *heldEmpty < desiredVersion) heldEmpty.reset();
    }
    lastUpdate = std::chrono::steady_clock::now();
}

void Chunk1::settleEmpty(int64_t generation) {
    lastUpdate = std::chrono::steady_clock::now();
    if (generation >= 0) {
        markDirty(generation);
    } else {
        blasVersion = latestVersion++;
        desiredVersion = blasVersion;
    }
    settledVersion = desiredVersion;
}

void Chunk1::invalidate(int64_t generation) {
    if (generation >= 0 && generation < desiredVersion) return;
    if (publicationHeld) {
        if (generation < 0) generation = latestVersion++;
        markDirty(generation);
        heldEmpty = generation;
        heldBuild.reset();
        return;
    }
    settleEmpty(generation);
    clearPublication();
}

void Chunk1::clearPublication() {
    if (scenePublications) scenePublications->changed(sceneSlot, false);
    sceneMetadataCache.reset();
    auto framework = Renderer::instance().framework();
    auto &frr = framework->frameResourceRetainer();

    frr.retainAsync(blas);
    blas = nullptr;
    for (auto &part : blasPartitions) frr.retainAsync(part.blas);
    blasPartitions.clear();

    frr.retainAsync(indexBufferAddresses);
    indexBufferAddresses = nullptr;

    frr.retainAsync(positionBufferAddresses);
    positionBufferAddresses = nullptr;

    frr.retainAsync(materialBufferAddresses);
    materialBufferAddresses = nullptr;

    frr.retainAsync(indexBuffer.buffer);
    indexBuffer = {};

    frr.retainAsync(positionBuffer.buffer);
    positionBuffer = {};

    frr.retainAsync(materialBuffer.buffer);
    materialBuffer = {};

    frr.retainAsync(lightInfos);
    lightInfos = nullptr;

    frr.retainAsync(lightBuffer);
    lightBuffer = nullptr;
    lightCount = 0;

    geometryCount = 0;

    frr.retainAsync(geometryGroupNames);
    geometryGroupNames = nullptr;

    frr.retainAsync(geometryMaterialFlags);
    geometryMaterialFlags = nullptr;
    mediumMesh.reset();
}

void Chunk1::retainResources(FrameResourceRetainer &frr) {
    frr.retain(blas);
    for (auto &part : blasPartitions) frr.retain(part.blas);
    frr.retain(indexBufferAddresses);
    frr.retain(positionBufferAddresses);
    frr.retain(materialBufferAddresses);
    frr.retain(indexBuffer.buffer);
    frr.retain(positionBuffer.buffer);
    frr.retain(materialBuffer.buffer);
    frr.retain(lightInfos);
    frr.retain(lightBuffer);
}

void Chunk1::releaseEmissionResources(FrameResourceRetainer &frr) {
    // Snapshots also own the published light resources; refresh rather than pin
    // an obsolete light buffer indefinitely after disabling emission collection.
    if (scenePublications) scenePublications->changed(sceneSlot, bool(blas));
    sceneMetadataCache.reset();
    frr.retain(lightInfos);
    lightInfos = nullptr;

    frr.retain(lightBuffer);
    lightBuffer = nullptr;

    lightCount = 0;
}

std::shared_ptr<ChunkRenderData> Chunk1::tryGetValid() {
    auto ret = ChunkRenderData::create();
    ret->x = x;
    ret->y = y;
    ret->z = z;
    ret->blas = blas;
    ret->blasPartitions = blasPartitions;
    ret->indexBufferAddresses = indexBufferAddresses;
    ret->positionBufferAddresses = positionBufferAddresses;
    ret->materialBufferAddresses = materialBufferAddresses;
    ret->indexBuffer = indexBuffer;
    ret->positionBuffer = positionBuffer;
    ret->materialBuffer = materialBuffer;
    ret->lightInfos = lightInfos;
    ret->lightBuffer = lightBuffer;
    ret->lightCount = lightCount;
    ret->geometryCount = geometryCount;
    ret->geometryGroupNames = geometryGroupNames;
    ret->geometryMaterialFlags = geometryMaterialFlags;
    ret->mediumMesh = mediumMesh;

    return ret;
}

const std::shared_ptr<mcvr::ChunkSceneMetadata> &Chunk1::sceneMetadata() {
    if (!blas) throw std::logic_error("Cannot cache an unpublished chunk");
    mcvr::ChunkSceneKey key{blasVersion,
                            geometryCount,
                            {blas.get(), indexBufferAddresses.get(), positionBufferAddresses.get(),
                             materialBufferAddresses.get(), indexBuffer.get(), positionBuffer.get(),
                             materialBuffer.get(), lightInfos.get(), lightBuffer.get(), geometryGroupNames.get(),
                             geometryMaterialFlags.get()}};
    return sceneMetadataCache.get(key, [&] {
        auto snapshot = tryGetValid();
        if (!snapshot->indexBufferAddresses || !snapshot->positionBufferAddresses ||
            !snapshot->materialBufferAddresses || !snapshot->geometryMaterialFlags)
            throw std::logic_error("Missing published chunk geometry arrays");
        const auto names = snapshot->geometryGroupNames ? std::span<const std::string>(*snapshot->geometryGroupNames) :
                                                          std::span<const std::string>{};
        auto metadata = std::make_shared<mcvr::ChunkSceneMetadata>(
            snapshot, snapshot->geometryCount, *snapshot->indexBufferAddresses, *snapshot->positionBufferAddresses,
            *snapshot->materialBufferAddresses, names, *snapshot->geometryMaterialFlags, snapshot->blasPartitions);
        metadata->mediumMesh = snapshot->mediumMesh;
        metadata->memoryFootprint.reserve(chunkStorage(*snapshot).size() + snapshot->blasPartitions.size());
        for (const auto &buffer : chunkStorage(*snapshot))
            if (buffer) {
                metadata->retainedBytes += buffer.size;
                metadata->memoryFootprint.emplace_back(buffer.identity(), buffer.size);
            }
        for (const auto &part : snapshot->blasPartitions) {
            if (!part.blas) continue;
            metadata->retainedBytes += part.blas->storageBytes();
            metadata->memoryFootprint.emplace_back(part.blas.get(), part.blas->storageBytes());
        }
        return metadata;
    });
}

Chunks::Chunks(std::shared_ptr<Framework> framework) {}

void Chunks::allocateChunkPackedDataBuffers() {
    auto framework = Renderer::instance().framework();
    auto device = framework->device();
    auto vma = framework->vma();

    chunkPackedDataBuffers_.clear();
    chunkPackedDataBuffers_.resize(framework->mainFrameSlotCount());
    uploadedChunkPackedRevisions_.assign(chunkPackedDataBuffers_.size(), 0);
    if (chunkPackedData_.empty()) { return; }

    const size_t chunkPackedDataBytes = chunkPackedData_.size() * sizeof(ChunkPackedData);
    for (auto &chunkPackedDataBuffer : chunkPackedDataBuffers_) {
        chunkPackedDataBuffer =
            vk::DeviceLocalBuffer::create(vma, device, false, chunkPackedDataBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    }
}

void Chunks::releaseEmissionResources() {
    auto framework = Renderer::instance().framework();
    auto &frr = framework->frameResourceRetainer();

    for (auto &chunk : chunks_) {
        if (chunk != nullptr) { chunk->releaseEmissionResources(frr); }
    }

    for (auto &chunkBuildData : chunkBuildDatas_) {
        if (chunkBuildData == nullptr) { continue; }
        chunkBuildData->collectChunkEmission = false;
        chunkBuildData->lightInfos.clear();
        auto &queue = chunks_[chunkBuildData->id]->relocation.pending() ? relocatingInputs_ : queuedIndex_;
        queue.put(chunkBuildData->id, chunkBuildData->inputBytes());
        frr.retainAsync(chunkBuildData->lightBuffer);
        chunkBuildData->lightBuffer = nullptr;
        chunkBuildData->lightCount = 0;
    }

    chunkPackedData_.clear();
    for (auto &chunkPackedDataBuffer : chunkPackedDataBuffers_) {
        frr.retainAsync(chunkPackedDataBuffer);
        chunkPackedDataBuffer = nullptr;
    }
    chunkPackedDataBuffers_.clear();
}

void Chunks::reset(uint32_t numChunks, uint32_t sizeX, uint32_t sizeY, uint32_t sizeZ, int32_t bottomSectionCoord) {
    if (chunkBuildScheduler_) chunkBuildScheduler_->stopWorker();
    std::unique_lock<std::recursive_mutex> lock(mutex_);

    auto framework = Renderer::instance().framework();
    auto device = framework->device();
    if (framework->waitRenderQueueIdle() != VK_SUCCESS || framework->waitBackendQueueIdle() != VK_SUCCESS) { return; }

    handoffs_.clear();
    heldSections_.clear();

    sizeX_ = static_cast<int32_t>(sizeX);
    sizeY_ = static_cast<int32_t>(sizeY);
    sizeZ_ = static_cast<int32_t>(sizeZ);
    bottomSectionCoord_ = bottomSectionCoord;
    primaryChunkCount_ = numChunks;
    externalHandles_.reset(numChunks);
    chunkStorageSectionPos_ = glm::ivec3(0, bottomSectionCoord, 0);


    chunks_.clear();
    chunks_.resize(numChunks);
    staticSceneCache_.reset();
    scenePublications_ = std::make_shared<mcvr::ChunkScenePublications>(sizeX, sizeY);
    chunkPackedData_.clear();
    chunkPackedDataBuffers_.clear();
    sectionEmission_.store(Renderer::instance().textures()->emission(), std::memory_order_release);
    if (Renderer::options.collectChunkEmission) {
        chunkPackedData_.resize(numChunks);
        allocateChunkPackedDataBuffers();
    }
    chunkBuildDatas_.clear();
    chunkBuildDatas_.resize(numChunks);
    queuedIndex_.clear();
    relocatingInputs_.clear();

    for (int i = 0; i < numChunks; i++) {
        chunks_[i] = Chunk1::create();
        chunks_[i]->scenePublications = scenePublications_;
        chunks_[i]->sceneSlot = uint32_t(i);
        chunkBuildDatas_[i] = nullptr;
    }

    uint32_t chunkBuildingBatchSize = Renderer::instance().options.chunkBuildingBatchSize;
    uint32_t chunkBuildingTotalBatches = Renderer::instance().options.chunkBuildingTotalBatches;
    chunkBuildScheduler_ = ChunkBuildScheduler::create(queuedIndex_, chunks_, chunkBuildDatas_, mutex_,
                                                       chunkPackedData_, chunkPackedRevision_, externalHandles_,
                                                       chunkBuildingBatchSize, chunkBuildingTotalBatches);
}

void Chunks::resetScheduler() {
    if (chunkBuildScheduler_) chunkBuildScheduler_->stopWorker();
    std::unique_lock<std::recursive_mutex> lock(mutex_);

    if (chunkBuildScheduler_ == nullptr) return;

    mcvr::failure::runCheckedStage([&] { chunkBuildScheduler_->waitAllBatchesFinish(); });

    uint32_t chunkBuildingBatchSize = Renderer::instance().options.chunkBuildingBatchSize;
    uint32_t chunkBuildingTotalBatches = Renderer::instance().options.chunkBuildingTotalBatches;
    chunkBuildScheduler_ = ChunkBuildScheduler::create(queuedIndex_, chunks_, chunkBuildDatas_, mutex_,
                                                       chunkPackedData_, chunkPackedRevision_, externalHandles_,
                                                       chunkBuildingBatchSize, chunkBuildingTotalBatches);
}

void Chunks::setCollectChunkEmission(bool collect) {
    if (chunkBuildScheduler_) chunkBuildScheduler_->stopWorker();
    std::unique_lock<std::recursive_mutex> lock(mutex_);

    if (chunkBuildScheduler_ != nullptr) {
        mcvr::failure::runCheckedStage([&] { chunkBuildScheduler_->waitAllBatchesFinish(); });
    }

    Renderer::options.collectChunkEmission = collect;
    if (!collect) {
        sectionEmission_.store(nullptr, std::memory_order_release);
        releaseEmissionResources();
        return;
    }

    auto textures = Renderer::instance().textures();
    auto emission = textures != nullptr ? textures->emission() : nullptr;
    sectionEmission_.store(emission, std::memory_order_release);
    for (uint32_t slot = 0; slot < primaryChunkCount_; ++slot) {
        auto &chunkBuildData = chunkBuildDatas_[slot];
        if (chunkBuildData == nullptr) { continue; }

        chunkBuildData->collectChunkEmission = true;
        if (emission != nullptr) chunkBuildData->buildLightInfos(*emission);
        auto &queue = chunks_[slot]->relocation.pending() ? relocatingInputs_ : queuedIndex_;
        queue.put(slot, chunkBuildData->inputBytes());
    }

    if (chunkPackedDataBuffers_.empty() && primaryChunkCount_ != 0) {
        chunkPackedData_.resize(primaryChunkCount_);
        allocateChunkPackedDataBuffers();
    }
}

void Chunks::recordChunkLights(uint32_t frameIndex, const std::shared_ptr<vk::CommandBuffer> &commands) {
    if (!Renderer::options.collectChunkEmission || chunkPackedData_.empty() ||
        frameIndex >= chunkPackedDataBuffers_.size())
        return;

    auto &buffer = chunkPackedDataBuffers_[frameIndex];
    if (!buffer) return;
    if (mcvr::replay::captureEnabled()) mcvr::replay::captureChunkLights(chunkPackedData_);
    auto &uploaded = uploadedChunkPackedRevisions_[frameIndex];
    if (uploaded == chunkPackedRevision_) return;

    // The table contains device addresses. Record the same publication as the
    // scene snapshot, after completed builds have replaced their old light buffers.
    buffer->uploadToStagingBuffer(chunkPackedData_.data(), chunkPackedData_.size() * sizeof(ChunkPackedData), 0);
    buffer->uploadToBuffer(commands);
    commands->barriersBufferImage(
        {{.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
          .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
          .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
          .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
          .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
          .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
          .buffer = buffer}},
        {});
    uploaded = chunkPackedRevision_;
}

void Chunks::markChunkDirty(int64_t handle, int64_t generation) {
    std::shared_ptr<ChunkBuildData> staleInput;
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    auto resolved = externalHandles_.resolve(handle);
    if (!resolved) return;
    const uint32_t id = *resolved;
    chunks_[id]->markDirty(generation);
    if (chunkBuildDatas_[id] != nullptr && chunkBuildDatas_[id]->version < generation) {
        // Unadmitted input owns only CPU data. In-flight batches have separate owners.
        staleInput = std::move(chunkBuildDatas_[id]);

        queuedIndex_.erase(id);
        relocatingInputs_.erase(id);
    }
}

void Chunks::invalidateChunk(int64_t handle, int64_t generation) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    auto resolved = externalHandles_.resolve(handle);
    if (!resolved) return;
    const uint32_t id = *resolved;
    if (generation >= 0 && generation < chunks_[id]->desiredVersion) return;
    noteFlow(Flow::empty);
    auto framework = Renderer::instance().framework();
    auto &frr = framework->frameResourceRetainer();

    queuedIndex_.erase(id);
    relocatingInputs_.erase(id);

    frr.retainAsync(chunkBuildDatas_[id]);
    chunkBuildDatas_[id] = nullptr;

    chunks_[id]->invalidate(generation);

    if (!chunks_[id]->publicationHeld)
        storeChunkPackedData(chunkPackedData_, chunkPackedRevision_, id, chunks_[id]->x, chunks_[id]->y, chunks_[id]->z,
                             0, 0, 0);
}

bool Chunks::settleUnpublishedPrimary(int64_t handle, int64_t generation, std::optional<glm::ivec3> origin) {
    std::shared_ptr<ChunkBuildData> cancelledInput;
    std::lock_guard lock(mutex_);
    const auto slot = externalHandles_.resolve(handle);
    if (!slot) return true;
    if (*slot >= primaryChunkCount_) return false;
    auto &chunk = *chunks_[*slot];
    // A resource-free slot has nothing in the recording frame to revoke.
    // Held replacements still have to complete through the render frame.
    if (chunk.relocation.pending() || chunk.publicationHeld || chunk.heldBuild || chunk.heldEmpty || chunk.blas ||
        !chunk.blasPartitions.empty() || chunk.geometryCount || chunk.lightCount || chunk.lightBuffer ||
        chunk.indexBuffer || chunk.positionBuffer || chunk.materialBuffer)
        return false;
    if (generation >= 0 && generation < chunk.desiredVersion) return true;
    noteFlow(origin ? Flow::relocated : Flow::empty);
    queuedIndex_.erase(*slot);
    cancelledInput = std::move(chunkBuildDatas_[*slot]);
    if (origin) {
        chunk.x = origin->x;
        chunk.y = origin->y;
        chunk.z = origin->z;
    }
    chunk.settleEmpty(generation);
    storeChunkPackedData(chunkPackedData_, chunkPackedRevision_, *slot, chunk.x, chunk.y, chunk.z, 0, 0, 0);
    if (chunkPerformanceEnabled) {
        auto &counter = origin ? chunkPerformance.unpublishedRelocations : chunkPerformance.unpublishedInvalidations;
        counter.fetch_add(1, std::memory_order_relaxed);
    }
    if (mcvr::profile::flowAuditEnabled())
        mcvr::profile::emit(mcvr::profile::frame, 5,
                            origin ? "chunk.relocate-unpublished" : "chunk.invalidate-unpublished", 1, 0);
    return true;
}

bool Chunks::stagePrimaryRelocation(FrameworkContext &frame, int64_t handle, int64_t generation, glm::ivec3 origin) {
    std::shared_ptr<ChunkBuildData> superseded;
    std::lock_guard lock(mutex_);
    const auto slot = externalHandles_.resolve(handle);
    if (!slot) return true;
    if (*slot >= primaryChunkCount_ || generation < 0) return false;
    const auto &owner = chunks_[*slot];
    auto &chunk = *owner;
    if (generation < chunk.desiredVersion || generation <= chunk.relocation.requested ||
        generation <= chunk.relocation.published)
        return true;
    if (chunk.publicationHeld || generation == chunk.desiredVersion) return false;
    frame.pendingWorldUpdates.emplace_back(
        [scene = shared_from_this(), owner = std::weak_ptr(owner), slot = *slot, generation, origin] {
            scene->publishPrimaryRelocation(slot, owner, generation, origin);
        });
    // Reject older producers now, but keep the old geometry alive and visible
    // until this slot is recorded. A mesh for the new origin waits on that boundary.
    chunk.relocation.requested = generation;
    chunk.markDirty(generation);
    queuedIndex_.erase(*slot);
    auto &input = chunkBuildDatas_[*slot];
    if (input && input->version < generation) superseded = std::move(input);
    relocatingInputs_.erase(*slot);
    if (input) relocatingInputs_.put(*slot, input->inputBytes());
    return true;
}

void Chunks::publishPrimaryRelocation(uint32_t slot,
                                      const std::weak_ptr<Chunk1> &owner,
                                      int64_t generation,
                                      glm::ivec3 origin) {
    std::shared_ptr<ChunkBuildData> superseded;
    std::lock_guard lock(mutex_);
    if (slot >= primaryChunkCount_ || chunks_[slot] != owner.lock()) return;
    auto &chunk = *chunks_[slot];
    if (!chunk.relocation.publish(generation)) return;
    noteFlow(Flow::relocated);
    if (chunkPerformanceEnabled) {
        chunkPerformance.stagedRelocations.fetch_add(1, std::memory_order_relaxed);
        if (chunk.blas) chunkPerformance.stagedPublishedRelocations.fetch_add(1, std::memory_order_relaxed);
    }
    chunk.clearPublication();
    chunk.x = origin.x;
    chunk.y = origin.y;
    chunk.z = origin.z;
    chunk.settledVersion = std::max(chunk.settledVersion, generation);
    storeChunkPackedData(chunkPackedData_, chunkPackedRevision_, slot, origin.x, origin.y, origin.z, 0, 0, 0);
    if (mcvr::profile::flowAuditEnabled()) mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.relocate-staged", 1, 0);
    if (chunk.relocation.pending()) return;
    relocatingInputs_.erase(slot);
    if (auto &input = chunkBuildDatas_[slot]; input) {
        if (input->version != chunk.desiredVersion) {
            superseded = std::move(input);
        } else {
            queuedIndex_.put(slot, input->inputBytes());
            if (chunkBuildScheduler_) chunkBuildScheduler_->notifyWork();
        }
    }
}

void Chunks::relocateChunk(int64_t handle, int x, int y, int z, int64_t generation) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    auto resolved = externalHandles_.resolve(handle);
    if (!resolved) return;
    const uint32_t id = *resolved;
    if (id < primaryChunkCount_ && generation >= 0) {
        if (generation < chunks_[id]->desiredVersion || !chunks_[id]->relocation.publish(generation)) return;
    }
    noteFlow(Flow::relocated);
    if (auto held = heldSections_.find(handle); held != heldSections_.end())
        if (auto group = held->second.lock())
            group->removeSection(handle,
                                 [&](auto section, const auto &owner) { releaseHandoffSection(section, owner, true); });
    auto framework = Renderer::instance().framework();
    auto &frr = framework->frameResourceRetainer();

    queuedIndex_.erase(id);
    relocatingInputs_.erase(id);

    frr.retainAsync(chunkBuildDatas_[id]);
    chunkBuildDatas_[id] = nullptr;

    chunks_[id]->x = x;
    chunks_[id]->y = y;
    chunks_[id]->z = z;
    chunks_[id]->invalidate(generation);

    storeChunkPackedData(chunkPackedData_, chunkPackedRevision_, id, x, y, z, 0, 0, 0);
}

void Chunks::queueChunkBuild(ChunkBuildTask task) {
    mcvr::profile::Scope auditProfile("chunk-copy-enqueue");

    const auto preparedEmission = task.collectEmission ? sectionEmission_.load(std::memory_order_acquire) : nullptr;
    const auto inputStart = std::chrono::steady_clock::now();
    const auto recordInputTiming = [&]() {
        if (!chunkPerformanceEnabled) return;
        chunkPerformance.buildInputCount.fetch_add(1, std::memory_order_relaxed);
        chunkPerformance.buildInputCpuNs.fetch_add(elapsedNs(inputStart), std::memory_order_relaxed);
    };
    bool copiedInput = false;
    mcvr::chunkInput::submit(
        mutex_, externalHandles_, chunks_, task.id, task.generation,
        [&](const auto &admission) {
            task.id = admission.slot;
            copiedInput = true;
            uint32_t allVertexCount = 0, allIndexCount = 0;
            std::vector<World::GeometryTypes> geometryTypes;
            std::vector<std::string> geometryGroupNames;
            std::vector<uint32_t> geometryMaterialFlags;
            std::vector<std::vector<vk::VertexFormat::PBRVertex>> vertices;
            std::vector<std::vector<uint32_t>> indices;

            for (int i = 0; i < task.geometryCount; i++) {
                World::GeometryTypes geometryType = static_cast<World::GeometryTypes>(task.geometryTypes[i]);
                auto &geometryVertices = vertices.emplace_back();
                auto &geometryIndices = indices.emplace_back();

                geometryVertices.resize(task.vertexCounts[i]);
                std::memcpy(geometryVertices.data(), task.vertices[i],
                            task.vertexCounts[i] * sizeof(vk::VertexFormat::PBRVertex));

                for (int j = 0; j < task.vertexCounts[i]; j += 4) {
                    geometryIndices.push_back(j + 0);
                    geometryIndices.push_back(j + 1);
                    geometryIndices.push_back(j + 2);
                    geometryIndices.push_back(j + 2);
                    geometryIndices.push_back(j + 3);
                    geometryIndices.push_back(j + 0);
                }

                if (geometryVertices.empty() || geometryIndices.empty()) {
                    vertices.pop_back();
                    indices.pop_back();
                    continue;
                }

                geometryTypes.push_back(geometryType);
                if (task.geometryGroupNames != nullptr && task.geometryGroupNames[i] != nullptr) {
                    geometryGroupNames.emplace_back(task.geometryGroupNames[i]);
                } else {
                    geometryGroupNames.emplace_back("default");
                }
                geometryMaterialFlags.push_back(
                    task.geometryMaterialFlags == nullptr ? 0u : static_cast<uint32_t>(task.geometryMaterialFlags[i]));

                allVertexCount += geometryVertices.size();
                allIndexCount += geometryIndices.size();
            }
            auto chunkBuildData =
                ChunkBuildData::create(task.id, task.x, task.y, task.z, admission.version, admission.generation, false,
                                       allVertexCount, allIndexCount, static_cast<uint32_t>(vertices.size()),
                                       std::move(geometryTypes), std::move(geometryGroupNames),
                                       std::move(geometryMaterialFlags), std::move(vertices), std::move(indices));
            chunkBuildData->priority = task.priority;
            if (preparedEmission && admission.generation == 0) {
                chunkBuildData->collectChunkEmission = true;
                chunkBuildData->buildLightInfos(*preparedEmission);
            }
            return chunkBuildData;
        },
        [&](const auto &admission, std::shared_ptr<ChunkBuildData> chunkBuildData) {
            mcvr::failure::throwIfFatal();
            noteFlow(chunks_[task.id]->settledVersion < 0 ? Flow::initial : Flow::update);
            if (chunkBuildDatas_[task.id]) noteFlow(Flow::replaceQueued);
            const bool lightEligible = task.collectEmission && uint64_t(task.id) < primaryChunkCount_;
            const auto currentEmission = lightEligible ? sectionEmission_.load(std::memory_order_acquire) : nullptr;
            const bool collectChunkEmission = bool(currentEmission);
            chunkBuildData->collectChunkEmission = collectChunkEmission;
            chunkBuildData->schedulingSource = chunks_[task.id]->space;
            if (!chunks_[task.id]->hasCustomTransform)
                chunkBuildData->schedulingPosition = glm::dvec3(task.x + 8.0, task.y + 8.0, task.z + 8.0);
            mcvr::chunkTrace::note("native-enqueue", task.id, admission.version, 0, admission.generation);
            mcvr::chunkTrace::note("section-x", task.id, task.x, chunkBuildData->schedulingSource);
            mcvr::chunkTrace::note("section-y", task.id, task.y, chunkBuildData->schedulingSource);
            mcvr::chunkTrace::note("section-z", task.id, task.z, chunkBuildData->schedulingSource);

            // The payload has no device resources. Only a concurrent configuration
            // change can require rebuilding its prepared light list at publication.
            if (!currentEmission)
                chunkBuildData->lightInfos.clear();
            else if (currentEmission != preparedEmission)
                chunkBuildData->buildLightInfos(*currentEmission);


            const bool relocating = chunks_[task.id]->relocation.pending();
            auto &queue = relocating ? relocatingInputs_ : queuedIndex_;
            queue.put(task.id, chunkBuildData->inputBytes());
            chunkBuildDatas_[task.id] = std::move(chunkBuildData);
            if (!relocating && chunkBuildScheduler_) chunkBuildScheduler_->notifyWork();
        });
    if (copiedInput) recordInputTiming();
}

int64_t Chunks::allocateExternalChunk() {
    std::unique_lock<std::recursive_mutex> lock(mutex_);

    const auto allocation = externalHandles_.allocate(static_cast<uint32_t>(chunks_.size()));
    const uint32_t id = allocation.slot;
    if (allocation.reused) {
        chunks_[id] = Chunk1::create();
        chunkBuildDatas_[id] = nullptr;
        storeChunkPackedData(chunkPackedData_, chunkPackedRevision_, id, 0, 0, 0, 0, 0, 0);
    } else {
        chunks_.push_back(Chunk1::create());
        chunkBuildDatas_.push_back(nullptr);
    }

    return allocation.handle;
}

void Chunks::releaseExternalChunk(int64_t handle) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    auto resolved = externalHandles_.resolve(handle);
    if (!resolved || *resolved < primaryChunkCount_) return;
    const uint32_t id = *resolved;

    queuedIndex_.erase(id);
    auto &frr = Renderer::instance().framework()->frameResourceRetainer();
    frr.retainAsync(chunkBuildDatas_[id]);
    chunkBuildDatas_[id] = nullptr;
    if (chunks_[id]->publicationHeld) {
        chunks_[id]->releaseAfterHandoff = true;
        chunks_[id]->invalidate();
        return;
    }
    chunks_[id]->invalidate();
    chunks_[id]->hasCustomTransform = false;
    chunks_[id]->space = 0;
    storeChunkPackedData(chunkPackedData_, chunkPackedRevision_, id, 0, 0, 0, 0, 0, 0);
    externalHandles_.release(handle);
}

uint64_t Chunks::beginHandoff() {
    std::lock_guard lock(mutex_);
    const auto token = ++nextHandoff_;
    auto group = std::make_shared<Handoff>();
    group->scopes.try_emplace(token);
    handoffs_.emplace(token, std::move(group));
    return token;
}

bool Chunks::holdChangedHandoff(uint64_t token, int64_t handle, int64_t removalVersion) {
    std::lock_guard lock(mutex_);
    if (handle < 0 || uint64_t(handle) >= primaryChunkCount_) return false;
    const auto &chunk = chunks_[handle];
    if (!chunk || chunk->relocation.pending() ||
        !mcvr::scene::initialSectionTransferRequired(bool(chunk->blas), chunk->desiredVersion, chunk->settledVersion,
                                                     removalVersion))
        return false;
    holdHandoff(token, handle);
    return true;
}

void Chunks::holdHandoff(uint64_t token, int64_t handle) {
    std::lock_guard lock(mutex_);
    auto group = handoffs_.at(token);
    if (group->complete || group->sealed.contains(token)) throw std::logic_error("Closed section handoff");
    auto slot = externalHandles_.resolve(handle);
    if (!slot) return;
    if (auto other = heldSections_[handle].lock(); other && other != group && !other->complete) {
        group->scopes.insert(other->scopes.begin(), other->scopes.end());
        group->sealed.insert(other->sealed.begin(), other->sealed.end());
        group->sections.insert(other->sections.begin(), other->sections.end());
        for (const auto &[id, unused] : group->scopes) handoffs_[id] = group;
        for (const auto &[section, unused] : group->sections) heldSections_[section] = group;
    }
    auto chunk = chunks_[*slot];
    mcvr::chunkTrace::note("hold", handle, chunk->desiredVersion, token);
    chunk->publicationHeld = true;
    group->sections.emplace(handle, chunk);
    group->scopes.at(token).insert(handle);
    heldSections_[handle] = group;
}

void Chunks::sealHandoff(uint64_t token) {
    std::lock_guard lock(mutex_);
    auto group = handoffs_.at(token);
    group->sealed.insert(token);
}

void Chunks::joinHandoff(uint64_t token, uint64_t otherToken) {
    std::lock_guard lock(mutex_);
    auto group = handoffs_.at(token);
    auto other = handoffs_.find(otherToken);
    if (other == handoffs_.end() || other->second->complete || other->second == group) return;
    if (group->complete || group->sealed.contains(token)) throw std::logic_error("Closed section handoff");
    group->scopes.insert(other->second->scopes.begin(), other->second->scopes.end());
    group->sealed.insert(other->second->sealed.begin(), other->second->sealed.end());
    group->sections.insert(other->second->sections.begin(), other->second->sections.end());
    for (const auto &[id, unused] : group->scopes) handoffs_[id] = group;
    for (const auto &[section, unused] : group->sections) heldSections_[section] = group;
}

void Chunks::releaseHandoffSection(int64_t handle, const std::shared_ptr<Chunk1> &chunk, bool discard) {
    heldSections_.erase(handle);
    chunk->publicationHeld = false;
    mcvr::chunkTrace::note("release-hold", handle, chunk->desiredVersion);
    auto data = std::move(chunk->heldBuild);
    auto empty = std::exchange(chunk->heldEmpty, std::nullopt);
    auto slot = externalHandles_.resolve(handle);
    if (discard || !slot || chunks_[*slot] != chunk) {
        Renderer::instance().framework()->frameResourceRetainer().retainAsync(data);
        return;
    }
    // Removing the last hold restores ordinary version-checked publication. It does not
    // complete the remaining group or run another scope's visual callbacks.
    if (data)
        chunk->enqueue(std::move(data));
    else if (empty)
        chunk->invalidate(*empty);
    storeChunkPackedData(chunkPackedData_, chunkPackedRevision_, *slot, chunk->x, chunk->y, chunk->z,
                         chunk->geometryCount, chunk->lightCount,
                         chunk->lightBuffer ? chunk->lightBuffer->bufferAddress() : 0);
    if (chunk->releaseAfterHandoff) {
        chunk->releaseAfterHandoff = false;
        releaseExternalChunk(handle);
    }
}

namespace {
bool handoffSectionReady(const Chunk1 &chunk) {
    return mcvr::scene::sectionReplacementReady(chunk.desiredVersion, chunk.settledVersion,
                                                chunk.heldBuild ? std::optional<int64_t>(chunk.heldBuild->version) :
                                                                  std::nullopt,
                                                chunk.heldEmpty, chunk.releaseAfterHandoff);
}
} // namespace

void Chunks::finishHandoff(const std::shared_ptr<Handoff> &group) {
    if (group->complete) return;
    for (auto &[handle, chunk] : group->sections) releaseHandoffSection(handle, chunk, false);
    group->sections.clear();
    group->complete = true;
}

std::optional<bool> Chunks::commitHandoffWithoutPublication(uint64_t token) {
    std::lock_guard lock(mutex_);
    auto found = handoffs_.find(token);
    if (found == handoffs_.end()) return false;
    auto &group = *found->second;
    if (group.complete) return true;
    if (!group.allSealed() ||
        !std::ranges::all_of(group.sections, [](const auto &row) { return handoffSectionReady(*row.second); }))
        return false;
    if (!group.sections.empty()) return std::nullopt;
    group.complete = true;
    return true;
}

bool Chunks::commitHandoff(uint64_t token) {
    std::lock_guard lock(mutex_);
    auto found = handoffs_.find(token);
    if (found == handoffs_.end()) return false;
    auto group = found->second;
    if (group->complete) return true;
    if (!group->allSealed()) return false;
    if (!std::ranges::all_of(group->sections, [](const auto &row) { return handoffSectionReady(*row.second); }))
        return false;
    finishHandoff(group);
    return true;
}

void Chunks::closeHandoff(uint64_t token) {
    std::lock_guard lock(mutex_);
    auto found = handoffs_.find(token);
    if (found == handoffs_.end()) return;
    found->second->cancelScope(token,
                               [&](auto handle, const auto &chunk) { releaseHandoffSection(handle, chunk, false); });
    handoffs_.erase(found);
}

bool Chunks::closeHandoffWithoutPublication(uint64_t token) {
    std::lock_guard lock(mutex_);
    auto found = handoffs_.find(token);
    if (found == handoffs_.end()) return true;
    if (!found->second->sections.empty()) return false;
    // No release callback can touch the scene or the resource retainer.
    found->second->cancelScope(token, [](auto, const auto &) {});
    handoffs_.erase(found);
    return true;
}

std::string Chunks::handoffStatus(uint64_t token) {
    std::lock_guard lock(mutex_);
    auto found = handoffs_.find(token);
    if (found == handoffs_.end()) return "missing/cancelled";
    auto group = found->second;
    std::ostringstream out;
    out << (group->complete ? "committed" : "waiting") << " scopes=" << group->sealed.size() << "/"
        << group->scopes.size() << " sections=" << group->sections.size();
    size_t waiting = 0;
    for (const auto &[handle, chunk] : group->sections) {
        if (handoffSectionReady(*chunk)) continue;
        if (waiting++ < 4)
            out << " [section=" << handle << " desired=" << chunk->desiredVersion
                << " settled=" << chunk->settledVersion
                << " held-geometry=" << (chunk->heldBuild ? chunk->heldBuild->version : -1)
                << " held-empty=" << chunk->heldEmpty.value_or(-1) << "]";
    }
    out << " waiting-versions=" << waiting;
    return out.str();
}

void Chunks::bindExternalChunkSpace(int64_t handle, uint64_t space, const glm::dmat4 &local) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    auto resolved = externalHandles_.resolve(handle);
    if (!resolved || *resolved < primaryChunkCount_) throw std::invalid_argument("Stale scene section handle");
    auto &chunk = chunks_[*resolved];
    chunk->space = space;
    chunk->retiredSpace.reset();
    chunk->customTransform = local;
    chunk->hasCustomTransform = true;
}

void Chunks::retireHeldSpace(uint64_t space, const mcvr::scene::SpacePose &pose) {
    std::lock_guard lock(mutex_);
    // A logical source can unload while another scope still retains its published sections.
    // Keep their final composed pose/colour until those section holds retire, without keeping
    // the live source or accepting new submissions into its closed space.
    for (const auto &[handle, held] : heldSections_) {
        auto group = held.lock();
        if (!group) continue;
        auto found = group->sections.find(handle);
        if (found != group->sections.end() && found->second->space == space) found->second->retiredSpace = pose;
    }
}

bool Chunks::isChunkReady(int64_t handle) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    auto resolved = externalHandles_.resolve(handle);
    if (!resolved) return false;
    const auto &chunk = *chunks_[*resolved];
    // ViewArea already names the new origin even while the previous recording
    // is allowed to consume the old publication.
    return !chunk.relocation.pending() && chunk.blas != nullptr;
}

uint32_t Chunks::countReadyPrimaryChunks() {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (scenePublications_) return scenePublications_->activeCount();
    uint32_t ready = 0;
    const size_t count = std::min(static_cast<size_t>(primaryChunkCount_), chunks_.size());
    for (size_t i = 0; i < count; i++) {
        // This count is protected by the publication mutex. It does not need an
        // owning snapshot and must not allocate one for every reserved empty slot.
        if (chunks_[i] != nullptr && chunks_[i]->blas != nullptr) { ready++; }
    }
    return ready;
}

std::string Chunks::performanceSnapshot() {
    if (!chunkPerformanceEnabled) return "disabled (set RADIANCE_CHUNK_PERF=1)";
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    uint64_t lightSections = 0, sampleableLights = 0;
    uint64_t staticBlasCount = 0, staticBlasBytes = 0, staticOpaqueCount = 0;
    for (size_t i = 0; i < primaryChunkCount_; ++i) {
        for (const auto &part : chunks_[i]->blasPartitions) {
            if (!part.blas) continue;
            ++staticBlasCount;
            staticBlasBytes += part.blas->storageBytes();
            staticOpaqueCount += mcvr::chunkGeometry::isOpaqueBucket(
                static_cast<mcvr::chunkGeometry::ChunkTraversalBucket>(part.bucket));
        }
    }
    for (const auto &entry : chunkPackedData_) {
        if (!entry.lightBufferAddress || !entry.lightCount) continue;
        ++lightSections;
        sampleableLights += entry.lightCount;
    }
    auto take = [](std::atomic<uint64_t> &value) { return value.exchange(0, std::memory_order_relaxed); };
    std::ostringstream result;
    result << "build_input_count=" << take(chunkPerformance.buildInputCount)
           << "; build_input_cpu_ns=" << take(chunkPerformance.buildInputCpuNs)
           << "; batch_build_count=" << take(chunkPerformance.batchBuildCount)
           << "; batch_build_cpu_ns=" << take(chunkPerformance.batchBuildCpuNs)
           << "; batch_submit_count=" << take(chunkPerformance.batchSubmitCount)
           << "; batch_submit_cpu_ns=" << take(chunkPerformance.batchSubmitCpuNs)
           << "; batch_complete_count=" << take(chunkPerformance.batchCompleteCount)
           << "; batch_queue_gpu_wall_ns=" << take(chunkPerformance.batchQueueGpuWallNs)
           << "; batch_gpu_samples=" << take(chunkPerformance.batchGpuSamples)
           << "; batch_gpu_elapsed_ns=" << take(chunkPerformance.batchGpuNs)
           << "; batch_gpu_peak_ns=" << take(chunkPerformance.batchGpuPeakNs)
           << "; batch_gpu_over_2ms=" << take(chunkPerformance.batchGpuOver2ms)
           << "; unpublished_relocations=" << take(chunkPerformance.unpublishedRelocations)
           << "; staged_relocations=" << take(chunkPerformance.stagedRelocations)
           << "; staged_published_relocations=" << take(chunkPerformance.stagedPublishedRelocations)
           << "; unpublished_invalidations=" << take(chunkPerformance.unpublishedInvalidations)
           << "; material_raw_bytes=" << take(chunkPerformance.materialRawBytes)
           << "; material_stored_bytes=" << take(chunkPerformance.materialStoredBytes)
           << "; material_pack_cpu_ns=" << take(chunkPerformance.materialPackCpuNs)
           << "; compacted_sections=" << take(chunkPerformance.compactedSections)
           << "; compacted_bytes=" << take(chunkPerformance.compactedBytes) << "; static_blas_count=" << staticBlasCount
           << "; static_blas_bytes=" << staticBlasBytes << "; static_opaque_count=" << staticOpaqueCount
           << "; light_sections=" << lightSections << "; sampleable_lights=" << sampleableLights
           << "; queued_builds=" << queuedIndex_.size() + relocatingInputs_.size() << "; pending_batch_builds="
           << (chunkBuildScheduler_ == nullptr ? 0 : chunkBuildScheduler_->pendingBuildCount())
           << "; active_gpu_batches="
           << (chunkBuildScheduler_ == nullptr ? 0 : chunkBuildScheduler_->activeBatchCount());
    return result.str();
}

std::pair<uint64_t, uint64_t> Chunks::buildBacklog() {
    std::unique_lock lock(mutex_);
    auto result = chunkBuildScheduler_ ? chunkBuildScheduler_->pendingInput() : std::pair<uint64_t, uint64_t>{};
    result.first += queuedIndex_.size() + relocatingInputs_.size();
    result.second += queuedIndex_.bytes() + relocatingInputs_.bytes();
    return result;
}

bool Chunks::canSkipBuildAdmission() {
    std::unique_lock lock(mutex_, std::try_to_lock);
    // Selected inputs keep their credits through GPU completion and publication.
    return lock.owns_lock() && queuedIndex_.empty() &&
           (!chunkBuildScheduler_ || chunkBuildScheduler_->pendingInput().first == 0);
}

void Chunks::close() {
    if (chunkBuildScheduler_) chunkBuildScheduler_->stopWorker();
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    sectionEmission_.store(nullptr, std::memory_order_release);
    if (chunkBuildScheduler_ != nullptr) {
        chunkBuildScheduler_->waitAllBatchesFinish();
        chunkBuildScheduler_ = nullptr;
    }

    queuedIndex_.clear();
    relocatingInputs_.clear();
    chunkBuildDatas_.clear();
    chunkPackedData_.clear();
    chunkPackedDataBuffers_.clear();
    chunks_.clear();
    staticSceneCache_.reset();
    scenePublications_.reset();
    sizeX_ = 0;
    sizeY_ = 0;
    sizeZ_ = 0;
    bottomSectionCoord_ = 0;
    chunkStorageSectionPos_ = glm::ivec3(0);
    primaryChunkCount_ = 0;
    externalHandles_.reset(0);
}

void Chunks::releaseScene() {
    if (chunkBuildScheduler_) chunkBuildScheduler_->stopWorker();
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    sectionEmission_.store(nullptr, std::memory_order_release);
    handoffs_.clear();
    heldSections_.clear();
    if (chunkBuildScheduler_ != nullptr) {
        chunkBuildScheduler_->waitAllBatchesFinish();
        chunkBuildScheduler_ = nullptr;
    }
    queuedIndex_.clear();
    relocatingInputs_.clear();
    chunkBuildDatas_.clear();
    chunkPackedData_.clear();
    chunkPackedDataBuffers_.clear();
    chunks_.clear();
    staticSceneCache_.reset();
    scenePublications_.reset();
    primaryChunkCount_ = 0;
    externalHandles_.reset(0);
}

std::recursive_mutex &Chunks::mutex() {
    return mutex_;
}

std::vector<std::shared_ptr<Chunk1>> &Chunks::chunks() {
    return chunks_;
}

const std::shared_ptr<const mcvr::StaticChunkScene> &Chunks::staticScene() {
    if (!scenePublications_) scenePublications_ = std::make_shared<mcvr::ChunkScenePublications>();
    return staticSceneCache_.get(scenePublications_, [&](const auto &active) {
        auto next = std::make_shared<mcvr::StaticChunkPage>();
        size_t geometryCount = 0;
        size_t instanceCount = 0;
        for (auto slot : active) {
            const auto &chunk = chunks_.at(slot);
            geometryCount += chunk->geometryCount;
            instanceCount += std::max<size_t>(1, chunk->blasPartitions.size());
        }
        next->reserve(instanceCount, geometryCount);
        for (auto slot : active) {
            const auto &chunk = chunks_.at(slot);
            if (slot >= primaryChunkCount_ || !chunk->blas || chunk->hasCustomTransform)
                throw std::logic_error("Invalid primary chunk scene publication");
            next->add(slot, {chunk->x, chunk->y, chunk->z}, chunk->blas, chunk->sceneMetadata(),
                      chunk->blas->blasDeviceAddress());
        }
        return next;
    });
}

std::shared_ptr<ChunkBuildScheduler> Chunks::chunkBuildScheduler() {
    std::unique_lock<std::recursive_mutex> lock(mutex_, std::defer_lock);
    {
        mcvr::profile::Scope wait("chunk-scheduler-get-lock-wait");
        lock.lock();
    }
    return chunkBuildScheduler_;
}


std::shared_ptr<vk::DeviceLocalBuffer> Chunks::chunkPackedData() {
    auto context = Renderer::instance().framework()->safeAcquireCurrentContext();
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (context->frameIndex >= chunkPackedDataBuffers_.size()) { return nullptr; }
    return chunkPackedDataBuffers_[context->frameIndex];
}

glm::ivec4 Chunks::chunkGridInfo() {
    std::unique_lock<std::recursive_mutex> lock(mutex_, std::defer_lock);
    {
        mcvr::profile::Scope wait("chunk-grid-info-lock-wait");
        lock.lock();
    }
    return glm::ivec4(sizeX_, sizeY_, sizeZ_, bottomSectionCoord_);
}

void Chunks::setChunkStorageSectionPos(glm::ivec3 sectionPos) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    chunkStorageSectionPos_ = sectionPos;
}

glm::ivec4 Chunks::chunkStorageSectionPos() {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    return glm::ivec4(chunkStorageSectionPos_, 0);
}
