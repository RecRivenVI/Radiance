#include "core/render/draw_colour.hpp"
#include "core/render/source_emission.hpp"
#include "core/render/emissive_eye_composition.hpp"
#include "core/render/surface_layers.hpp"
#include "core/render/entity_gpu_conversion.hpp"
#include "core/render/computed_surface.hpp"
#include "core/render/scene_scope.hpp"
#include "core/render/frame_execution.hpp"
#include <cstdlib>
#include <unordered_set>
#include <glm/gtc/type_ptr.hpp>
#include "core/diagnostics/frame_profile.hpp"
#include "core/render/material_faces.hpp"
#include "core/render/water_clip.hpp"
#include "core/render/geometry_topology.hpp"
#include "common/final_position.hpp"
#include "core/diagnostics/geometry_audit.hpp"
#include "core/render/entities.hpp"
#include "core/render/medium_contact_mesh.hpp"
#include "core/render/line_geometry.hpp"

#include "core/logging.hpp"

#include "core/render/buffers.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/world_mesh_contract.hpp"
#include "common/pbr_source.hpp"
#include "core/vulkan/vertex.hpp"
#include "core/render/renderer.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>

using Vertex = glm::vec3;
using Triangle = std::array<Vertex, 3>;
using VertexIdentifier = std::array<uint32_t, 2>;
using TriangleIdentifier = std::array<VertexIdentifier, 3>;

namespace {
// Only final-position twins leave the deferred conversion path. Ordinary geometry
// retains its GPU input/ownership path; this scan does not regenerate material data.
bool rawHasTwinQuads(const EntitiesBuildTask &task,
                     size_t geometry,
                     int owner,
                     const std::string &source,
                     double x,
                     double y,
                     double z,
                     bool &mediumBoundary) {
    const bool quads = task.indexFormats[geometry] == static_cast<int>(World::DrawMode::QUADS);
    const uint32_t count = task.vertexCounts[geometry];
    const bool compact = task.vertexFormats[geometry] == World::PBR_COMPACT_V1;
    const uint32_t stride = compact ? mcvr::abi::PBR_COMPACT_BYTES / 4 : mcvr::abi::PBR_CANONICAL_BYTES / 4;
    const auto *bytes = static_cast<const std::byte *>(task.vertices[geometry]);
    if (count != 0 && bytes == nullptr) throw std::invalid_argument("Deferred topology source is null");
    if (task.directEntityInput)
        mcvr::checkedEntitySourceBytes(count, stride * 4,
                                       static_cast<uint64_t>(task.geometryVertexByteCounts[geometry]));
    const auto read = [&](size_t word) {
        uint32_t value;
        std::memcpy(&value, bytes + word * 4, 4);
        return value;
    };
    const auto f = [&](size_t word) { return std::bit_cast<float>(read(word)); };
    const auto point = [&](size_t v) -> mcvr::topology::Point {
        const size_t at = v * stride;
        const uint32_t alphaMode =
            compact ? read(at + mcvr::abi::COMPACT_PACKED_MODES_WORD) >> mcvr::abi::COMPACT_ALPHA_SHIFT :
                      read(at + mcvr::abi::CANONICAL_ALPHA_MODE_WORD);
        mediumBoundary |= (alphaMode & mcvr::abi::PACKED_ALPHA_MASK) == mcvr::abi::ALPHA_TRANSMISSION;
        glm::vec3 pos{f(at), f(at + 1), f(at + 2)};
        const uint32_t normalMode = compact ? (read(at + 24) & 1u) : read(at + 3);
        if (task.normalOffset && normalMode) {
            const size_t n = at + (compact ? 3 : 4);
            pos = mcvr::geometry::finalPosition(pos, glm::vec3(f(n), f(n + 1), f(n + 2)), true);
        }
        return {pos.x, pos.y, pos.z};
    };
    const bool twins = quads ? mcvr::topology::hasReversePolygonPair<4>(count, point) :
                               mcvr::topology::hasReversePolygonPair<3>(count, point);
    if (!mcvr::geometry::isolatedAudit() || twins) return twins;
    std::vector<mcvr::topology::Point> positions;
    positions.reserve(count);
    for (size_t v = 0; v < count; ++v) positions.push_back(point(v));
    std::vector<uint32_t> indices;
    if (quads)
        indices = mcvr::topology::sequentialQuads(count);
    else {
        indices.resize(count);
        std::iota(indices.begin(), indices.end(), 0u);
    }
    const auto result = mcvr::topology::reconcile(positions, indices, quads, false);
    if (result.report.nonfinite) throw std::invalid_argument("Nonfinite deferred quad position");
    if (!twins && mcvr::geometry::isolatedAudit()) {
        // CPU reference; the real deferred GPU path stays enabled.
        std::vector<vk::VertexFormat::PBRVertex> reference(count);
        for (size_t v = 0; v < count; ++v) {
            if (compact)
                reference[v] = mcvr::decodeCompactPbr({bytes + v * 100, 100});
            else
                std::memcpy(&reference[v], bytes + v * 128, 128);
            reference[v].pos = {positions[v][0], positions[v][1], positions[v][2]};
        }
        mcvr::audit::geometry(source, owner, geometry, reference, indices, {},
                              mcvr::surface::sourceFaces(static_cast<uint32_t>(task.geometryTypes[geometry])),
                              result.report, "gpu-deferred-cpu-reference", x, y, z, task.frameToken);
    }
    return twins;
}

// CPU reference remains available for controlled comparisons (restart required).
bool gpuEntityConversionEnabled() {
    static const bool enabled = [] {
        const auto *v = std::getenv("MCVR_ENTITY_GPU_CONVERSION");
        return !v || std::string_view(v) != "0";
    }();
    return enabled && !SceneRecordingScope::active();
}


void logInvalidLineWidthOnce(const std::string &contentName, World::DrawMode drawMode, double lineWidth) {
    static std::mutex mutex;
    static std::set<std::string> loggedKeys;

    const std::string key = contentName + "|" + std::to_string(static_cast<int>(drawMode));
    std::lock_guard<std::mutex> lock(mutex);
    if (!loggedKeys.insert(key).second) { return; }

    mcvr::log::warn("Entities") << "Skipping line geometry with invalid width " << lineWidth
                                << " (content=" << contentName << ", drawMode=" << static_cast<int>(drawMode) << ")"
                                << std::endl;
}

std::vector<uint32_t>
decodeDrawIndices(const EntitiesBuildTask &task, uint32_t geometryIndex, uint32_t vertexCount, World::DrawMode mode) {
    const int indexCount = task.geometryIndexCounts[geometryIndex];
    if (indexCount < 0) { throw std::runtime_error("Negative world mesh index count"); }
    std::vector<uint32_t> drawIndices(static_cast<size_t>(indexCount));
    if (task.geometryIndices[geometryIndex] == nullptr) {
        drawIndices.clear();
        if (mode == World::DrawMode::QUADS) {
            if (vertexCount % 4 != 0) { throw std::runtime_error("World quad vertex count is not divisible by four"); }
            drawIndices.reserve(vertexCount / 4 * 6);
            for (uint32_t i = 0; i < vertexCount; i += 4) {
                drawIndices.insert(drawIndices.end(), {i, i + 1, i + 2, i + 2, i + 3, i});
            }
        } else {
            drawIndices.reserve(vertexCount);
            for (uint32_t i = 0; i < vertexCount; ++i) { drawIndices.push_back(i); }
        }
    } else if (task.geometryIndexTypes[geometryIndex] == 0) {
        const auto *source = static_cast<const uint16_t *>(task.geometryIndices[geometryIndex]);
        for (int i = 0; i < indexCount; ++i) { drawIndices[i] = source[i]; }
    } else if (task.geometryIndexTypes[geometryIndex] == 1) {
        const auto *source = static_cast<const uint32_t *>(task.geometryIndices[geometryIndex]);
        std::copy(source, source + indexCount, drawIndices.begin());
    } else {
        throw std::runtime_error("Unsupported world mesh index element type");
    }
    for (uint32_t index : drawIndices) {
        if (index >= vertexCount) { throw std::runtime_error("World mesh index exceeds vertex count"); }
    }
    return drawIndices;
}

size_t worldVertexStride(int format) {
    switch (format) {
        case World::POSITION_COLOR_TEXTURE_LIGHT_NORMAL: return sizeof(vk::VertexFormat::PositionColorTexLightNormal);
        case World::POSITION_COLOR_TEXTURE_OVERLAY_LIGHT_NORMAL:
            return sizeof(vk::VertexFormat::PositionColorTexOverlayLightNormal);
        case World::POSITION_TEXTURE_COLOR_LIGHT: return sizeof(vk::VertexFormat::PositionTexColorLight);
        case World::POSITION: return sizeof(vk::VertexFormat::PositionOnly);
        case World::POSITION_COLOR: return sizeof(vk::VertexFormat::PositionColor);
        case World::LINES: return sizeof(vk::VertexFormat::PositionColorNormal);
        case World::CAPTURED_LINES: return sizeof(mcvr::lines::SourceVertex);
        case World::POSITION_COLOR_LIGHT: return sizeof(vk::VertexFormat::PositionColorLight);
        case World::POSITION_TEXTURE: return sizeof(vk::VertexFormat::PositionTex);
        case World::POSITION_TEXTURE_COLOR: return sizeof(vk::VertexFormat::PositionTexColor);
        case World::POSITION_COLOR_TEXTURE_LIGHT: return sizeof(vk::VertexFormat::PositionColorTexLight);
        case World::POSITION_TEXTURE_LIGHT_COLOR: return sizeof(vk::VertexFormat::PositionTexLightColor);
        case World::POSITION_TEXTURE_COLOR_NORMAL: return sizeof(vk::VertexFormat::PositionTexColorNormal);
        case World::PBR_TRIANGLE:
        case World::PBR_COMPACT_V1: return mcvr::pbrSourceStride(format);
        default: throw std::runtime_error("Unsupported world mesh vertex format");
    }
}

void validateEntitySourceFormat(const EntitiesBuildTask &task) {
    mcvr::validateEntityInputVersion(task.formatAbiVersion, task.directEntityInput);
    if (task.formatAbiVersion == 0) { return; }
    if (task.entityCount < 0) throw std::invalid_argument("Negative entity source count");
    if (task.entityCount && task.entityGeometryCounts == nullptr)
        throw std::invalid_argument("Entity source geometry counts are missing");

    size_t geometryTotal = 0;
    for (int entity = 0; entity < task.entityCount; ++entity) {
        const int count = task.entityGeometryCounts[entity];
        if (count < 0 || static_cast<size_t>(count) > std::numeric_limits<size_t>::max() - geometryTotal)
            throw std::length_error("Entity source geometry count overflow");
        geometryTotal += static_cast<size_t>(count);
    }
    if (geometryTotal > UINT32_MAX) throw std::length_error("Entity source geometry index overflow");
    if (geometryTotal && (task.geometryVertexByteCounts == nullptr || task.vertices == nullptr ||
                          task.vertexCounts == nullptr || task.vertexFormats == nullptr))
        throw std::invalid_argument("Entity source byte metadata is missing");

    size_t geometry = 0;
    for (int entity = 0; entity < task.entityCount; ++entity) {
        for (int layer = 0; layer < task.entityGeometryCounts[entity]; ++layer, ++geometry) {
            const int count = task.vertexCounts[geometry];
            if (count < 0) throw std::invalid_argument("Negative entity source vertex count");
            const size_t stride = worldVertexStride(task.vertexFormats[geometry]);
            const int64_t declaredBytes = task.geometryVertexByteCounts[geometry];
            if (declaredBytes < 0 || static_cast<uint64_t>(declaredBytes) > std::numeric_limits<size_t>::max())
                throw std::length_error("Entity source byte length is outside the supported range");
            const size_t required = mcvr::checkedEntitySourceBytes(static_cast<uint64_t>(count), stride,
                                                                   static_cast<uint64_t>(declaredBytes));
            mcvr::validateEntitySourceAddress(task.vertices[geometry], required);
        }
    }
}

template <class... Columns>
void composeEmissiveEyeOverlays(std::vector<uint32_t> &geometryMaterialFlags,
                                std::vector<uint32_t> &geometryEmissionPolicies,
                                std::vector<glm::vec4> &geometryEyeColours,
                                std::vector<glm::vec4> &geometryDrawColours,
                                std::vector<std::vector<vk::VertexFormat::PBRVertex>> &vertices,
                                std::vector<std::vector<uint32_t>> &indices,
                                std::vector<uint32_t> &emissiveOverlayTextureIDs,
                                Columns &...columns) {
    auto attachments =
        mcvr::surface::eyeAttachments(geometryMaterialFlags, geometryEmissionPolicies, vertices, indices);
    mcvr::surface::applyEyeAttachments(attachments, geometryDrawColours, geometryEyeColours, emissiveOverlayTextureIDs,
                                       glm::vec4(1.0f), geometryMaterialFlags, geometryEmissionPolicies, vertices,
                                       indices, columns...);
}

} // namespace

struct TriangleHash {
    static inline void hash_combine(std::size_t &seed, std::size_t h) noexcept {
        seed ^= h + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
    }

    std::size_t operator()(Triangle const &k) const noexcept {
        std::size_t seed = 0;
        for (auto const &v : k) { hash_combine(seed, std::hash<glm::vec3>{}(v)); }
        return seed;
    }
};


EntityBuildData::EntityBuildData(int hashCode,
                                 double x,
                                 double y,
                                 double z,
                                 int rayTracingFlag,
                                 int postRenderFlag,
                                 int prebuiltBLAS,
                                 World::Coordinates coordinate,
                                 uint32_t geometryCount,
                                 std::vector<World::GeometryTypes> &&geometryTypes,
                                 std::vector<std::string> &&geometryGroupNames,
                                 std::vector<std::string> &&geometryContentNames,
                                 std::vector<std::vector<vk::VertexFormat::PBRVertex>> &&vertices,
                                 std::vector<std::vector<uint32_t>> &&indices,
                                 std::vector<uint32_t> &&emissiveOverlayTextureIDs,
                                 uint64_t worldToken,
                                 uint64_t frameToken,
                                 uint64_t resourceGeneration,
                                 uint64_t stageToken,
                                 int worldStage,
                                 std::vector<std::string> &&shaderKeys,
                                 std::vector<std::string> &&materialKeys)
    : geometryMaterialFlags(geometryCount, 0),
      hashCode(hashCode),
      x(x),
      y(y),
      z(z),
      rayTracingFlag(rayTracingFlag),
      postRenderFlag(postRenderFlag),
      prebuiltBLAS(prebuiltBLAS),
      coordinate(coordinate),
      geometryCount(geometryCount),
      geometryTypes(std::move(geometryTypes)),
      geometryGroupNames(std::move(geometryGroupNames)),
      geometryContentNames(std::move(geometryContentNames)),
      vertices(std::move(vertices)),
      indices(std::move(indices)),
      emissiveOverlayTextureIDs(std::move(emissiveOverlayTextureIDs)),
      worldToken(worldToken),
      frameToken(frameToken),
      resourceGeneration(resourceGeneration),
      stageToken(stageToken),
      worldStage(worldStage),
      shaderKeys(std::move(shaderKeys)),
      materialKeys(std::move(materialKeys)),
      indexBufferAddresses(),
      positionBufferAddresses(),
      materialBufferAddresses() {}

void EntityBuildDataBatch::addData(std::shared_ptr<EntityBuildData> data) {
    datas.push_back(data);
}

void EntityBuildDataBatch::prepareTopology(mcvr::CpuPreparationBatch *cpuPreparation) {
    auto framework = Renderer::instance().framework();
    auto vma = framework->vma();
    auto device = framework->device();
    mcvr::profile::Accumulated topologyProfile("entity.layout.topology"), geometryAuditProfile("entity.layout.audit"),
        layerComposeProfile("entity.layout.layers-compose"), layerEraseProfile("entity.layout.layers-erase"),
        layerUploadProfile("entity.layout.layers-upload");
    uint64_t preparedVertices = 0, preparedTriangles = 0, layerOwners = 0, attachedTriangles = 0;
    std::vector<mcvr::geometry::PreparedTopology> cpuResults;
    if (cpuPreparation) {
        mcvr::profile::Scope dispatchProfile("entity.layout.topology-dispatch");
        struct Work {
            EntityBuildData *data;
            size_t geometry;
        };
        std::vector<Work> work;
        std::unordered_set<EntityBuildData *> owners;
        bool independent = true;
        size_t vertexCount = 0;
        for (const auto &data : datas) {
            if (data->topologyPrepared) continue;
            if (!owners.insert(data.get()).second) {
                independent = false;
                break;
            }
            for (size_t g = 0; g < data->geometryCount; ++g) {
                if (!data->rawGeometry.empty() && data->rawGeometry[g].present()) continue;
                work.push_back({data.get(), g});
                vertexCount += data->vertices[g].size();
            }
        }
        if (independent && work.size() >= 8 && vertexCount >= 2048) {
            cpuResults.resize(work.size());
            const bool measured = mcvr::profile::enabled();
            std::vector<uint64_t> service(measured ? work.size() : 0);
            cpuPreparation->run(work.size(), [&](size_t i) {
                const auto begin = measured ? mcvr::profile::now() : 0;
                auto [data, g] = work[i];
                cpuResults[i] = mcvr::geometry::prepare(data->vertices[g], data->indices[g],
                                                        !data->authoredQuads.empty() && data->authoredQuads.at(g));
                if (measured) service[i] = mcvr::profile::now() - begin;
            });
            if (measured) {
                uint64_t busy = 0;
                for (auto value : service) busy += value;
                // Sum of task service intervals across threads, NOT main-thread
                // latency or active CPU time; never add this to the frame partition.
                mcvr::profile::emit(mcvr::profile::frame, 1, "entity.topology.task-service", busy, busy);
                mcvr::profile::emit(mcvr::profile::frame, 5, "entity.topology.parallel-jobs", work.size(),
                                    vertexCount * sizeof(vk::VertexFormat::PBRVertex));
                mcvr::profile::emit(mcvr::profile::frame, 5, "entity.topology.background-jobs",
                                    cpuPreparation->backgroundJobs(), 0);
            }
        }
    }
    size_t cpuResultIndex = 0;
    for (auto &data : datas) {
        if (data->topologyPrepared) continue;
        data->topologyVertexFlags.resize(data->geometryCount);
        std::vector<std::vector<uint32_t>> mediumSheetPairs(data->geometryCount);
        for (size_t g = 0; g < data->geometryCount; ++g) {
            if (!data->rawGeometry.empty() && data->rawGeometry[g].present()) continue;
            auto result = [&] {
                mcvr::profile::Scope measured(topologyProfile);
                if (!cpuResults.empty()) return std::move(cpuResults.at(cpuResultIndex++));
                return mcvr::geometry::prepare(data->vertices[g], data->indices[g],
                                               !data->authoredQuads.empty() && data->authoredQuads.at(g));
            }();
            preparedVertices += data->vertices[g].size();
            preparedTriangles += data->indices[g].size() / 3;
            data->topologyVertexFlags[g] = std::move(result.vertexFlags);
            mediumSheetPairs[g] = std::move(result.sheetPairs);
            if (result.report.pairedQuads || result.report.pairedTriangles)
                data->geometryMaterialFlags[g] |= mcvr::geometry::pairedGeometryBit;
            {
                mcvr::profile::Scope measured(geometryAuditProfile);
                mcvr::audit::geometry(data->geometryContentNames[g] + "/" + data->geometryGroupNames[g], data->hashCode,
                                      g, data->vertices[g], data->indices[g], data->topologyVertexFlags[g],
                                      data->geometryMaterialFlags[g], result.report,
                                      data->surfaceLayerOwner ? "cpu-pre-layers" : "cpu-final", data->x, data->y,
                                      data->z, data->frameToken);
            }
        }
        if (data->surfaceLayerOwner) {
            ++layerOwners;
            mcvr::profile::Phases layersProfile(layerComposeProfile);
            auto layers = mcvr::surface::composeSurfaceLayers(
                data->geometryMaterialFlags, data->vertices, data->indices, data->geometryDrawColours,
                data->topologyVertexFlags, data->surfaceLayerQualification, data->emissiveOverlayTextureIDs,
                data->geometryEyeColours);
            attachedTriangles += layers.attachedTriangles;
            layersProfile.next(layerEraseProfile);
            mcvr::surface::eraseLayerGeometries(
                layers, data->geometryMaterialFlags, data->vertices, data->indices, data->geometryDrawColours,
                data->geometryEyeColours, data->geometryTypes, data->geometryGroupNames, data->geometryContentNames,
                data->authoredQuads, data->rawGeometry, data->shaderKeys, data->materialKeys,
                data->emissiveOverlayTextureIDs, data->surfaceLayerQualification, data->topologyVertexFlags,
                layers.primitives, mediumSheetPairs);
            data->geometryCount = static_cast<uint32_t>(data->vertices.size());
            data->surfaceLayoutKey = layers.topologyKey;
            layersProfile.next(layerUploadProfile);
            if (layers.attachedTriangles) {
                size_t rangeCount = 0, recordCount = 0;
                for (const auto &geometry : layers.primitives) {
                    rangeCount += geometry.size();
                    for (const auto &stack : geometry) recordCount += stack.size();
                }
                using Range = vk::VertexFormat::SurfaceLayerRange;
                using Record = vk::VertexFormat::SurfaceLayerTriangle;
                if (rangeCount > UINT32_MAX || recordCount > UINT32_MAX ||
                    recordCount > (std::numeric_limits<size_t>::max() - rangeCount * sizeof(Range)) / sizeof(Record))
                    throw std::length_error("Surface layer buffer exceeds supported size");
                const size_t rangeBytes = rangeCount * sizeof(Range), bytes = rangeBytes + recordCount * sizeof(Record);
                data->surfaceLayerBuffer = vk::DeviceLocalBuffer::create(vma, device, false, bytes,
                                                                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                const auto address = data->surfaceLayerBuffer->bufferAddress();
                data->surfaceLayerBuffer->writeToStagingBuffer([&](void *mapped, size_t mappedBytes) {
                    if (mappedBytes != bytes) throw std::length_error("Surface layer staging size mismatch");
                    auto *dst = static_cast<std::byte *>(mapped);
                    size_t rangeIndex = 0, recordIndex = 0;
                    for (const auto &geometry : layers.primitives) {
                        bool hasLayers = std::any_of(geometry.begin(), geometry.end(),
                                                     [](const auto &stack) { return !stack.empty(); });
                        data->surfaceLayerAddresses.push_back(hasLayers ? address + rangeIndex * sizeof(Range) : 0);
                        for (const auto &stack : geometry) {
                            const auto recordsAddress = address + rangeBytes + recordIndex * sizeof(Record);
                            Range range{uint32_t(recordsAddress), uint32_t(recordsAddress >> 32),
                                        uint32_t(stack.size()), 0};
                            std::memcpy(dst + rangeIndex++ * sizeof(Range), &range, sizeof(range));
                            for (const auto &source : stack) {
                                Record record{};
                                for (size_t j = 0; j < 3; ++j) {
                                    record.vertices[j] = vk::Vertex::makeMaterialVertex(source.vertices[j]);
                                    record.vertices[j].emissiveOverlayTextureID = source.additiveTexture;
                                }
                                record.faces = source.faces;
                                record.primitivePolicy = source.primitivePolicy;
                                record.sourceGeometry = source.sourceGeometry;
                                record.sourcePrimitive = source.sourcePrimitive;
                                std::memcpy(dst + rangeBytes + recordIndex++ * sizeof(Record), &record, sizeof(record));
                            }
                        }
                    }
                });
                Renderer::instance()
                    .buffers(Renderer::instance().framework()->worldInputSlot())
                    ->queueImportantWorldUpload(data->surfaceLayerBuffer);
            }
        }
        auto mediumMesh = mcvr::medium::makeMesh(data->vertices, data->indices, data->topologyVertexFlags,
                                                 data->geometryMaterialFlags, mediumSheetPairs);
        // Deferred/computed inputs have no authoritative CPU triangle snapshot yet.
        // Keep them unknown rather than publishing an empty no-contact proof.
        for (size_t g = 0; g < data->rawGeometry.size(); ++g)
            if (data->rawGeometry[g].present() && (data->geometryMaterialFlags[g] & mcvr::faces::mediumBoundary) &&
                mediumMesh)
                mediumMesh->complete = false;
        data->mediumMesh = std::move(mediumMesh);
        data->topologyPrepared = true;
    }
    if (mcvr::profile::enabled()) {
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.layout.prepared-vertices", preparedVertices, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.layout.prepared-triangles", preparedTriangles, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.layout.layer-owners", layerOwners, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.layout.attached-triangles", attachedTriangles, 0);
    }
}

namespace {
void defineModelPartitions(EntityBuildData &data,
                           const std::shared_ptr<vk::BLASBatchBuilder> &batch,
                           const std::shared_ptr<vk::Device> &device) {
    if (data.geometryGroupNames.size() != data.geometryCount)
        throw std::logic_error("Model geometry group columns do not match");
    data.blasPartitions = mcvr::modelPartitions(data.geometryGroupNames, mcvr::hitgroups::builtinRole);
    const mcvr::faces::ModelRules faces(data.geometryMaterialFlags);
    for (auto &part : data.blasPartitions) {
        auto builder = batch->defineBLASBuilder();
        auto geometries = builder->beginGeometries();
        for (uint32_t g = part.firstGeometry; g < part.firstGeometry + part.geometryCount; ++g)
            geometries->defineTriangleGeomrtry<vk::VertexFormat::PositionVertex>(
                data.positionBufferAddresses[g], data.vertexCount(g), data.indexBufferAddresses[g], data.indexCount(g),
                data.geometryTypes[g] == World::WORLD_SOLID && !faces.needsAnyHit(data.geometryMaterialFlags[g]));
        geometries->endGeometries();
        builder->defineBuildProperty(VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR)->querySizeInfo(device);
    }
}
} // namespace

void EntityBuildDataBatch::buildMaterialView(const Entity &geometry) {
    if (datas.size() != 1 || !datas.front()->topologyPrepared)
        throw std::logic_error("Shared geometry needs one prepared model");
    auto &data = *datas.front();
    if (data.geometryCount != geometry.geometryCount)
        throw std::logic_error("Shared geometry layout does not match the material view");
    auto framework = Renderer::instance().framework();
    size_t count = 0;
    for (size_t i = 0; i < data.geometryCount; ++i) count += data.vertexCount(i);
    materialBuffer = vk::DeviceLocalBuffer::create(
        framework->vma(), framework->device(), false, count * sizeof(vk::VertexFormat::MaterialVertex),
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    materialBuffer->writeToStagingBuffer([&](void *mapped, size_t bytes) {
        auto *destination = static_cast<std::byte *>(mapped);
        size_t offset = 0;
        for (size_t i = 0; i < data.geometryCount; ++i) {
            data.materialBufferAddresses.push_back(materialBuffer->bufferAddress() + offset);
            for (const auto &vertex : data.vertices[i]) {
                auto material = vk::Vertex::makeMaterialVertex(vertex);
                material.emissiveOverlayTextureID = data.emissiveOverlayTextureIDs[i];
                if (offset > bytes || sizeof(material) > bytes - offset)
                    throw std::out_of_range("Material view exceeds its allocated buffer");
                std::memcpy(destination + offset, &material, sizeof(material));
                offset += sizeof(material);
            }
        }
        if (offset != bytes) throw std::logic_error("Material view contains incomplete geometry");
    });
    positionBuffer = geometry.positionBuffer;
    indexBuffer = geometry.indexBuffer;
    data.blas = geometry.blas;
    data.blasPartitions = geometry.blasPartitions;
    data.indexBufferAddresses = *geometry.indexBufferAddresses;
    data.positionBufferAddresses = *geometry.positionBufferAddresses;
    const auto layout = mcvr::modelPartitions(data.geometryGroupNames, mcvr::hitgroups::builtinRole);
    bool samePartitions = layout.size() == geometry.blasPartitions.size();
    for (size_t g = 0; samePartitions && g < layout.size(); ++g)
        samePartitions = layout[g].firstGeometry == geometry.blasPartitions[g].firstGeometry &&
                         layout[g].geometryCount == geometry.blasPartitions[g].geometryCount;
    if (!samePartitions) {
        // Material views may share vertex/index storage while requiring another
        // canonical partition layout. Keep their AS build ownership independent.
        blasBatchBuilder = vk::BLASBatchBuilder::create();
        defineModelPartitions(data, blasBatchBuilder, framework->device());
        auto structures =
            blasBatchBuilder->allocateBuffers(framework->physicalDevice(), framework->device(), framework->vma())
                ->build(framework->device());
        if (structures.size() != data.blasPartitions.size()) throw std::logic_error("Incomplete material-view BLAS");
        for (size_t i = 0; i < structures.size(); ++i) data.blasPartitions[i].blas = std::move(structures[i]);
        data.blas = data.blasPartitions.empty() ? nullptr : data.blasPartitions.front().blas;
    }
}

void EntityBuildDataBatch::build(std::shared_ptr<vk::ComputePipeline> *conversionPipeline,
                                 mcvr::CpuPreparationBatch *cpuPreparation) {
    mcvr::profile::Scope auditProfile("entity-batch-build-record");
    auto clearBatch = [this]() {
        datas.clear();
        indexBuffer = nullptr;
        positionBuffer = nullptr;
        materialBuffer = nullptr;
        blasBatchBuilder = nullptr;
        gpuConversion = nullptr;
    };

    if (datas.empty()) {
        clearBatch();
        return;
    }

    auto framework = Renderer::instance().framework();
    auto vma = framework->vma();
    auto device = framework->device();
    auto physicalDevice = framework->physicalDevice();

    prepareTopology(cpuPreparation);
    mcvr::profile::Phases preparation("entity.layout");
    std::vector<uint32_t> instanceOffsets;
    preparation.next("entity.layout.offsets");
    std::vector<uint32_t> geometryVertexOffsets;
    std::vector<uint32_t> geometryIndexOffsets;
    uint32_t totalGeometryCount = 0;
    uint32_t totalVertexCount = 0;
    uint32_t totalIndexCount = 0;

    for (auto data : datas) {
        instanceOffsets.push_back(totalGeometryCount);
        for (int i = 0; i < data->geometryCount; i++) {
            geometryVertexOffsets.push_back(totalVertexCount);
            geometryIndexOffsets.push_back(totalIndexCount);

            totalVertexCount += data->vertexCount(i);
            totalIndexCount += data->indexCount(i);
        }

        totalGeometryCount += data->geometryCount;
    }

    if (totalGeometryCount == 0 || totalVertexCount == 0 || totalIndexCount == 0) {
        clearBatch();
        return;
    }

    preparation.next("entity.device-buffer-allocate");
    positionBuffer = vk::DeviceLocalBuffer::create(
        vma, device, false, totalVertexCount * sizeof(vk::VertexFormat::PositionVertex),
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    materialBuffer =
        vk::DeviceLocalBuffer::create(vma, device, false, totalVertexCount * sizeof(vk::VertexFormat::MaterialVertex),
                                      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    indexBuffer = vk::DeviceLocalBuffer::create(
        vma, device, false, totalIndexCount * sizeof(uint32_t),
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    if (conversionPipeline) {
        gpuConversion = EntityGpuConversion::create(*framework, datas, positionBuffer, materialBuffer, indexBuffer,
                                                    *conversionPipeline);
    } else {
        // Keep the source PBR data for overlay composition and other existing consumers, but
        // write the final streams directly to their owned staging allocations. No intermediate
        // packed vectors, extra copy, global idle, or change to upload/BLAS retirement.
        preparation.next("entity.staging-write");
        positionBuffer->writeToStagingBuffer([&](void *positionData, size_t positionBytes) {
            materialBuffer->writeToStagingBuffer([&](void *materialData, size_t materialBytes) {
                indexBuffer->writeToStagingBuffer([&](void *indexData, size_t indexBytes) {
                    auto positions = std::span(static_cast<vk::VertexFormat::PositionVertex *>(positionData),
                                               positionBytes / sizeof(vk::VertexFormat::PositionVertex));
                    auto materials = std::span(static_cast<vk::VertexFormat::MaterialVertex *>(materialData),
                                               materialBytes / sizeof(vk::VertexFormat::MaterialVertex));
                    auto packedIndices = std::span(static_cast<uint32_t *>(indexData), indexBytes / sizeof(uint32_t));
                    size_t vertexOffset = 0, indexOffset = 0;
                    preparation.next("entity.host-pack");
                    for (const auto &data : datas) {
                        mcvr::profile::Scope packing("entity-pack-vertices");
                        for (size_t i = 0; i < data->vertices.size(); ++i) {
                            const auto &vertices = data->vertices[i];
                            const auto &indices = data->indices[i];
                            if (vertices.size() > positions.size() - vertexOffset ||
                                vertices.size() > materials.size() - vertexOffset ||
                                indices.size() > packedIndices.size() - indexOffset)
                                throw std::out_of_range("Entity packed stream exceeds its allocated buffer");
                            vk::Vertex::writePackedVertices(vertices, data->emissiveOverlayTextureIDs[i],
                                                            positions.subspan(vertexOffset, vertices.size()),
                                                            materials.subspan(vertexOffset, vertices.size()));
                            if (!data->topologyVertexFlags[i].empty())
                                for (size_t v = 0; v < vertices.size(); ++v)
                                    positions[vertexOffset + v].pad0 = data->topologyVertexFlags[i][v];
                            std::memcpy(packedIndices.data() + indexOffset, indices.data(),
                                        indices.size() * sizeof(uint32_t));
                            vertexOffset += vertices.size();
                            indexOffset += indices.size();
                        }
                    }
                    preparation.next("entity.staging-flush");
                });
            });
        });
    }

    preparation.next("entity.blas-prepare");
    blasBatchBuilder = vk::BLASBatchBuilder::create();
    for (size_t instanceIndex = 0; auto &data : datas) {
        const auto instanceOffset = instanceOffsets[instanceIndex++];
        for (uint32_t i = 0; i < data->geometryCount; ++i) {
            data->indexBufferAddresses.push_back(indexBuffer->bufferAddress() +
                                                 geometryIndexOffsets[instanceOffset + i] * sizeof(uint32_t));
            data->positionBufferAddresses.push_back(positionBuffer->bufferAddress() +
                                                    geometryVertexOffsets[instanceOffset + i] *
                                                        sizeof(vk::VertexFormat::PositionVertex));
            data->materialBufferAddresses.push_back(materialBuffer->bufferAddress() +
                                                    geometryVertexOffsets[instanceOffset + i] *
                                                        sizeof(vk::VertexFormat::MaterialVertex));
        }
        if (data->prebuiltBLAS < 0) defineModelPartitions(*data, blasBatchBuilder, device);
    }
    preparation.next("entity.blas-allocate");
    auto structures = blasBatchBuilder->allocateBuffers(physicalDevice, device, vma)->build(device);
    size_t next = 0;
    for (auto &data : datas) {
        if (data->prebuiltBLAS >= 0) continue;
        for (auto &part : data->blasPartitions) part.blas = structures.at(next++);
        data->blas = data->blasPartitions.empty() ? nullptr : data->blasPartitions.front().blas;
    }
    if (next != structures.size()) throw std::logic_error("Unassigned model BLAS partitions");
}

void EntityPostBuildDataBatch::addData(std::shared_ptr<EntityBuildData> data) {
    datas.push_back(data);
}

Entity::Entity(std::shared_ptr<EntityBuildData> chunkBuildData) {
    geometryMaterialFlags = chunkBuildData->geometryMaterialFlags;
    mediumMesh = chunkBuildData->mediumMesh;
    geometryDrawColours = chunkBuildData->geometryDrawColours;
    geometryEyeColours = chunkBuildData->geometryEyeColours;
    surfaceLayoutKey = chunkBuildData->surfaceLayoutKey;
    surfaceLayerBuffer = chunkBuildData->surfaceLayerBuffer;
    surfaceLayerAddresses = std::move(chunkBuildData->surfaceLayerAddresses);
    lineLayoutKey = chunkBuildData->lineLayoutKey;
    hashCode = chunkBuildData->hashCode;
    x = chunkBuildData->x;
    y = chunkBuildData->y;
    z = chunkBuildData->z;
    rayTracingFlag = chunkBuildData->rayTracingFlag;
    prebuiltBLAS = chunkBuildData->prebuiltBLAS;
    coordinate = chunkBuildData->coordinate;
    worldToken = chunkBuildData->worldToken;
    frameToken = chunkBuildData->frameToken;
    resourceGeneration = chunkBuildData->resourceGeneration;
    stageToken = chunkBuildData->stageToken;
    worldStage = chunkBuildData->worldStage;
    shaderKeys = std::make_shared<std::vector<std::string>>(std::move(chunkBuildData->shaderKeys));
    materialKeys = std::make_shared<std::vector<std::string>>(std::move(chunkBuildData->materialKeys));

    blas = chunkBuildData->blas;
    blasPartitions = chunkBuildData->blasPartitions;
    indexBufferAddresses =
        std::make_shared<std::vector<VkDeviceAddress>>(std::move(chunkBuildData->indexBufferAddresses));
    positionBufferAddresses =
        std::make_shared<std::vector<VkDeviceAddress>>(std::move(chunkBuildData->positionBufferAddresses));
    materialBufferAddresses =
        std::make_shared<std::vector<VkDeviceAddress>>(std::move(chunkBuildData->materialBufferAddresses));

    geometryCount = chunkBuildData->geometryCount;
    geometryGroupNames = std::make_shared<std::vector<std::string>>(std::move(chunkBuildData->geometryGroupNames));
    geometryContentNames = std::make_shared<std::vector<std::string>>(std::move(chunkBuildData->geometryContentNames));
    vertexCounts = std::make_shared<std::vector<uint32_t>>();
    indexCounts = std::make_shared<std::vector<uint32_t>>();
    vertexCounts->reserve(geometryCount);
    indexCounts->reserve(geometryCount);
    for (uint32_t i = 0; i < geometryCount; i++) {
        vertexCounts->push_back(chunkBuildData->vertexCount(i));
        indexCounts->push_back(chunkBuildData->indexCount(i));
    }
}

EntityBatch::EntityBatch(std::shared_ptr<EntityBuildDataBatch> entityBuildDataBatch) {
    for (auto data : entityBuildDataBatch->datas) {
        auto entity = Entity::create(data);
        entity->indexBuffer = entityBuildDataBatch->indexBuffer;
        entity->positionBuffer = entityBuildDataBatch->positionBuffer;
        entity->materialBuffer = entityBuildDataBatch->materialBuffer;
        entities.push_back(entity);
    }

    indexBuffer = entityBuildDataBatch->indexBuffer;
    positionBuffer = entityBuildDataBatch->positionBuffer;
    materialBuffer = entityBuildDataBatch->materialBuffer;
}

EntityPost::EntityPost(std::shared_ptr<EntityBuildData> chunkBuildData) {
    postRenderFlag = chunkBuildData->postRenderFlag;
    x = chunkBuildData->x;
    y = chunkBuildData->y;
    z = chunkBuildData->z;

    geometryCount = chunkBuildData->geometryCount;
    geometryContentNames = std::move(chunkBuildData->geometryContentNames);
    indexCounts.reserve(geometryCount);

    auto framework = Renderer::instance().framework();
    auto vma = framework->vma();
    auto device = framework->device();

    for (int i = 0; i < geometryCount; i++) {
        auto vertexBuffer = vk::DeviceLocalBuffer::create(
            vma, device, false, chunkBuildData->vertices[i].size() * sizeof(vk::VertexFormat::PBRVertex),
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        auto indexBuffer = vk::DeviceLocalBuffer::create(
            vma, device, false, chunkBuildData->indices[i].size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

        vertexBuffer->uploadToStagingBuffer(chunkBuildData->vertices[i].data());
        indexBuffer->uploadToStagingBuffer(chunkBuildData->indices[i].data());

        vertexBuffers.push_back(vertexBuffer);
        indexBuffers.push_back(indexBuffer);
        indexCounts.push_back(static_cast<uint32_t>(chunkBuildData->indices[i].size()));
    }
}

EntityPostBatch::EntityPostBatch(std::shared_ptr<EntityPostBuildDataBatch> entityPostBuildDataBatch) {
    for (auto data : entityPostBuildDataBatch->datas) { entities.push_back(EntityPost::create(data)); }
}

Entities::Entities(std::shared_ptr<Framework> framework) {
    // Local feasibility experiment; normal rendering keeps synchronous preparation.
    const char *value = std::getenv("RADIANCE_CPU_TOPOLOGY_WORKERS");
    if (!value || std::string_view(value) == "0") return;
    if (std::string_view(value) != "1" && std::string_view(value) != "2" && std::string_view(value) != "4")
        throw std::invalid_argument("RADIANCE_CPU_TOPOLOGY_WORKERS must be 0, 1, 2 or 4");
    cpuPreparation_ = std::make_unique<mcvr::CpuPreparationBatch>(value[0] - '0');
}

std::shared_ptr<RigidModelResource> Entities::residentRigidModel(const mcvr::rigid::SubmissionRecord &record,
                                                                 const char *const *groups,
                                                                 std::span<const mcvr::rigid::ModelBinding> bindings) {
    auto &input = frameInputs();
    auto framework = Renderer::instance().framework();
    auto &frr = framework->frameResourceRetainer();
    auto found = rigidModels_.find(record.model);
    if (found != rigidModels_.end() && found->second->world == input.activeWorldToken_ &&
        found->second->generation == input.activeResourceGeneration_)
        return found->second;
    auto transient = input.transientRigidModels_.find(record.model);
    if (transient != input.transientRigidModels_.end() && transient->second->world == input.activeWorldToken_ &&
        transient->second->generation == input.activeResourceGeneration_) {
        if (mcvr::profile::enabled())
            mcvr::profile::emit(mcvr::profile::frame, 5, "entity.rigid.frame-model-reuse", 1, 0);
        return transient->second;
    }

    mcvr::profile::Scope creation("entity-rigid-model-create");
    if (mcvr::profile::enabled())
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.rigid.new-input", record.vertexCount,
                            static_cast<uint64_t>(record.vertexCount) * 128);
    auto build = EntityBuildDataBatch::create();
    const auto start = input.entityBuildDataBatch_->datas.size();
    int hash = 0, post = 0, prebuilt = -1, geometryCount = bindings.empty() ? 1 : static_cast<int>(bindings.size());
    std::vector<int> formats(geometryCount, World::PBR_TRIANGLE),
        modes(geometryCount, static_cast<int>(World::DrawMode::QUADS));
    std::vector<int> types, textures, counts;
    std::vector<void *> inputs;
    std::vector<const char *> names, contents(geometryCount, "");
    std::vector<glm::vec4> colours;
    std::vector<std::array<float, 6>> uvTransforms;
    if (bindings.empty()) {
        types.push_back(record.type);
        textures.push_back(record.texture);
        counts.push_back(record.vertexCount);
        inputs.push_back(reinterpret_cast<void *>(record.vertices));
        names.push_back(groups[record.group]);
        colours.push_back(glm::vec4(1));
        uvTransforms.push_back({1, 0, 0, 0, 1, 0});
    } else
        for (const auto &binding : bindings) {
            types.push_back(binding.type);
            textures.push_back(binding.texture);
            counts.push_back(binding.vertexCount);
            inputs.push_back(reinterpret_cast<void *>(binding.vertices));
            names.push_back(groups[binding.group]);
            colours.push_back(glm::make_vec4(binding.drawColour));
            uvTransforms.push_back(binding.uv);
        }
    int mask = record.mask;
    double origin = 0;
    try {
        // Use the existing material/conversion contract; a nonzero world token disables
        // the deferred dynamic-vertex path. This local mesh is expanded only on a miss.
        queueBuild(EntitiesBuildTask{.coordinate = World::WORLD,
                                     .normalOffset = false,
                                     .entityCount = 1,
                                     .entityHashCodes = &hash,
                                     .entityXs = &origin,
                                     .entityYs = &origin,
                                     .entityZs = &origin,
                                     .entityRayTracingFlags = &mask,
                                     .entityPostRenderFlags = &post,
                                     .entityPrebuiltBLASs = &prebuilt,
                                     .entityPosts = &post,
                                     .entityGeometryCounts = &geometryCount,
                                     .geometryTypes = types.data(),
                                     .geometryGroupNames = names.data(),
                                     .geometryContentNames = contents.data(),
                                     .geometryTextures = textures.data(),
                                     .vertexFormats = formats.data(),
                                     .indexFormats = modes.data(),
                                     .vertexCounts = counts.data(),
                                     .vertices = inputs.data(),
                                     // Declared local coatings use the same composition as captured
                                     // owners, once at resource creation. Their CPU input is copied
                                     // before returning to Java, never retained as borrowed pointers.
                                     .worldToken = input.activeWorldToken_,
                                     .frameToken = input.activeFrameToken_,
                                     .resourceGeneration = input.activeResourceGeneration_,
                                     .geometryDrawColours = colours.data(),
                                     .geometryUvTransforms = uvTransforms.data(),
                                     .localModelResource = true});
        if (input.entityBuildDataBatch_->datas.size() != start + 1)
            throw std::logic_error("Rigid model conversion did not produce one model");
        build->datas.push_back(input.entityBuildDataBatch_->datas.back());
        input.entityBuildDataBatch_->datas.resize(start);
    } catch (...) {
        input.entityBuildDataBatch_->datas.resize(start);
        throw;
    }
    build->prepareTopology();
    auto content = std::make_shared<mcvr::RigidGeometryContent>();
    const auto &converted = *build->datas.front();
    const mcvr::faces::ModelRules shapeFaces(converted.geometryMaterialFlags);
    for (size_t g = 0; g < converted.geometryCount; ++g) {
        auto positions = vk::Vertex::buildPositionVertices(converted.vertices[g]);
        if (!converted.topologyVertexFlags[g].empty())
            for (size_t v = 0; v < positions.size(); ++v) positions[v].pad0 = converted.topologyVertexFlags[g][v];
        const bool opaque = converted.geometryTypes[g] == World::WORLD_SOLID &&
                            !shapeFaces.needsAnyHit(converted.geometryMaterialFlags[g]);
        content->append(opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR,
                        std::as_bytes(std::span(positions)), converted.indices[g]);
    }
    const auto geometryHash = content->hash();
    std::shared_ptr<RigidModelResource> geometryOwner;
    const auto candidates = rigidGeometries_.equal_range(geometryHash);
    for (auto it = candidates.first; it != candidates.second; ++it) {
        auto candidate = it->second.lock();
        if (candidate && candidate->world == input.activeWorldToken_ &&
            candidate->generation == input.activeResourceGeneration_ && *candidate->geometryContent == *content) {
            geometryOwner = std::move(candidate);
            break;
        }
    }
    if (geometryOwner) {
        const auto &original = *geometryOwner->batch->entities.front();
        build->buildMaterialView(original);
        if (mcvr::profile::enabled()) mcvr::profile::emit(mcvr::profile::frame, 5, "entity.rigid.geometry-reuse", 1, 0);
    } else {
        build->build();
    }
    auto buffers = Renderer::instance().buffers(Renderer::instance().framework()->worldInputSlot());
    if (!geometryOwner) {
        buffers->queueImportantWorldUpload(build->indexBuffer);
        buffers->queueImportantWorldUpload(build->positionBuffer);
    }
    buffers->queueImportantWorldUpload(build->materialBuffer);
    auto resource = std::make_shared<RigidModelResource>();
    resource->sharedBlas = geometryOwner && !build->blasBatchBuilder;
    resource->build = resource->sharedBlas ? nullptr : build;
    resource->geometryOwner = geometryOwner;
    resource->geometryContent = geometryOwner ? geometryOwner->geometryContent : std::move(content);
    resource->batch = EntityBatch::create(build);
    if (!geometryOwner) {
        build->indexBuffer->holdBuildStaging();
        build->positionBuffer->holdBuildStaging();
    }
    build->materialBuffer->holdBuildStaging();
    if (auto layers = resource->batch->entities.front()->surfaceLayerBuffer) layers->holdBuildStaging();
    resource->world = input.activeWorldToken_;
    resource->generation = input.activeResourceGeneration_;
    const auto &geometry = *resource->batch->entities.front();
    if (!geometry.geometryCount || !geometry.blas) throw std::logic_error("Rigid model must produce a BLAS");
    resource->blas = geometry.blas;
    resource->blasPartitions = geometry.blasPartitions;
    resource->groupId = mcvr::hitgroups::intern(geometry.geometryGroupNames && !geometry.geometryGroupNames->empty() ?
                                                    std::string_view(geometry.geometryGroupNames->front()) :
                                                    std::string_view("default"));
    resource->materialFlags = geometry.geometryMaterialFlags.front();
    resource->faces = mcvr::faces::ModelRules(geometry.geometryMaterialFlags);
    resource->indexAddress = geometry.indexBufferAddresses->front();
    resource->positionAddress = geometry.positionBufferAddresses->front();
    resource->materialAddress = geometry.materialBufferAddresses->front();
    resource->vertexCount = 0;
    resource->indexCount = 0;
    for (size_t g = 0; g < geometry.geometryCount; ++g) {
        resource->vertexCount += (*geometry.vertexCounts)[g];
        resource->indexCount += (*geometry.indexCounts)[g];
        resource->geometries.push_back(RigidModelResource::Geometry{
            mcvr::hitgroups::intern((*geometry.geometryGroupNames)[g]), geometry.geometryMaterialFlags[g],
            (*geometry.vertexCounts)[g], (*geometry.indexCounts)[g], (*geometry.indexBufferAddresses)[g],
            (*geometry.positionBufferAddresses)[g], (*geometry.materialBufferAddresses)[g],
            g < geometry.surfaceLayerAddresses.size() ? geometry.surfaceLayerAddresses[g] : 0,
            g < geometry.geometryDrawColours.size() ? geometry.geometryDrawColours[g] : glm::vec4(1),
            g < geometry.geometryEyeColours.size() ? geometry.geometryEyeColours[g] : glm::vec4(1)});
    }
    resource->residentBytes =
        build->indexBuffer->size() + build->positionBuffer->size() + build->materialBuffer->size();
    for (const auto &part : resource->blasPartitions) resource->residentBytes += part.blas->storageBytes();
    // Charge shared ownership conservatively, including the canonical CPU key;
    // cache eviction can never drop the geometry retained by a material view.
    resource->residentBytes += resource->geometryContent->storageBytes();
    if (geometryOwner) resource->residentBytes += geometryOwner->residentBytes;
    if (geometry.surfaceLayerBuffer) resource->residentBytes += geometry.surfaceLayerBuffer->size();
    if (!geometryOwner) rigidGeometries_.emplace(geometryHash, resource);
    if (found != rigidModels_.end()) {
        rigidModelBytes_ -= found->second->residentBytes;
        frr.retain(found->second);
        rigidModels_.erase(found);
    }
    // Budget resident bytes rather than model count: small, live appearance variants must
    // not evict each other in the same frame. Queued/in-flight batches retain evicted owners.
    constexpr size_t budget = 64u * 1024 * 1024;
    while (rigidModelBytes_ + resource->residentBytes > budget) {
        auto oldest = rigidModels_.end();
        for (auto it = rigidModels_.begin(); it != rigidModels_.end(); ++it)
            if (it->second->used != input.activeFrameToken_ &&
                (oldest == rigidModels_.end() || it->second->used < oldest->second->used))
                oldest = it;
        if (oldest == rigidModels_.end()) {
            input.transientRigidModels_.insert_or_assign(record.model, resource);
            return resource;
        }
        rigidModelBytes_ -= oldest->second->residentBytes;
        frr.retain(oldest->second);
        rigidModels_.erase(oldest);
    }
    rigidModelBytes_ += resource->residentBytes;
    rigidModels_[record.model] = resource;
    return resource;
}

void Entities::queueRigidModels(const mcvr::rigid::SubmissionRecord *records,
                                size_t count,
                                const char *const *groups,
                                size_t groupCount,
                                std::span<const mcvr::rigid::ModelBinding> bindings) {
    auto &input = frameInputs();
    mcvr::profile::Scope timing("entity-rigid-queue");
    if (!input.worldMeshFrameOpen_ || !input.activeWorldToken_ || (count && (!records || !groups || !groupCount)))
        throw std::invalid_argument("Invalid rigid model submission batch");
    for (size_t g = 0; g < groupCount; ++g)
        if (!groups[g]) throw std::invalid_argument("Missing rigid model group name");
    // Validate the complete batch first so a rejected record cannot leave a partial frame.
    for (size_t i = 0; i < count; ++i) {
        mcvr::rigid::validate(records[i], groupCount);
        if (!Renderer::instance()
                 .world(Renderer::instance().framework()->worldInputSlot())
                 ->spaceState()
                 .contains(records[i].space))
            throw std::invalid_argument("Rigid instance references a missing scene space");
    }
    const auto recipes = mcvr::rigid::bindings(bindings, groupCount);
    auto &rigid = input.rigidInputsForWrite();
    rigid.instances.reserve(rigid.instances.size() + count);
    for (size_t i = 0; i < count; ++i) {
        const auto &record = records[i];
        const auto recipe = recipes.find(record.model);
        auto resource = residentRigidModel(
            record, groups, recipe == recipes.end() ? std::span<const mcvr::rigid::ModelBinding>{} : recipe->second);
        if (resource->used != input.activeFrameToken_) {
            rigid.models.push_back(resource);
            resource->used = input.activeFrameToken_;
        }
        rigid.instances.push_back(RigidInstance{resource.get(), record.model, record.history,
                                                glm::make_mat4(record.matrix), record.x, record.y, record.z,
                                                static_cast<uint32_t>(record.mask), glm::make_vec4(record.drawColour),
                                                record.space, record.surface, record.coordinates});
    }
}

std::optional<Entities::ResidentInstance> Entities::removePersistentInstance(uint64_t id) {
    auto record = persistentInstances_.remove(id);
    if (record) {
        persistentModelPins_.unpin(record->resource.get());
        retainedSelections_.stale(id);
    }
    return record;
}

void Entities::retainRigidSelection(uint64_t group, std::span<const uint64_t> ids) {
    retainedSelections_.set(group, ids);
}

void Entities::clearRetainedRigidSelections() {
    retainedSelections_.clear();
}

size_t Entities::selectRetainedRigidInstances() {
    mcvr::profile::Scope timing("entity-rigid-retained");
    auto &input = frameInputs();
    if (!input.worldMeshFrameOpen_ || !input.activeWorldToken_)
        throw std::invalid_argument("Retained instance selection outside scene frame");
    auto &rigid = input.rigidInputsForWrite();
    size_t selected = 0;
    size_t rebuiltRows = 0;
    static const bool pagePlacements = [] {
        const auto *value = std::getenv("RADIANCE_RETAINED_RIGID_PLACEMENTS");
        // The recording slot retains the published batch, including its immutable placement pages.
        return value ? std::string_view(value) == "1" : true;
    }();
    const auto accept = [&](const auto &resource) {
        return resource->world == input.activeWorldToken_ && resource->generation == input.activeResourceGeneration_;
    };
    const auto useModel = [&](const auto &resource) {
        if (resource->used == input.activeFrameToken_) return;
        rigid.models.push_back(resource);
        resource->used = input.activeFrameToken_;
    };
    if (pagePlacements) {
        retainedSelections_.eachGroup(persistentInstances_, [&](auto records, auto &page) {
            if (!page || page->worldToken != input.activeWorldToken_ ||
                page->resourceGeneration != input.activeResourceGeneration_) {
                auto next = std::make_shared<RetainedRigidPlacements>();
                next->worldToken = input.activeWorldToken_;
                next->resourceGeneration = input.activeResourceGeneration_;
                next->instances.reserve(records.size());
                std::unordered_set<const RigidModelResource *> seen;
                for (const auto *record : records) {
                    const auto &resource = record->resource;
                    if (!accept(resource)) continue;
                    next->instances.push_back(record->placement);
                    next->geometryCount += resource->geometries.size();
                    next->multiGeometryCount += resource->geometries.size() > 1;
                    next->vertexCount += resource->vertexCount;
                    if (seen.insert(resource.get()).second) next->models.push_back(resource);
                }
                rebuiltRows += next->instances.size();
                page = std::move(next);
            }
            const auto count = page->instances.size();
            if (!count) return;
            for (const auto &model : page->models) useModel(model);
            rigid.appendRetained(page);
            selected += count;
        });
    } else {
        rigid.instances.reserve(rigid.instances.size() + retainedSelections_.members());
        retainedSelections_.each(persistentInstances_, [&](const ResidentInstance &record) {
            if (!accept(record.resource)) return;
            useModel(record.resource);
            rigid.instances.push_back(record.placement);
            ++selected;
        });
        rebuiltRows = selected;
    }
    if (mcvr::profile::enabled()) {
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.instances.retained", selected,
                            retainedSelections_.groups());
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.instances.retained-dropped",
                            retainedSelections_.members() - selected, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.instances.retained-resolved",
                            retainedSelections_.resolvedRows(), 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.instances.retained-placements-built", rebuiltRows,
                            rebuiltRows * sizeof(RigidInstance));
    }
    return selected;
}
std::vector<uint64_t> Entities::updateRigidInstances(mcvr::rigid::SubmissionRows records,
                                                     const char *const *groups,
                                                     size_t groupCount,
                                                     std::span<const mcvr::rigid::ModelBinding> bindings,
                                                     std::span<const uint64_t> selected,
                                                     std::span<const uint64_t> removed) {
    auto &input = frameInputs();
    if (!input.worldMeshFrameOpen_ || !input.activeWorldToken_ || (records.size() && (!groups || !groupCount)))
        throw std::invalid_argument("Persistent instance submission outside scene frame");
    for (size_t g = 0; g < groupCount; g++)
        if (!groups[g]) throw std::invalid_argument("Missing model group");
    const auto checkVersion = [&](const ResidentInstance &record) {
        const auto &resource = record.resource;
        if (resource->world != input.activeWorldToken_ || resource->generation != input.activeResourceGeneration_)
            throw std::invalid_argument("Stale persistent scene version");
    };
    auto &rigid = input.rigidInputsForWrite();
    const auto append = [&](const ResidentInstance &record) {
        const auto &resource = record.resource;
        if (resource->used != input.activeFrameToken_) {
            rigid.models.push_back(resource);
            resource->used = input.activeFrameToken_;
        }
        rigid.instances.push_back(record.placement);
    };
    const auto report = [&](size_t refused) {
        if (!mcvr::profile::enabled()) return;
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.instances.changed", records.size(), records.size_bytes());
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.instances.selected", selected.size(),
                            selected.size_bytes());
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.instances.resident", persistentInstances_.size(),
                            persistentModelPins_.bytes());
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.instances.transient-budget", refused, 0);
    };
    if (records.empty() && removed.empty()) {
        auto &placements = rigidSelectionScratch_;
        placements.clear();
        placements.reserve(selected.size());
        for (uint64_t id : selected) {
            if (!id) throw std::invalid_argument("Missing transient instance input");
            const auto *record = persistentInstances_.find(id);
            if (!record) throw std::invalid_argument("Selected instance has no accepted version");
            checkVersion(*record);
            placements.push_back(record);
        }
        for (const auto *record : placements) append(*record);
        placements.clear();
        report(0);
        return {};
    }
    std::unordered_set<uint64_t> live;
    for (uint64_t id : selected)
        if (id) live.insert(id);
    std::unordered_set<uint64_t> changed;
    for (const auto &record : records.values()) {
        mcvr::rigid::validate(record, groupCount);
        if (!Renderer::instance()
                 .world(Renderer::instance().framework()->worldInputSlot())
                 ->spaceState()
                 .contains(record.space))
            throw std::invalid_argument("Rigid instance references a missing scene space");
        if (live.contains(record.history)) changed.insert(record.history);
    }
    for (uint64_t id : live)
        if (!persistentInstances_.contains(id) && !changed.contains(id))
            throw std::invalid_argument("Selected instance has no accepted version");

    const auto recipes =
        mcvr::rigid::bindings(records.empty() ? std::span<const mcvr::rigid::ModelBinding>{} : bindings, groupCount);
    std::unordered_set<uint64_t> refused;
    std::unordered_map<uint64_t, ResidentInstance> temporary;
    for (uint64_t id : removed) {
        auto record = removePersistentInstance(id);
        // Removal ends residency, not a view's already sampled version. Keep its model
        // alive until this submission hands it to the existing frame/GPU retainer.
        if (record && live.contains(id) && !changed.contains(id)) temporary.insert_or_assign(id, std::move(*record));
    }
    std::vector<ResidentInstance> transient;
    for (const auto &record : records.values()) {
        const auto recipe = recipes.find(record.model);
        auto resource = residentRigidModel(
            record, groups, recipe == recipes.end() ? std::span<const mcvr::rigid::ModelBinding>{} : recipe->second);
        ResidentInstance next{resource,
                              RigidInstance{resource.get(), record.model, record.history, glm::make_mat4(record.matrix),
                                            record.x, record.y, record.z, static_cast<uint32_t>(record.mask),
                                            glm::make_vec4(record.drawColour), record.space, record.surface,
                                            record.coordinates}};
        if (live.contains(record.history)) {
            const auto *old = persistentInstances_.find(record.history);
            const bool keepPin = old && old->resource == resource;
            if (!keepPin) removePersistentInstance(record.history);
            if (keepPin || (persistentInstances_.size() < 65536 &&
                            persistentModelPins_.pin(resource.get(), resource->residentBytes))) {
                persistentInstances_.put(record.history, std::move(next));
                retainedSelections_.stale(record.history);
                temporary.erase(record.history);
                refused.erase(record.history);
            } else {
                temporary.insert_or_assign(record.history, std::move(next));
                refused.insert(record.history);
            }
        } else
            transient.push_back(std::move(next));
    }
    size_t nextTransient = 0;
    for (uint64_t id : selected) {
        if (!id && nextTransient >= transient.size()) throw std::invalid_argument("Missing transient instance input");
        const auto &record =
            id ? (temporary.contains(id) ? temporary.at(id) : persistentInstances_.at(id)) : transient[nextTransient++];
        checkVersion(record);
        append(record);
    }
    if (nextTransient != transient.size()) throw std::invalid_argument("Unselected transient instance input");
    report(refused.size());
    return {refused.begin(), refused.end()};
}

std::shared_ptr<const RigidInstanceBatch> Entities::rigidInstanceBatch() {
    auto &input = frameInputs();
    Renderer::instance().framework()->safeAcquireCurrentContext();
    return input.rigidBatch_;
}

void Entities::recordRigidModels(const std::shared_ptr<vk::CommandBuffer> &commands) {
    auto &input = frameInputs();
    if (mcvr::profile::enabled())
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.rigid.resident", input.residentModels,
                            input.residentBytes);
    const auto serial = Renderer::instance().framework()->frameSerial();
    for (const auto &model : input.rigidInputs_->models) {
        auto &geometry = model->geometryResource();
        if (geometry.lastRecordingSerial != serial) {
            geometry.lastRecordingSerial = serial;
            geometry.lifecycle.beginFrame();
        }
        geometry.lifecycle.record([&] {
            geometry.build->blasBatchBuilder->submit(commands);
            if (mcvr::profile::enabled())
                mcvr::profile::emit(mcvr::profile::frame, 5, "entity.rigid.blas-build", geometry.batch->entities.size(),
                                    0);
        });
    }
}

void Entities::commitRigidModels() {
    auto &input = frameInputs();
    auto &frr = Renderer::instance().framework()->frameResourceRetainer();
    for (const auto &model : input.rigidInputs_->models) {
        auto &geometry = model->geometryResource();
        if (geometry.lifecycle.submitted()) {
            frr.retain(geometry.build);
            geometry.build.reset();
        }
        const auto &batch = *model->batch;
        for (const auto &buffer : {batch.indexBuffer, batch.positionBuffer, batch.materialBuffer})
            if (buffer && buffer->hasBuildStaging()) buffer->releaseStaging();
        if (auto layers = batch.entities.front()->surfaceLayerBuffer; layers && layers->hasBuildStaging())
            layers->releaseStaging();
    }
}

bool Entities::beginCachedCloud(uint64_t revision, double x, double y, double z) {
    auto &input = frameInputs();
    if (revision == 0 || input.cloudCapturing_ || !input.entityBuildDataBatch_)
        throw std::logic_error("Invalid cloud geometry capture boundary");
    std::lock_guard lock(cloudMutex_);
    if (auto cached = cloudCache_.find(revision)) {
        for (const auto &entity : cached->entities) {
            // Per-frame transforms must not mutate entities retained by previous TLAS/history.
            auto next = std::make_shared<Entity>(*entity);
            next->x = x;
            next->y = y;
            next->z = z;
            input.queuedClouds_.push_back(std::move(next));
        }
        return true;
    }
    input.cloudRevision_ = revision;
    input.cloudCaptureStart_ = input.entityBuildDataBatch_->datas.size();
    input.cloudCapturing_ = true;
    return false;
}

void Entities::endCachedCloud(bool success) {
    auto &input = frameInputs();
    if (!input.cloudCapturing_) throw std::logic_error("Cloud capture was not opened");
    input.cloudCapturing_ = false;
    auto &datas = input.entityBuildDataBatch_->datas;
    if (success) {
        input.cloudBuildData_ = EntityBuildDataBatch::create();
        input.cloudBuildData_->datas.assign(datas.begin() + input.cloudCaptureStart_, datas.end());
    }
    datas.erase(datas.begin() + input.cloudCaptureStart_, datas.end());
}

void Entities::recordGpuConversion(const std::shared_ptr<vk::CommandBuffer> &commands) {
    auto &input = frameInputs();
    for (const auto &surface : input.surfaceFields_) surface->record(*Renderer::instance().framework(), commands);
    if (mcvr::profile::enabled() && input.entityBuildDataBatch_) {
        size_t builds = 0;
        for (const auto &data : input.entityBuildDataBatch_->datas)
            if (data->blas) ++builds;
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.dynamic.blas-inputs", builds, 0);
    }
    if (input.entityBuildDataBatch_ && input.entityBuildDataBatch_->gpuConversion)
        input.entityBuildDataBatch_->gpuConversion->record(*Renderer::instance().framework(), commands);
}

void Entities::recordCachedCloudBuild(const std::shared_ptr<vk::CommandBuffer> &commands) {
    auto &input = frameInputs();
    if (input.cloudBlasBuilder_ && !input.cloudBuildRecorded_) {
        input.cloudBlasBuilder_->submit(commands);
        input.cloudBuildRecorded_ = true;
    }
}

void Entities::commitCachedCloudBuild() {
    auto &input = frameInputs();
    std::lock_guard lock(cloudMutex_);
    if (input.cloudBuildRecorded_) cloudCache_.submitted();
}

void Entities::releaseRigidGeometry(uint64_t identity) {
    // The cache is render-thread owned. Instances, queued builds and submitted frames
    // retain shared owners independently of this lookup, including earlier views.
    auto framework = Renderer::instance().framework();
    framework->safeAcquireCurrentContext();
    auto &retainer = framework->frameResourceRetainer();
    std::erase_if(frameInputs().transientRigidModels_,
                  [&](const auto &entry) { return (entry.first >> 32) == identity; });
    std::erase_if(rigidModels_, [&](const auto &entry) {
        if ((entry.first >> 32) != identity) return false;
        rigidModelBytes_ -= entry.second->residentBytes;
        retainer.retain(entry.second);
        return true;
    });
}

const EntityFrameInputs &Entities::frameInputs() const {
    if (!SceneRecordingScope::active()) {
        const auto *slot = Renderer::instance().framework()->worldInputSlot();
        if (slot && slot->splitWorldInputs) {
            mcvr::FrameExecution::checkAccess("world inputs", slot);
            return *slot->entityInputs;
        }
    }
    return legacyFrame_;
}

EntityFrameInputs &Entities::frameInputs() {
    return const_cast<EntityFrameInputs &>(std::as_const(*this).frameInputs());
}

RigidInstanceBatch &EntityFrameInputs::rigidInputsForWrite() {
    // An auxiliary view or a later build may still hold the previously published placements.
    if (rigidInputs_.use_count() != 1) {
        auto next = RigidInstanceBatch::create();
        next->models = rigidInputs_->models;
        next->instances = rigidInputs_->instances;
        next->retained = rigidInputs_->retained;
        next->retainedCount = rigidInputs_->retainedCount;
        rigidInputs_ = std::move(next);
    }
    return *rigidInputs_;
}

void Entities::sealFrameInputs() {
    auto &input = frameInputs();
    input.residentModels = rigidModels_.size();
    input.residentBytes = rigidModelBytes_;
}

void Entities::resetFrame() {
    auto &input = frameInputs();
    input.transientRigidModels_.clear();
    input.surfaceFields_.clear();
    mcvr::audit::beginFrame();
    if (auto world = Renderer::instance().world(Renderer::instance().framework()->worldInputSlot()))
        world->spaces().beginFrame();
    auto framework = Renderer::instance().framework();
    framework->safeAcquireCurrentContext();
    auto &frr = framework->frameResourceRetainer();
    input.rigidBatch_.reset();
    for (const auto &model : input.rigidInputs_->models) { frr.retain(model); }
    if (input.rigidInputs_.use_count() == 1) {
        input.rigidInputs_->models.clear();
        input.rigidInputs_->clearPlacements();
    } else {
        auto next = RigidInstanceBatch::create();
        next->models.reserve(input.rigidInputs_->models.size());
        next->instances.reserve(input.rigidInputs_->instances.size());
        next->retained.reserve(input.rigidInputs_->retained.size());
        input.rigidInputs_ = std::move(next);
    }
    std::erase_if(rigidModels_, [&](const auto &entry) {
        if (lastProducerFrameToken_ <= entry.second->used + 120) return false;
        rigidModelBytes_ -= entry.second->residentBytes;
        frr.retain(entry.second);
        return true;
    });
    std::erase_if(rigidGeometries_, [](const auto &entry) { return entry.second.expired(); });
    frr.retain(input.cloudBuildData_);
    frr.retain(input.cloudBlasBuilder_);
    input.cloudBuildData_.reset();
    input.cloudBlasBuilder_.reset();
    input.queuedClouds_.clear();
    input.cloudCapturing_ = input.cloudBuildRecorded_ = false;
    {
        std::lock_guard lock(cloudMutex_);
        cloudCache_.beginFrame();
    }

    frr.retain(input.entityBuildDataBatch_);
    input.entityBuildDataBatch_ = EntityBuildDataBatch::create();

    frr.retain(input.entityPostBuildDataBatch_);
    input.entityPostBuildDataBatch_ = EntityPostBuildDataBatch::create();

    frr.retain(input.entityBatch_);
    input.entityBatch_ = nullptr;

    frr.retain(input.entityPostBatch_);
    input.entityPostBatch_ = nullptr;

    frr.retain(input.blasBatchBuilder_);
    input.blasBatchBuilder_ = nullptr;
}

int Entities::beginWorldMeshFrame(uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration) {
    auto &input = frameInputs();
    if (worldToken == 0 || frameToken == 0 || resourceGeneration == 0) return 3;
    input.transientRigidModels_.clear();
    if (input.entityBuildDataBatch_ == nullptr) input.entityBuildDataBatch_ = EntityBuildDataBatch::create();
    if (input.entityPostBuildDataBatch_ == nullptr)
        input.entityPostBuildDataBatch_ = EntityPostBuildDataBatch::create();
    auto removeWorldMeshes = [](auto &datas) {
        std::erase_if(datas, [](const auto &data) { return data != nullptr && data->worldToken != 0; });
    };
    removeWorldMeshes(input.entityBuildDataBatch_->datas);
    removeWorldMeshes(input.entityPostBuildDataBatch_->datas);
    input.surfaceFields_.clear();
    if (surfaceGeneration_ != resourceGeneration) {
        surfaces_.clear();
        surfaceGeneration_ = resourceGeneration;
    }
    input.activeWorldToken_ = worldToken;
    input.activeFrameToken_ = frameToken;
    lastProducerFrameToken_ = frameToken;
    input.activeResourceGeneration_ = resourceGeneration;
    input.frameEntityCheckpoint_ = input.entityBuildDataBatch_->datas.size();
    input.framePostCheckpoint_ = input.entityPostBuildDataBatch_->datas.size();
    input.worldMeshStages_.clear();
    input.worldMeshFrameOpen_ = true;
    return 1;
}

int Entities::beginWorldMeshStage(
    uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration, uint64_t stageToken, int) {
    auto &input = frameInputs();
    if (!input.worldMeshFrameOpen_ || !acceptsWorldMeshGeneration(worldToken, frameToken, resourceGeneration)) return 2;
    if (stageToken == 0) return 3;
    input.worldMeshStages_.push_back({stageToken, input.entityBuildDataBatch_->datas.size(),
                                      input.entityPostBuildDataBatch_->datas.size(), input.surfaceFields_.size()});
    return 1;
}

int Entities::queueWorldMesh(const WorldMeshBuildTask &task) {
    auto &input = frameInputs();
    if (!input.worldMeshFrameOpen_ ||
        !acceptsWorldMeshGeneration(task.worldToken, task.frameToken, task.resourceGeneration) ||
        input.worldMeshStages_.empty() || input.worldMeshStages_.back().token != task.stageToken)
        return 2;
    if (task.vertices == nullptr || task.vertexCount <= 0 || task.vertexBytes <= 0 || task.indexCount <= 0 ||
        task.indexBytes < 0 || (task.indices == nullptr && task.indexBytes != 0))
        return 3;
    const size_t expectedVertexBytes = worldVertexStride(task.vertexFormat) * static_cast<size_t>(task.vertexCount);
    if (expectedVertexBytes != static_cast<size_t>(task.vertexBytes)) return 3;
    const size_t indexStride = task.indexType == 0 ? sizeof(uint16_t) : task.indexType == 1 ? sizeof(uint32_t) : 0;
    if (indexStride == 0 || (task.indices != nullptr && indexStride * static_cast<size_t>(task.indexCount) !=
                                                            static_cast<size_t>(task.indexBytes)))
        return 3;
    if (task.drawMode < static_cast<int>(World::DrawMode::LINES) ||
        task.drawMode > static_cast<int>(World::DrawMode::QUADS))
        return 3;
    if (task.coordinate < World::Coordinates::WORLD || task.coordinate > World::Coordinates::CAMERA_SHIFT ||
        (task.geometryType & 0xff) < World::GeometryTypes::SHADOW ||
        (task.geometryType & 0xff) >= World::GeometryTypes::NUM_GEOMETRY_TYPES || task.alphaMode < 0 ||
        task.alphaMode > 255 || (task.alphaMode & mcvr::abi::PACKED_ALPHA_MASK) > mcvr::abi::ALPHA_ORDERED_OPAQUE ||
        !std::isfinite(task.emission) || task.emission < 0.0f || task.shaderKey == nullptr ||
        task.materialKey == nullptr)
        return 3;

    // Captured lines carry the source logical order. A foreign explicit index stream
    // requires its own line-index contract, not reinterpretation as a triangle mesh.
    if (task.drawMode <= 3 && task.indices != nullptr) return 3;
    int entityHashCode = task.sourceId;
    double entityX = task.originX, entityY = task.originY, entityZ = task.originZ;
    int rayTracingFlag = task.rayTracingFlag;
    int postRenderFlag = 0, prebuiltBlas = -1, post = 0, geometryCount = 1;
    int geometryType = task.geometryType, texture = task.textureId;
    int vertexFormat = task.vertexFormat, drawMode = task.drawMode, vertexCount = task.vertexCount;
    int indexType = task.indexType, indexCount = task.indexCount, indexBytes = task.indexBytes;
    int alphaMode = task.alphaMode;
    float emission = task.emission;
    void *vertices = task.vertices, *indices = task.indices;
    const char *materialKey = task.materialKey == nullptr ? "" : task.materialKey;
    std::string groupName(materialKey);
    if (const auto separator = groupName.find('|'); separator != std::string::npos) { groupName.erase(separator); }
    if (groupName.empty()) groupName = "world_stage";
    const char *groupNamePtr = groupName.c_str();
    const char *contentNamePtr = materialKey;
    const char *shaderKey = task.shaderKey == nullptr ? "" : task.shaderKey;

    const size_t before = input.entityBuildDataBatch_->datas.size();
    queueBuild(EntitiesBuildTask{
        .coordinate = task.coordinate,
        .normalOffset = false,
        .entityCount = 1,
        .entityHashCodes = &entityHashCode,
        .entityXs = &entityX,
        .entityYs = &entityY,
        .entityZs = &entityZ,
        .entityRayTracingFlags = &rayTracingFlag,
        .entityPostRenderFlags = &postRenderFlag,
        .entityPrebuiltBLASs = &prebuiltBlas,
        .entityPosts = &post,
        .entityGeometryCounts = &geometryCount,
        .geometryTypes = &geometryType,
        .geometryGroupNames = &groupNamePtr,
        .geometryContentNames = &contentNamePtr,
        .geometryTextures = &texture,
        .vertexFormats = &vertexFormat,
        .indexFormats = &drawMode,
        .vertexCounts = &vertexCount,
        .vertices = &vertices,
        .worldToken = task.worldToken,
        .frameToken = task.frameToken,
        .resourceGeneration = task.resourceGeneration,
        .stageToken = task.stageToken,
        .stage = task.stage,
        .geometryIndexTypes = &indexType,
        .geometryIndexCounts = &indexCount,
        .geometryIndexByteCounts = &indexBytes,
        .geometryIndices = &indices,
        .geometryAlphaModes = &alphaMode,
        .geometryEmissions = &emission,
        .geometryShaderKeys = &shaderKey,
        .geometryMaterialKeys = &materialKey,
        .geometryLineStyles = task.lineStyle,
        .geometryDrawColours = &task.drawColour,
    });
    if (input.entityBuildDataBatch_->datas.size() <= before) return 3;
    if (task.auditId != 0) {
        for (size_t i = before; i < input.entityBuildDataBatch_->datas.size(); ++i) {
            if (input.entityBuildDataBatch_->datas[i] != nullptr) {
                input.entityBuildDataBatch_->datas[i]->auditId = task.auditId;
            }
        }
        setWorldMeshAuditState(task.auditId, WorldMeshAuditState::Queued);
    }
    return 1;
}

void Entities::setWorldMeshAuditState(uint64_t id, WorldMeshAuditState state) {
    std::lock_guard lock(auditMutex_);
    worldMeshAuditStates_[id] = state;
}

int Entities::pollWorldMeshAudit(uint64_t auditId, bool consumeTerminal) {
    std::lock_guard lock(auditMutex_);
    const auto found = worldMeshAuditStates_.find(auditId);
    if (found == worldMeshAuditStates_.end()) return 0;
    const auto status = found->second;
    if (consumeTerminal && status >= WorldMeshAuditState::Built) { worldMeshAuditStates_.erase(found); }
    return static_cast<int>(status);
}

void Entities::endWorldMeshStage(
    uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration, uint64_t stageToken, bool commit) {
    auto &input = frameInputs();
    if (!acceptsWorldMeshGeneration(worldToken, frameToken, resourceGeneration) || input.worldMeshStages_.empty() ||
        input.worldMeshStages_.back().token != stageToken) {
        throw std::runtime_error("World mesh stage closed out of order or after generation change");
    }
    const EntityFrameInputs::StageCheckpoint checkpoint = input.worldMeshStages_.back();
    input.worldMeshStages_.pop_back();
    if (!commit) {
        for (size_t i = checkpoint.entityCount; i < input.entityBuildDataBatch_->datas.size(); ++i) {
            const auto &data = input.entityBuildDataBatch_->datas[i];
            if (data != nullptr && data->auditId != 0) {
                setWorldMeshAuditState(data->auditId, WorldMeshAuditState::RolledBack);
            }
        }
        input.entityBuildDataBatch_->datas.resize(checkpoint.entityCount);
        input.entityPostBuildDataBatch_->datas.resize(checkpoint.postCount);
        input.surfaceFields_.resize(checkpoint.surfaceCount);
    }
}

void Entities::endWorldMeshFrame(uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration, bool commit) {
    auto &input = frameInputs();
    if (!acceptsWorldMeshGeneration(worldToken, frameToken, resourceGeneration)) {
        throw std::runtime_error("World mesh frame closed after generation change");
    }
    if (!input.worldMeshStages_.empty()) throw std::runtime_error("World mesh frame has active stages");
    if (!commit) {
        input.rigidInputsForWrite().clearPlacements();
        input.surfaceFields_.clear();
        for (size_t i = input.frameEntityCheckpoint_; i < input.entityBuildDataBatch_->datas.size(); ++i) {
            const auto &data = input.entityBuildDataBatch_->datas[i];
            if (data != nullptr && data->auditId != 0) {
                setWorldMeshAuditState(data->auditId, WorldMeshAuditState::RolledBack);
            }
        }
        input.entityBuildDataBatch_->datas.resize(input.frameEntityCheckpoint_);
        input.entityPostBuildDataBatch_->datas.resize(input.framePostCheckpoint_);
    } else {
        for (size_t i = input.frameEntityCheckpoint_; i < input.entityBuildDataBatch_->datas.size(); ++i) {
            const auto &data = input.entityBuildDataBatch_->datas[i];
            if (data != nullptr && data->auditId != 0) {
                setWorldMeshAuditState(data->auditId, WorldMeshAuditState::Committed);
            }
        }
    }
    input.worldMeshFrameOpen_ = false;
}

void Entities::invalidateWorldMeshGeneration(uint64_t resourceGeneration) {
    auto &input = frameInputs();
    surfaces_.clear();
    input.surfaceFields_.clear();
    surfaceGeneration_ = resourceGeneration;
    auto &retainer = Renderer::instance().framework()->frameResourceRetainer();
    for (const auto &[key, model] : rigidModels_) retainer.retain(model);
    persistentInstances_.clear();
    retainedSelections_.clear();
    persistentModelPins_.clear();
    rigidModels_.clear();
    rigidGeometries_.clear();
    rigidModelBytes_ = 0;
    input.rigidInputsForWrite().clearPlacements();
    input.activeResourceGeneration_ = resourceGeneration;
    input.worldMeshFrameOpen_ = false;
    input.worldMeshStages_.clear();
    if (input.entityBuildDataBatch_ != nullptr) {
        for (const auto &data : input.entityBuildDataBatch_->datas) {
            if (data != nullptr && data->worldToken != 0 && data->auditId != 0) {
                setWorldMeshAuditState(data->auditId, WorldMeshAuditState::Stale);
            }
        }
        std::erase_if(input.entityBuildDataBatch_->datas,
                      [](const auto &data) { return data != nullptr && data->worldToken != 0; });
    }
    if (input.entityPostBuildDataBatch_ != nullptr) {
        std::erase_if(input.entityPostBuildDataBatch_->datas,
                      [](const auto &data) { return data != nullptr && data->worldToken != 0; });
    }
}

bool Entities::acceptsWorldMeshGeneration(uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration) const {
    auto &input = frameInputs();
    return WorldMeshContract::generationMatches(input.activeWorldToken_, input.activeFrameToken_,
                                                input.activeResourceGeneration_, worldToken, frameToken,
                                                resourceGeneration);
}

void Entities::queueBuild(EntitiesBuildTask task) {
    auto &input = frameInputs();
    mcvr::profile::Scope totalProfile("entity.queue.total");
    {
        mcvr::profile::Scope validationProfile("entity.queue.validate");
        validateEntitySourceFormat(task);
    }
    mcvr::profile::Scope auditProfile("entity-convert-copy-enqueue");
    if (mcvr::profile::enabled()) {
        static constexpr const char *labels[] = {"entity.format.block",
                                                 "entity.format.entity",
                                                 "entity.format.particle",
                                                 "entity.format.position",
                                                 "entity.format.color",
                                                 "entity.format.lines",
                                                 "entity.format.color-light",
                                                 "entity.format.tex",
                                                 "entity.format.tex-color",
                                                 "entity.format.color-tex-light",
                                                 "entity.format.tex-light-color",
                                                 "entity.format.tex-color-normal",
                                                 "entity.format.pbr",
                                                 "entity.format.pbr-compact",
                                                 "entity.format.captured-lines"};
        static_assert(std::size(labels) == World::NUM_VERTEX_FORMATS);
        std::array<uint64_t, World::NUM_VERTEX_FORMATS> counts{};
        size_t geometry = 0;
        for (int e = 0; e < task.entityCount; ++e) {
            for (int i = 0; i < task.entityGeometryCounts[e]; ++i, ++geometry) {
                const int format = task.vertexFormats[geometry];
                if (format >= 0 && format < World::NUM_VERTEX_FORMATS && task.vertexCounts[geometry] > 0)
                    counts[format] += task.vertexCounts[geometry];
            }
        }
        for (int i = 0; i < World::NUM_VERTEX_FORMATS; ++i)
            if (counts[i])
                mcvr::profile::emit(mcvr::profile::frame, 5, labels[i], counts[i], counts[i] * worldVertexStride(i));
    }
    mcvr::profile::Accumulated formatPhase("entity.convert.format"), topologyPhase("entity.convert.topology"),
        materialPhase("entity.convert.material"), recordPhase("entity.queue.record-state"),
        geometryPhase("entity.queue.geometry-state"), smallPairPhase("entity.queue.pair-scan-le64"),
        largePairPhase("entity.queue.pair-scan-gt64"), overlayPhase("entity.queue.eye-overlays"),
        dataPhase("entity.queue.build-record");
    uint64_t smallPairCalls = 0, smallPairVertices = 0, largePairCalls = 0, largePairVertices = 0, pairMatches = 0;
    {
        mcvr::profile::Scope acquireProfile("entity.queue.acquire-context");
        Renderer::instance().framework()->safeAcquireCurrentContext();
    }
    auto framework = Renderer::instance().framework();
    auto vma = framework->vma();
    auto device = framework->device();
    auto physicalDevice = framework->physicalDevice();
    std::vector<std::shared_ptr<EntityBuildData>> preparedEntityData;
    std::vector<std::shared_ptr<EntityBuildData>> preparedPostData;
    mcvr::EntityDirectInputLayout directInputLayout;

    std::set<int> textureIDs;

    uint32_t geometryAccu = 0;
    for (int e = 0; e < task.entityCount; e++) {
        mcvr::profile::Scope recordProfile(recordPhase);
        uint32_t geometryIndex = geometryAccu;
        uint32_t geometryCountIncludeGlint = task.entityGeometryCounts[e];
        geometryAccu += geometryCountIncludeGlint;

        bool hasLineGeometry = false;
        std::vector<uint32_t> geometryMaterialFlags;
        std::vector<glm::vec4> geometryDrawColours;
        std::vector<glm::vec4> geometryEyeColours;
        std::vector<uint32_t> geometryEmissionPolicies;
        geometryDrawColours.reserve(geometryCountIncludeGlint);
        std::vector<bool> authoredQuads;
        std::vector<World::GeometryTypes> geometryTypes;
        std::vector<std::string> geometryGroupNames;
        std::vector<std::string> geometryContentNames;
        std::vector<std::vector<vk::VertexFormat::PBRVertex>> vertices;
        std::vector<std::vector<uint32_t>> indices;
        std::vector<mcvr::EntityRawGeometry> rawGeometry;
        std::vector<uint32_t> emissiveOverlayTextureIDs;
        std::vector<std::string> shaderKeys;
        std::vector<std::string> materialKeys;
        // JNI already supplies these sizes. Reserve without changing filtering or element order.
        geometryMaterialFlags.reserve(geometryCountIncludeGlint);
        geometryTypes.reserve(geometryCountIncludeGlint);
        geometryGroupNames.reserve(geometryCountIncludeGlint);
        geometryContentNames.reserve(geometryCountIncludeGlint);
        vertices.reserve(geometryCountIncludeGlint);
        indices.reserve(geometryCountIncludeGlint);
        rawGeometry.reserve(geometryCountIncludeGlint);
        emissiveOverlayTextureIDs.reserve(geometryCountIncludeGlint);
        shaderKeys.reserve(geometryCountIncludeGlint);
        materialKeys.reserve(geometryCountIncludeGlint);
        int hashCode = task.entityHashCodes[e];
        double x = task.entityXs[e];
        double y = task.entityYs[e];
        double z = task.entityZs[e];
        int rayTracingFlag = task.entityRayTracingFlags[e];
        int postRenderFlag = task.entityPostRenderFlags[e];
        int prebuiltBLAS = task.entityPrebuiltBLASs[e];
        World::Coordinates coordinate = task.coordinate;
        bool post = task.entityPosts[e];

        std::vector<uint8_t> surfaceQualification;
        bool layerOwner = false;
        for (uint32_t i = 0; i < geometryCountIncludeGlint; ++i)
            layerOwner |= (uint32_t(task.geometryTypes[geometryIndex + i]) & mcvr::abi::SOURCE_SURFACE_LAYER_BIT) != 0;
        layerOwner = layerOwner && !post && (task.worldToken == 0 || task.localModelResource);
        bool eyeLayer = false;
        for (uint32_t i = 0; i < geometryCountIncludeGlint; ++i)
            eyeLayer |= mcvr::surface::eyeOverlay(
                mcvr::surface::sourceEmission(static_cast<uint32_t>(task.geometryTypes[geometryIndex + i])));

        uint32_t geometryCountWithoutGlint = 0;
        for (int i = 0; i < task.entityGeometryCounts[e]; i++) {
            mcvr::profile::Scope geometryProfile(geometryPhase);
            // Reject incomplete QUADS before the legacy expansion can read j+3.
            if (task.geometryIndexCounts == nullptr)
                WorldMeshContract::validateSourceSurfaceCount(task.indexFormats[geometryIndex + i],
                                                              task.vertexCounts[geometryIndex + i]);
            World::GeometryTypes geometryType =
                static_cast<World::GeometryTypes>(task.geometryTypes[geometryIndex + i] & 0xff);
            geometryMaterialFlags.push_back(mcvr::faces::withAlphaMode(
                mcvr::surface::sourceFaces(static_cast<uint32_t>(task.geometryTypes[geometryIndex + i])),
                // PBR definitions may omit draw-level alpha; their vertex modes are authoritative.
                task.geometryAlphaModes ? static_cast<uint32_t>(task.geometryAlphaModes[geometryIndex + i]) :
                                          mcvr::abi::ALPHA_OPAQUE));
            geometryEmissionPolicies.push_back(
                mcvr::surface::sourceEmission(static_cast<uint32_t>(task.geometryTypes[geometryIndex + i])));
            auto drawColour = task.geometryDrawColours ? task.geometryDrawColours[geometryIndex + i] : glm::vec4(1.0f);
            mcvr::surface::validateDrawColour(glm::value_ptr(drawColour));
            geometryDrawColours.push_back(drawColour);
            authoredQuads.push_back(task.indexFormats[geometryIndex + i] == static_cast<int>(World::DrawMode::QUADS));
            int geometryTexture = task.geometryTextures[geometryIndex + i];
            geometryTypes.push_back(geometryType);
            surfaceQualification.push_back(
                layerOwner &&
                (uint32_t(task.geometryTypes[geometryIndex + i]) & mcvr::abi::SOURCE_SURFACE_LAYER_BIT) != 0 &&
                (geometryType == World::WORLD_SOLID || geometryType == World::WORLD_TRANSPARENT));
            if (task.geometryGroupNames != nullptr && task.geometryGroupNames[geometryIndex + i] != nullptr) {
                geometryGroupNames.emplace_back(task.geometryGroupNames[geometryIndex + i]);
            } else {
                geometryGroupNames.emplace_back("Entity");
            }
            if (task.geometryContentNames != nullptr && task.geometryContentNames[geometryIndex + i] != nullptr) {
                geometryContentNames.emplace_back(task.geometryContentNames[geometryIndex + i]);
            } else {
                geometryContentNames.emplace_back("");
            }
            shaderKeys.emplace_back(task.geometryShaderKeys != nullptr &&
                                            task.geometryShaderKeys[geometryIndex + i] != nullptr ?
                                        task.geometryShaderKeys[geometryIndex + i] :
                                        "");
            materialKeys.emplace_back(task.geometryMaterialKeys != nullptr &&
                                              task.geometryMaterialKeys[geometryIndex + i] != nullptr ?
                                          task.geometryMaterialKeys[geometryIndex + i] :
                                          "");
            const bool lineInput =
                task.indexFormats[geometryIndex + i] >= 0 && task.indexFormats[geometryIndex + i] <= 3;
            mcvr::lines::Style lineStyle;
            const bool validLineStyle =
                !lineInput ||
                (task.geometryLineStyles != nullptr &&
                 mcvr::lines::decodeStyle(
                     {task.geometryLineStyles + (geometryIndex + i) * mcvr::lines::styleBytes, mcvr::lines::styleBytes},
                     lineStyle));
            hasLineGeometry |= lineInput && validLineStyle;
            const bool semanticEmission = mcvr::surface::forceUnitEmission(geometryEmissionPolicies.back());

            auto &geometryVertices = vertices.emplace_back();
            auto &geometryIndices = indices.emplace_back();

            auto &raw = rawGeometry.emplace_back();
            if (geometryTypes.back() != World::BOAT_WATER_MASK && gpuEntityConversionEnabled() &&
                mcvr::rawEntityConversionEligible({task.vertexFormats[geometryIndex + i],
                                                   task.indexFormats[geometryIndex + i],
                                                   task.vertexCounts[geometryIndex + i], post, task.worldToken != 0,
                                                   task.geometryIndexCounts != nullptr, eyeLayer || layerOwner,
                                                   input.cloudCapturing_, prebuiltBLAS >= 0}) &&
                ![&] {
                    const auto count = static_cast<uint32_t>(task.vertexCounts[geometryIndex + i]);
                    const uint32_t corners = authoredQuads.back() ? 4u : 3u;
                    const bool small = count / corners <= 64;
                    mcvr::profile::Scope pairProfile(small ? smallPairPhase : largePairPhase);
                    bool mediumBoundary = false;
                    const bool matched = rawHasTwinQuads(task, geometryIndex + i, hashCode,
                                                         geometryContentNames.back() + "/" + geometryGroupNames.back(),
                                                         x, y, z, mediumBoundary);
                    if (mediumBoundary) geometryMaterialFlags.back() |= mcvr::faces::mediumBoundary;
                    if (mcvr::profile::enabled()) {
                        (small ? smallPairCalls : largePairCalls)++;
                        (small ? smallPairVertices : largePairVertices) += count;
                        pairMatches += matched;
                    }
                    return matched || mediumBoundary;
                }()) {
                mcvr::profile::Scope capture(formatPhase);
                const uint32_t count = task.vertexCounts[geometryIndex + i];
                const uint32_t sourceStride = mcvr::pbrSourceStride(task.vertexFormats[geometryIndex + i]);
                const size_t sourceBytes =
                    task.directEntityInput ?
                        mcvr::checkedEntitySourceBytes(
                            count, sourceStride,
                            static_cast<uint64_t>(task.geometryVertexByteCounts[geometryIndex + i])) :
                        mcvr::entitySourceByteCount(count, sourceStride);
                raw.wordCount = mcvr::entityWordCount(sourceBytes);
                raw.deferred = true;
                if (task.directEntityInput) {
                    raw.pendingSource = static_cast<const std::byte *>(task.vertices[geometryIndex + i]);
                    raw.pendingSourceBytes = sourceBytes;
                    raw.pendingSourceOffsetBytes = directInputLayout.append(sourceBytes);
                } else {
                    raw.words = std::make_unique_for_overwrite<uint32_t[]>(raw.wordCount);
                    std::memcpy(raw.words.get(), task.vertices[geometryIndex + i], sourceBytes);
                }
                auto &job = raw.parameters;
                job.sourceWords = sourceStride / 4;
                job.sourceVersion = task.vertexFormats[geometryIndex + i] == World::PBR_COMPACT_V1 ? 1 : 0;
                job.deferred = 1;
                job.vertexCount = count;
                job.quadIndices = task.indexFormats[geometryIndex + i] == static_cast<int>(World::DrawMode::QUADS);
                const uint64_t indexCount = job.quadIndices ? static_cast<uint64_t>(count) / 4 * 6 : count;
                if (indexCount > UINT32_MAX) throw std::length_error("Entity index count overflow");
                job.indexCount = static_cast<uint32_t>(indexCount);
                job.normalOffset = task.normalOffset;
                job.coordinate = static_cast<uint32_t>(coordinate) & 15u;
                job.emissionPolicy = (task.geometryEmissions ? 1u : 0u) | (semanticEmission ? 2u : 0u);
                job.emissionBits =
                    task.geometryEmissions ? std::bit_cast<uint32_t>(task.geometryEmissions[geometryIndex + i]) : 0u;
                // PBR alpha is already encoded. The original contract ignores the RenderType alpha override.
                geometryCountWithoutGlint++;
                continue;
            }

            mcvr::profile::Phases conversion(formatPhase);
            if (task.vertexFormats[geometryIndex + i] == World::PBR_COMPACT_V1) {
                const auto *source = static_cast<const std::byte *>(task.vertices[geometryIndex + i]);
                const size_t count = static_cast<size_t>(task.vertexCounts[geometryIndex + i]);
                geometryVertices.reserve(count);
                for (size_t vertex = 0; vertex < count; ++vertex)
                    geometryVertices.push_back(mcvr::decodeCompactPbr(
                        {source + vertex * mcvr::compactPbrSourceBytes, mcvr::compactPbrSourceBytes}));
            } else if (task.vertexFormats[geometryIndex + i] == World::PBR_TRIANGLE) {
                geometryVertices.resize(task.vertexCounts[geometryIndex + i]);
                std::memcpy(geometryVertices.data(), task.vertices[geometryIndex + i],
                            task.vertexCounts[geometryIndex + i] * sizeof(vk::VertexFormat::PBRVertex));
            } else {
                geometryVertices.reserve(task.vertexCounts[geometryIndex + i]);
                for (int j = 0; j < task.vertexCounts[geometryIndex + i]; j++) {
                    vk::VertexFormat::PBRVertex vertex{};

                    switch (task.vertexFormats[geometryIndex + i]) {
                        case World::POSITION_COLOR_TEXTURE_LIGHT_NORMAL: {
                            vk::VertexFormat::PositionColorTexLightNormal *vertices =
                                static_cast<vk::VertexFormat::PositionColorTexLightNormal *>(
                                    task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            vertex.useTexture = 1;
                            vertex.textureUV = vertices[j].uv0;

                            vertex.useLight = 1;
                            vertex.lightUV = glm::ivec2{
                                vertices[j].uv2 & 0xFFFF,
                                (vertices[j].uv2 >> 16) & 0xFFFF,
                            };

                            vertex.useNorm = 1;
                            vertex.norm = glm::vec3{
                                (int8_t)(vertices[j].normal & 0xFF),
                                (int8_t)((vertices[j].normal >> 8) & 0xFF),
                                (int8_t)((vertices[j].normal >> 16) & 0xFF),
                            };

                            break;
                        }
                        case World::POSITION_COLOR_TEXTURE_OVERLAY_LIGHT_NORMAL: {
                            vk::VertexFormat::PositionColorTexOverlayLightNormal *vertices =
                                static_cast<vk::VertexFormat::PositionColorTexOverlayLightNormal *>(
                                    task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            vertex.useTexture = 1;
                            vertex.textureUV = vertices[j].uv0;

                            vertex.useOverlay = 1;
                            vertex.overlayUV = glm::ivec2{vertices[j].uv1 & 0xFFFF, (vertices[j].uv1 >> 16) & 0xFFFF};

                            vertex.useLight = 1;
                            vertex.lightUV = glm::vec2{
                                vertices[j].uv2 & 0xFFFF,
                                (vertices[j].uv2 >> 16) & 0xFFFF,
                            };

                            vertex.useNorm = 1;
                            vertex.norm = glm::vec3{
                                (int8_t)(vertices[j].normal & 0xFF),
                                (int8_t)((vertices[j].normal >> 8) & 0xFF),
                                (int8_t)((vertices[j].normal >> 16) & 0xFF),
                            };

                            break;
                        }
                        case World::POSITION_TEXTURE_COLOR_LIGHT: {
                            vk::VertexFormat::PositionTexColorLight *vertices =
                                static_cast<vk::VertexFormat::PositionTexColorLight *>(
                                    task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useTexture = 1;
                            vertex.textureUV = vertices[j].uv0;

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            vertex.useLight = 1;
                            vertex.lightUV = glm::vec2{
                                vertices[j].uv2 & 0xFFFF,
                                (vertices[j].uv2 >> 16) & 0xFFFF,
                            };

                            break;
                        }
                        case World::POSITION: {
                            vk::VertexFormat::PositionOnly *vertices =
                                static_cast<vk::VertexFormat::PositionOnly *>(task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            break;
                        }
                        case World::POSITION_COLOR: {
                            vk::VertexFormat::PositionColor *vertices =
                                static_cast<vk::VertexFormat::PositionColor *>(task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            break;
                        }
                        case World::CAPTURED_LINES: {
                            const auto &source =
                                static_cast<const mcvr::lines::SourceVertex *>(task.vertices[geometryIndex + i])[j];
                            vertex.pos = source.position;
                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4(source.color & 255, (source.color >> 8) & 255,
                                                          (source.color >> 16) & 255, (source.color >> 24) & 255) /
                                                255.0f;
                            vertex.useNorm = 1;
                            vertex.norm = glm::vec3(int8_t(source.normal & 255), int8_t((source.normal >> 8) & 255),
                                                    int8_t((source.normal >> 16) & 255));
                            break;
                        }
                        case World::LINES: {
                            vk::VertexFormat::PositionColorNormal *vertices =
                                static_cast<vk::VertexFormat::PositionColorNormal *>(task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            vertex.useNorm = 1;
                            vertex.norm = glm::vec3{
                                (int8_t)(vertices[j].normal & 0xFF),
                                (int8_t)((vertices[j].normal >> 8) & 0xFF),
                                (int8_t)((vertices[j].normal >> 16) & 0xFF),
                            };

                            break;
                        }
                        case World::POSITION_COLOR_LIGHT: {
                            vk::VertexFormat::PositionColorLight *vertices =
                                static_cast<vk::VertexFormat::PositionColorLight *>(task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            vertex.useLight = 1;
                            vertex.lightUV = glm::vec2{
                                vertices[j].uv2 & 0xFFFF,
                                (vertices[j].uv2 >> 16) & 0xFFFF,
                            };

                            break;
                        }
                        case World::POSITION_TEXTURE: {
                            vk::VertexFormat::PositionTex *vertices =
                                static_cast<vk::VertexFormat::PositionTex *>(task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useTexture = 1;
                            vertex.textureUV = vertices[j].uv;

                            break;
                        }
                        case World::POSITION_TEXTURE_COLOR: {
                            vk::VertexFormat::PositionTexColor *vertices =
                                static_cast<vk::VertexFormat::PositionTexColor *>(task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useTexture = 1;
                            vertex.textureUV = vertices[j].uv;

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            break;
                        }
                        case World::POSITION_COLOR_TEXTURE_LIGHT: {
                            vk::VertexFormat::PositionColorTexLight *vertices =
                                static_cast<vk::VertexFormat::PositionColorTexLight *>(
                                    task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            vertex.useTexture = 1;
                            vertex.textureUV = vertices[j].uv0;

                            vertex.useLight = 1;
                            vertex.lightUV = glm::vec2{
                                vertices[j].uv2 & 0xFFFF,
                                (vertices[j].uv2 >> 16) & 0xFFFF,
                            };

                            break;
                        }
                        case World::POSITION_TEXTURE_LIGHT_COLOR: {
                            vk::VertexFormat::PositionTexLightColor *vertices =
                                static_cast<vk::VertexFormat::PositionTexLightColor *>(
                                    task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useTexture = 1;
                            vertex.textureUV = vertices[j].uv0;

                            vertex.useLight = 1;
                            vertex.lightUV = glm::vec2{
                                vertices[j].uv2 & 0xFFFF,
                                (vertices[j].uv2 >> 16) & 0xFFFF,
                            };

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            break;
                        }
                        case World::POSITION_TEXTURE_COLOR_NORMAL: {
                            vk::VertexFormat::PositionTexColorNormal *vertices =
                                static_cast<vk::VertexFormat::PositionTexColorNormal *>(
                                    task.vertices[geometryIndex + i]);

                            vertex.pos = vertices[j].position;

                            vertex.useTexture = 1;
                            vertex.textureUV = vertices[j].uv0;

                            vertex.useColorLayer = 1;
                            vertex.colorLayer = glm::vec4{
                                vertices[j].color & 0xFF,
                                (vertices[j].color >> 8) & 0xFF,
                                (vertices[j].color >> 16) & 0xFF,
                                (vertices[j].color >> 24) & 0xFF,
                            };
                            vertex.colorLayer /= 255.0;

                            vertex.useNorm = 1;
                            vertex.norm = glm::vec3{
                                (int8_t)(vertices[j].normal & 0xFF),
                                (int8_t)((vertices[j].normal >> 8) & 0xFF),
                                (int8_t)((vertices[j].normal >> 16) & 0xFF),
                            };

                            break;
                        }
                    }

                    vertex.textureID = geometryTexture;

                    geometryVertices.push_back(vertex);
                }
            }

            conversion.next(topologyPhase);
            const auto drawMode = static_cast<World::DrawMode>(task.indexFormats[geometryIndex + i]);
            const bool hasExplicitIndexContract = task.geometryIndexCounts != nullptr &&
                                                  task.geometryIndexTypes != nullptr && task.geometryIndices != nullptr;
            if (hasExplicitIndexContract && !lineInput) {
                geometryIndices = WorldMeshContract::triangulate(
                    static_cast<int>(drawMode),
                    decodeDrawIndices(task, geometryIndex + i, static_cast<uint32_t>(geometryVertices.size()),
                                      drawMode));
                for (auto &vertex : geometryVertices) {
                    if (task.normalOffset && vertex.useNorm) {
                        vertex.pos = mcvr::geometry::finalPosition(vertex.pos, vertex.norm, true);
                    }
                    vertex.coordinate = coordinate;
                    if (post) { vertex.postBase = {x, y, z}; }
                    if (vertex.useTexture) { textureIDs.insert(vertex.textureID); }
                }
            } else
                switch (drawMode) {
                    case World::DrawMode::TRIANGLES: {
                        for (int j = 0; j + 2 < task.vertexCounts[geometryIndex + i]; j += 3) {
                            geometryIndices.push_back(j);
                            geometryIndices.push_back(j + 1);
                            geometryIndices.push_back(j + 2);
                        }
                        for (auto &vertex : geometryVertices) {
                            if (task.normalOffset && vertex.useNorm) {
                                vertex.pos = mcvr::geometry::finalPosition(vertex.pos, vertex.norm, true);
                            }
                            vertex.coordinate = coordinate;
                            if (post) { vertex.postBase = {x, y, z}; }
                            if (vertex.useTexture) { textureIDs.insert(vertex.textureID); }
                        }
                        break;
                    }
                    case World::DrawMode::QUADS: {
                        for (int j = 0; j < task.vertexCounts[geometryIndex + i]; j += 4) {
                            geometryIndices.push_back(j + 0);
                            geometryIndices.push_back(j + 1);
                            geometryIndices.push_back(j + 2);
                            geometryIndices.push_back(j + 2);
                            geometryIndices.push_back(j + 3);
                            geometryIndices.push_back(j + 0);

                            if (task.normalOffset) {
                                if (geometryVertices[j + 0].useNorm)
                                    geometryVertices[j + 0].pos = mcvr::geometry::finalPosition(
                                        geometryVertices[j + 0].pos, geometryVertices[j + 0].norm, true);
                                if (geometryVertices[j + 1].useNorm)
                                    geometryVertices[j + 1].pos = mcvr::geometry::finalPosition(
                                        geometryVertices[j + 1].pos, geometryVertices[j + 1].norm, true);
                                if (geometryVertices[j + 2].useNorm)
                                    geometryVertices[j + 2].pos = mcvr::geometry::finalPosition(
                                        geometryVertices[j + 2].pos, geometryVertices[j + 2].norm, true);
                                if (geometryVertices[j + 3].useNorm)
                                    geometryVertices[j + 3].pos = mcvr::geometry::finalPosition(
                                        geometryVertices[j + 3].pos, geometryVertices[j + 3].norm, true);
                            }

                            geometryVertices[j + 0].coordinate = coordinate;
                            geometryVertices[j + 1].coordinate = coordinate;
                            geometryVertices[j + 2].coordinate = coordinate;
                            geometryVertices[j + 3].coordinate = coordinate;

                            if (post) {
                                geometryVertices[j + 0].postBase = {x, y, z};
                                geometryVertices[j + 1].postBase = {x, y, z};
                                geometryVertices[j + 2].postBase = {x, y, z};
                                geometryVertices[j + 3].postBase = {x, y, z};
                            }

                            if (geometryVertices[j + 3].useTexture) {
                                textureIDs.insert(geometryVertices[j + 0].textureID);
                                textureIDs.insert(geometryVertices[j + 1].textureID);
                                textureIDs.insert(geometryVertices[j + 2].textureID);
                                textureIDs.insert(geometryVertices[j + 3].textureID);
                            }
                        }

                        break;
                    }
                    case World::DrawMode::TRIANGLE_STRIP: {
                        geometryIndices = WorldMeshContract::sequentialSurfaceTriangles(static_cast<int>(drawMode),
                                                                                        geometryVertices.size());
                        // Keep each source vertex and all of its attributes; a strip is not a series
                        // of replacement quads, and odd counts need no speculative j+1 access.
                        for (auto &vertex : geometryVertices) {
                            vertex.coordinate = coordinate;
                            if (post) vertex.postBase = {x, y, z};
                            if (vertex.useTexture) textureIDs.insert(vertex.textureID);
                        }
                        break;
                    }
                    case World::DrawMode::DEBUG_LINE_STRIP:
                    case World::DrawMode::LINE_STRIP:
                    case World::DrawMode::DEBUG_LINES:
                    case World::DrawMode::LINES: {
                        if (!validLineStyle) {
                            logInvalidLineWidthOnce(geometryContentNames.back(), drawMode, 0);
                            geometryVertices.clear();
                            break;
                        }
                        std::vector<vk::VertexFormat::PBRVertex> expanded;
                        const auto &owner = lineStyle.owner;
                        const mcvr::lines::Frame ownerFrame{{owner[0], owner[1], owner[2]},
                                                            {owner[3], owner[4], owner[5]},
                                                            {owner[6], owner[7], owner[8]}};
                        const bool captured = task.vertexFormats[geometryIndex + i] == World::CAPTURED_LINES;
                        const auto *lineSources =
                            captured ?
                                static_cast<const mcvr::lines::SourceVertex *>(task.vertices[geometryIndex + i]) :
                                nullptr;
                        for (const auto [first, second] : mcvr::lines::segments(
                                 static_cast<int>(drawMode), static_cast<uint32_t>(geometryVertices.size()))) {
                            const auto &from = geometryVertices[first];
                            const auto &to = geometryVertices[second];
                            // Zero-alpha strip connectors are source separators, not opaque geometry.
                            if (from.colorLayer.a <= 0.0f && to.colorLayer.a <= 0.0f) continue;
                            auto frame =
                                captured ? mcvr::lines::drawingFrame(lineSources[first], ownerFrame) : ownerFrame;
                            auto [success, corners] = mcvr::lines::prism(from.pos, to.pos, lineStyle.width, frame);
                            if (!success) continue;
                            const auto base = static_cast<uint32_t>(expanded.size());
                            for (int k = 0; k < 8; ++k) {
                                expanded.push_back({.pos = corners[k],
                                                    .useColorLayer = 1,
                                                    .colorLayer = k < 4 ? from.colorLayer : to.colorLayer});
                                expanded.back().coordinate = coordinate;
                                if (post) expanded.back().postBase = {x, y, z};
                            }
                            for (uint32_t index : mcvr::lines::prismIndices) geometryIndices.push_back(base + index);
                        }
                        geometryVertices = std::move(expanded);
                        break;
                    }
                    default: {
                        throw std::runtime_error("Shouldn't be touched");
                    }
                }

            conversion.next(materialPhase);
            if (lineInput && validLineStyle) {
                for (auto &vertex : geometryVertices) {
                    vertex.alphaMode = lineStyle.alphaMode;
                    vertex.albedoEmission = lineStyle.emission;
                }
            }
            const bool pbrSource = task.vertexFormats[geometryIndex + i] == World::PBR_TRIANGLE ||
                                   task.vertexFormats[geometryIndex + i] == World::PBR_COMPACT_V1;
            for (auto &vertex : geometryVertices) {
                if (task.geometryUvTransforms && vertex.useTexture) {
                    const auto &uv = task.geometryUvTransforms[geometryIndex + i];
                    const auto original = vertex.textureUV;
                    vertex.textureUV = {uv[0] * original.x + uv[1] * original.y + uv[2],
                                        uv[3] * original.x + uv[4] * original.y + uv[5]};
                }
                if (!lineInput && task.geometryAlphaModes != nullptr) {
                    vertex.alphaMode = WorldMeshContract::alphaMode(
                        pbrSource, vertex.alphaMode, static_cast<uint32_t>(task.geometryAlphaModes[geometryIndex + i]));
                }
                geometryMaterialFlags.back() =
                    mcvr::faces::withAlphaMode(geometryMaterialFlags.back(), vertex.alphaMode);
                if (!lineInput && task.geometryEmissions != nullptr) {
                    vertex.albedoEmission =
                        WorldMeshContract::emission(vertex.albedoEmission, task.geometryEmissions[geometryIndex + i]);
                }
            }

            if (!lineInput && semanticEmission) {
                for (auto &vertex : geometryVertices) { vertex.albedoEmission = 1.0f; }
            }

            if (geometryVertices.empty() || geometryIndices.empty()) {
                vertices.pop_back();
                indices.pop_back();
                rawGeometry.pop_back();
                geometryMaterialFlags.pop_back();
                geometryDrawColours.pop_back();
                geometryEmissionPolicies.pop_back();
                authoredQuads.pop_back();
                geometryTypes.pop_back();
                surfaceQualification.pop_back();
                geometryGroupNames.pop_back();
                geometryContentNames.pop_back();
                shaderKeys.pop_back();
                materialKeys.pop_back();
            } else {
                geometryCountWithoutGlint++;
            }
        }

        {
            mcvr::profile::Scope overlayProfile(overlayPhase);
            // Eye draws become emission on their own source. The remaining coatings still
            // participate in ordered coverage, including those on unrelated parts of this model.
            if (eyeLayer && !post && (task.worldToken == 0 || task.localModelResource)) {
                composeEmissiveEyeOverlays(geometryMaterialFlags, geometryEmissionPolicies, geometryEyeColours,
                                           geometryDrawColours, vertices, indices, emissiveOverlayTextureIDs,
                                           authoredQuads, geometryTypes, geometryGroupNames, geometryContentNames,
                                           rawGeometry, surfaceQualification, shaderKeys, materialKeys);
                geometryCountWithoutGlint = static_cast<uint32_t>(vertices.size());
            } else {
                emissiveOverlayTextureIDs.assign(vertices.size(), 0u);
                geometryEyeColours.assign(vertices.size(), glm::vec4(1.0f));
            }
        }

        if (geometryCountWithoutGlint == 0) { continue; }

        std::shared_ptr<EntityBuildData> chunkBuildData;
        {
            mcvr::profile::Scope dataProfile(dataPhase);
            chunkBuildData = EntityBuildData::create(
                hashCode, x, y, z, rayTracingFlag, postRenderFlag, prebuiltBLAS, coordinate, geometryCountWithoutGlint,
                std::move(geometryTypes), std::move(geometryGroupNames), std::move(geometryContentNames),
                std::move(vertices), std::move(indices), std::move(emissiveOverlayTextureIDs), task.worldToken,
                task.frameToken, task.resourceGeneration, task.stageToken, task.stage, std::move(shaderKeys),
                std::move(materialKeys));
        }

        if (hasLineGeometry) {
            bool hasLine = false;
            uint64_t layout = 1469598103934665603ull;
            for (int geometry = 0; geometry < task.entityGeometryCounts[e]; ++geometry) {
                const auto index = geometryIndex + geometry;
                mcvr::lines::Style style;
                const bool line =
                    task.indexFormats[index] >= 0 && task.indexFormats[index] <= 3 &&
                    mcvr::lines::decodeStyle(
                        {task.geometryLineStyles + index * mcvr::lines::styleBytes, mcvr::lines::styleBytes}, style);
                hasLine |= line;
                layout = (layout ^ (line ? style.source : 0u)) * 1099511628211ull;
                layout = (layout ^ uint32_t(task.indexFormats[index])) * 1099511628211ull;
                if (task.geometryGroupNames && task.geometryGroupNames[index])
                    for (const unsigned char c : std::string_view(task.geometryGroupNames[index]))
                        layout = (layout ^ c) * 1099511628211ull;
            }
            chunkBuildData->lineLayoutKey = hasLine ? layout : 0;
        }
        chunkBuildData->geometryMaterialFlags = std::move(geometryMaterialFlags);
        chunkBuildData->geometryDrawColours = std::move(geometryDrawColours);
        chunkBuildData->geometryEyeColours = std::move(geometryEyeColours);
        chunkBuildData->authoredQuads = std::move(authoredQuads);
        chunkBuildData->rawGeometry = std::move(rawGeometry);
        chunkBuildData->surfaceLayerOwner = layerOwner && geometryCountWithoutGlint > 1;
        chunkBuildData->surfaceLayerQualification = std::move(surfaceQualification);
        if (task.directEntityInput) {
            if (post)
                preparedPostData.push_back(std::move(chunkBuildData));
            else
                preparedEntityData.push_back(std::move(chunkBuildData));
        } else if (post) {
            input.entityPostBuildDataBatch_->addData(std::move(chunkBuildData));
        } else {
            input.entityBuildDataBatch_->addData(std::move(chunkBuildData));
        }

        // mcvr::log::info("Entities") << "used texture ids: ";
        // for (auto id : textureIDs) { mcvr::log::info("Entities") << id << " "; }
        // mcvr::log::info("Entities") << std::endl;
    }

    if (mcvr::profile::enabled()) {
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.queue.pair-le64-calls", smallPairCalls, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.queue.pair-le64-vertices", smallPairVertices, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.queue.pair-gt64-calls", largePairCalls, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.queue.pair-gt64-vertices", largePairVertices, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.queue.pair-matches", pairMatches, 0);
    }
    if (!task.directEntityInput) return;

    mcvr::profile::Phases directProfile("entity.queue.direct-ranges");

    const size_t directBytes = directInputLayout.totalBytes();
    const auto storageLimit = physicalDevice->properties().limits.maxStorageBufferRange;
    const bool directWithinLimits =
        directInputLayout.withinLimit() && directBytes != 0 && directBytes <= static_cast<size_t>(storageLimit);
    if (directWithinLimits) {
        const uint32_t totalWords = mcvr::entityWordCount(directBytes);
        auto validateRanges = [totalWords](const auto &datas) {
            for (const auto &data : datas)
                for (const auto &raw : data->rawGeometry) {
                    if (!raw.pendingSource) continue;
                    if (raw.pendingSourceOffsetBytes % sizeof(uint32_t) != 0)
                        throw std::length_error("Entity direct source offset is not word aligned");
                    const uint32_t first = mcvr::entityWordCount(raw.pendingSourceOffsetBytes);
                    if (first > totalWords || raw.wordCount > totalWords - first)
                        throw std::length_error("Entity direct source range exceeds its input buffer");
                }
        };
        validateRanges(preparedEntityData);
        validateRanges(preparedPostData);
    }

    std::shared_ptr<mcvr::EntityDirectInputBatch> directInput;
    directProfile.next("entity.queue.direct-allocation");
    if (directWithinLimits && mcvr::EntityDirectInputBudget::tryReserve(directBytes)) {
        try {
            directInput = std::make_shared<mcvr::EntityDirectInputBatch>();
            directInput->byteCount = directBytes;
            directInput->ownsBudgetReservation = true;
        } catch (...) {
            mcvr::EntityDirectInputBudget::release(directBytes);
            throw;
        }
        directInput->buffer =
            vk::DeviceLocalBuffer::create(vma, device, false, directBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        directInput->buffer->writeToStagingBuffer([&](void *mapped, size_t mappedBytes) {
            mcvr::profile::Scope copyProfile("entity.queue.direct-copy");
            if (mappedBytes < directBytes)
                throw std::length_error("Entity direct input staging is shorter than its source data");
            auto copySources = [&](const auto &datas) {
                for (const auto &data : datas)
                    for (const auto &raw : data->rawGeometry) {
                        if (!raw.pendingSource) continue;
                        if (raw.pendingSourceOffsetBytes > directBytes ||
                            raw.pendingSourceBytes > directBytes - raw.pendingSourceOffsetBytes)
                            throw std::length_error("Entity direct source exceeds its input allocation");
                        std::memcpy(static_cast<std::byte *>(mapped) + raw.pendingSourceOffsetBytes, raw.pendingSource,
                                    raw.pendingSourceBytes);
                    }
            };
            copySources(preparedEntityData);
            copySources(preparedPostData);
        });

        directProfile.next("entity.queue.direct-bind");
        auto bindSources = [&](auto &datas) {
            for (auto &data : datas)
                for (auto &raw : data->rawGeometry) {
                    if (!raw.pendingSource) continue;
                    raw.sourceWordOffset = mcvr::entityWordCount(raw.pendingSourceOffsetBytes);
                    raw.directInput = directInput;
                    raw.pendingSource = nullptr;
                    raw.pendingSourceBytes = 0;
                    raw.pendingSourceOffsetBytes = 0;
                }
        };
        bindSources(preparedEntityData);
        bindSources(preparedPostData);
    } else {
        directProfile.next("entity.queue.legacy-copy");
        auto copyToLegacyOwner = [&](auto &datas) {
            for (auto &data : datas)
                for (auto &raw : data->rawGeometry) {
                    if (!raw.pendingSource) continue;
                    raw.words = std::make_unique_for_overwrite<uint32_t[]>(raw.wordCount);
                    std::memcpy(raw.words.get(), raw.pendingSource, raw.pendingSourceBytes);
                    raw.pendingSource = nullptr;
                    raw.pendingSourceBytes = 0;
                    raw.pendingSourceOffsetBytes = 0;
                }
        };
        copyToLegacyOwner(preparedEntityData);
        copyToLegacyOwner(preparedPostData);
    }

    directProfile.next("entity.queue.publish");
    auto reserveAppend = [](auto &destination, size_t count) {
        if (count > destination.max_size() - destination.size())
            throw std::length_error("Entity submission batch size overflow");
        destination.reserve(destination.size() + count);
    };
    auto &entityDestination = input.entityBuildDataBatch_->datas;
    auto &postDestination = input.entityPostBuildDataBatch_->datas;
    reserveAppend(entityDestination, preparedEntityData.size());
    reserveAppend(postDestination, preparedPostData.size());
    entityDestination.insert(entityDestination.end(), std::make_move_iterator(preparedEntityData.begin()),
                             std::make_move_iterator(preparedEntityData.end()));
    postDestination.insert(postDestination.end(), std::make_move_iterator(preparedPostData.begin()),
                           std::make_move_iterator(preparedPostData.end()));

    if (mcvr::profile::enabled() && directBytes) {
        if (directInput) {
            mcvr::profile::emit(mcvr::profile::frame, 5, "entity.source.direct-upload", 1, directBytes);
        } else {
            mcvr::profile::emit(mcvr::profile::frame, 5, "entity.source.direct-budget-fallback", 1, directBytes);
        }
    }
}

void Entities::build() {
    auto &input = frameInputs();
    if (!mcvr::FrameExecution::workerRecordingSlot()) sealFrameInputs();
    mcvr::profile::Scope auditProfile("entity-build-dispatch");
    auto pendingBuffers = Renderer::instance().buffers(Renderer::instance().framework()->worldInputSlot());
    for (const auto &model : input.rigidInputs_->models) {
        const auto &batch = *model->batch;
        for (const auto &buffer : {batch.indexBuffer, batch.positionBuffer, batch.materialBuffer})
            if (buffer && buffer->hasBuildStaging()) pendingBuffers->queueImportantWorldUpload(buffer);
        if (auto layers = batch.entities.front()->surfaceLayerBuffer; layers && layers->hasBuildStaging())
            pendingBuffers->queueImportantWorldUpload(layers);
    }
    Renderer::instance().framework()->safeAcquireCurrentContext();
    auto &pending = input.entityBuildDataBatch_->datas;
    std::vector<EntityBatch::WaterExclusion> exclusions;
    mcvr::water::extractControls(pending, [&](const auto &data) {
        for (size_t i = 0; i < data.geometryCount; ++i) {
            std::vector<glm::vec3> positions;
            positions.reserve(data.vertices[i].size());
            for (const auto &vertex : data.vertices[i]) positions.push_back(vertex.pos);
            exclusions.push_back({data.coordinate,
                                  {data.x, data.y, data.z},
                                  data.worldToken,
                                  data.frameToken,
                                  data.resourceGeneration,
                                  mcvr::water::clipPlanes(positions, data.indices[i])});
        }
        if (data.auditId) setWorldMeshAuditState(data.auditId, WorldMeshAuditState::Built);
    });
    if (mcvr::profile::enabled())
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.water.control-volumes", exclusions.size(), 0);

    const bool convert =
        gpuEntityConversionEnabled() || std::ranges::any_of(pending, [](const auto &data) {
            return std::ranges::any_of(data->rawGeometry, [](const auto &raw) { return bool(raw.computed); });
        });
    input.entityBuildDataBatch_->build(convert ? &conversionPipeline_ : nullptr,
                                       SceneRecordingScope::active() ? nullptr : cpuPreparation_.get());
    for (const auto &data : pending)
        if (data->auditId) setWorldMeshAuditState(data->auditId, WorldMeshAuditState::Built);

    if (auto conversion = input.entityBuildDataBatch_->gpuConversion) {
        auto buffers = Renderer::instance().buffers(Renderer::instance().framework()->worldInputSlot());
        for (const auto &group : conversion->sourceGroups) {
            buffers->queueImportantWorldUpload(group.input);
            buffers->queueImportantWorldUpload(group.jobs);
        }
    } else {
        Renderer::instance()
            .buffers(Renderer::instance().framework()->worldInputSlot())
            ->queueImportantWorldUpload(input.entityBuildDataBatch_->indexBuffer);
        Renderer::instance()
            .buffers(Renderer::instance().framework()->worldInputSlot())
            ->queueImportantWorldUpload(input.entityBuildDataBatch_->positionBuffer);
        Renderer::instance()
            .buffers(Renderer::instance().framework()->worldInputSlot())
            ->queueImportantWorldUpload(input.entityBuildDataBatch_->materialBuffer);
    }
    input.blasBatchBuilder_ = input.entityBuildDataBatch_->blasBatchBuilder;

    input.entityBatch_ = EntityBatch::create(input.entityBuildDataBatch_);
    input.entityBatch_->exclusions = std::move(exclusions);
    if (input.cloudBuildData_) {
        input.cloudBuildData_->build();
        auto buffers = Renderer::instance().buffers(Renderer::instance().framework()->worldInputSlot());
        buffers->queueImportantWorldUpload(input.cloudBuildData_->indexBuffer);
        buffers->queueImportantWorldUpload(input.cloudBuildData_->positionBuffer);
        buffers->queueImportantWorldUpload(input.cloudBuildData_->materialBuffer);
        input.cloudBlasBuilder_ = input.cloudBuildData_->blasBatchBuilder;
        auto batch = EntityBatch::create(input.cloudBuildData_);
        {
            std::lock_guard lock(cloudMutex_);
            cloudCache_.store(input.cloudRevision_, batch);
        }
        input.queuedClouds_.insert(input.queuedClouds_.end(), batch->entities.begin(), batch->entities.end());
    }
    input.entityBatch_->entities.insert(input.entityBatch_->entities.end(), input.queuedClouds_.begin(),
                                        input.queuedClouds_.end());
    const auto &previous = input.rigidBatch_;
    if (previous.get() != input.rigidInputs_.get() || previous->worldToken != input.activeWorldToken_ ||
        previous->frameToken != input.activeFrameToken_ ||
        previous->resourceGeneration != input.activeResourceGeneration_) {
        auto &rigid = input.rigidInputsForWrite();
        rigid.worldToken = input.activeWorldToken_;
        rigid.frameToken = input.activeFrameToken_;
        rigid.resourceGeneration = input.activeResourceGeneration_;
        input.rigidBatch_ = input.rigidInputs_;
    }
    if (mcvr::profile::enabled()) {
        const auto &rigid = *input.rigidBatch_;
        uint64_t vertices = 0;
        for (const auto &instance : rigid.instances) vertices += instance.model->vertexCount;
        for (const auto &page : rigid.retained) vertices += page.placements->vertexCount;
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.rigid.instances", rigid.count(), 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.rigid.referenced-vertices", vertices, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "entity.rigid.resident-models", input.residentModels, 0);
    }
    input.entityPostBatch_ = EntityPostBatch::create(input.entityPostBuildDataBatch_);

    for (auto entity : input.entityPostBatch_->entities) {
        for (int i = 0; i < entity->geometryCount; i++) {
            Renderer::instance()
                .buffers(Renderer::instance().framework()->worldInputSlot())
                ->queueImportantWorldUpload(entity->vertexBuffers[i], entity->indexBuffers[i]);
        }
    }
}

void Entities::releaseScene() {
    auto &input = frameInputs();
    input.transientRigidModels_.clear();
    surfaces_.clear();
    input.surfaceFields_.clear();
    surfaceGeneration_ = 0;
    persistentInstances_.clear();
    retainedSelections_.clear();
    rigidSelectionScratch_.clear();
    persistentModelPins_.clear();
    rigidModels_.clear();
    rigidGeometries_.clear();
    rigidModelBytes_ = 0;
    input.rigidBatch_.reset();
    input.rigidInputs_ = RigidInstanceBatch::create();
    cloudCache_.clear();
    input.cloudBuildData_.reset();
    input.cloudBlasBuilder_.reset();
    input.queuedClouds_.clear();
    input.cloudCapturing_ = input.cloudBuildRecorded_ = false;
    input.entityBatch_ = nullptr;
    input.entityPostBatch_ = nullptr;
    input.blasBatchBuilder_ = nullptr;
    input.entityBuildDataBatch_ = EntityBuildDataBatch::create();
    input.entityPostBuildDataBatch_ = EntityPostBuildDataBatch::create();
}

void Entities::close() {
    auto &input = frameInputs();
    input.transientRigidModels_.clear();
    cpuPreparation_.reset();
    persistentInstances_.clear();
    retainedSelections_.clear();
    rigidSelectionScratch_.clear();
    persistentModelPins_.clear();
    rigidModels_.clear();
    rigidGeometries_.clear();
    rigidModelBytes_ = 0;
    input.rigidBatch_.reset();
    input.rigidInputs_ = RigidInstanceBatch::create();
    conversionPipeline_.reset();
    cloudCache_.clear();
    input.cloudBuildData_.reset();
    input.cloudBlasBuilder_.reset();
    input.queuedClouds_.clear();
    input.cloudCapturing_ = input.cloudBuildRecorded_ = false;
    for (auto &[auditId, status] : worldMeshAuditStates_) {
        if (status < WorldMeshAuditState::Built) status = WorldMeshAuditState::Stale;
    }
    input.worldMeshFrameOpen_ = false;
    input.worldMeshStages_.clear();
    input.activeWorldToken_ = 0;
    input.activeFrameToken_ = 0;
    input.activeResourceGeneration_ = 0;
    input.entityBatch_ = nullptr;
    input.entityPostBatch_ = nullptr;
    input.entityBuildDataBatch_ = nullptr;
    input.entityPostBuildDataBatch_ = nullptr;
    input.blasBatchBuilder_ = nullptr;
}

std::shared_ptr<EntityBatch> Entities::entityBatch() {
    auto &input = frameInputs();
    Renderer::instance().framework()->safeAcquireCurrentContext();

    if (input.entityBatch_)
        return input.entityBatch_;
    else
        return nullptr;
}

std::shared_ptr<EntityPostBatch> Entities::entityPostBatch() {
    auto &input = frameInputs();
    Renderer::instance().framework()->safeAcquireCurrentContext();

    if (input.entityPostBatch_)
        return input.entityPostBatch_;
    else
        return nullptr;
}

std::shared_ptr<vk::BLASBatchBuilder> Entities::blasBatchBuilder() {
    auto &input = frameInputs();
    return input.blasBatchBuilder_;
}
