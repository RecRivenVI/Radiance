#pragma once
#include "scene_instances.hpp"

#include "core/render/world_mesh_audit.hpp"
#include "core/render/submitted_geometry_cache.hpp"
#include "core/render/entity_conversion.hpp"
#include "core/render/rigid_build_lifecycle.hpp"
#include "core/render/rigid_instances.hpp"
#include "core/render/rigid_geometry.hpp"
#include "core/render/material_faces.hpp"
#include "core/render/hit_groups.hpp"
#include "core/render/geometry_partitions.hpp"
#include "core/render/cpu_preparation_batch.hpp"

#include "common/shared.hpp"
namespace mcvr::medium {
class Mesh;
}
#include "common/singleton.hpp"
#include "core/all_extern.hpp"
#include "core/vulkan/all_core_vulkan.hpp"

#include "core/render/world.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <list>
#include <map>
#include <mutex>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include <cstdint>

class Framework;
class EntityGpuConversion;
struct ComputedSurfaceResource;
struct ComputedSurfaceDispatch;

struct EntitiesBuildTask {
    World::Coordinates coordinate;
    bool normalOffset;
    int entityCount;
    int *entityHashCodes;
    double *entityXs;
    double *entityYs;
    double *entityZs;
    int *entityRayTracingFlags;
    int *entityPostRenderFlags;
    int *entityPrebuiltBLASs;
    int *entityPosts;
    int *entityGeometryCounts;
    int *geometryTypes;
    const char **geometryGroupNames;
    const char **geometryContentNames;
    int *geometryTextures;
    int *vertexFormats;
    int *indexFormats;
    int *vertexCounts;
    void **vertices;
    uint64_t worldToken = 0;
    uint64_t frameToken = 0;
    uint64_t resourceGeneration = 0;
    uint64_t stageToken = 0;
    int stage = 0;
    int *geometryIndexTypes = nullptr;
    int *geometryIndexCounts = nullptr;
    int *geometryIndexByteCounts = nullptr;
    void **geometryIndices = nullptr;
    int *geometryAlphaModes = nullptr;
    float *geometryEmissions = nullptr;
    const char **geometryShaderKeys = nullptr;
    const char **geometryMaterialKeys = nullptr;
    const int64_t *geometryVertexByteCounts = nullptr;
    int formatAbiVersion = 0;
    bool directEntityInput = false;
    const std::byte *geometryLineStyles = nullptr;
    const glm::vec4 *geometryDrawColours = nullptr;
    const std::array<float, 6> *geometryUvTransforms = nullptr;
    bool localModelResource = false;
};

struct WorldMeshBuildTask {
    uint64_t worldToken;
    uint64_t frameToken;
    uint64_t resourceGeneration;
    uint64_t stageToken;
    int stage;
    World::Coordinates coordinate;
    double originX, originY, originZ;
    int sourceId;
    int rayTracingFlag;
    int geometryType;
    int textureId;
    int vertexFormat;
    int drawMode;
    int indexType;
    int vertexCount;
    int indexCount;
    void *vertices;
    int vertexBytes;
    void *indices;
    int indexBytes;
    int alphaMode;
    float emission;
    const char *shaderKey;
    const char *materialKey;
    uint64_t auditId;
    const std::byte *lineStyle = nullptr;
    glm::vec4 drawColour{1.0f};
};

struct EntityBuildData : public SharedObject<EntityBuildData> {
    std::vector<uint32_t> geometryMaterialFlags;
    std::shared_ptr<const mcvr::medium::Mesh> mediumMesh;
    std::vector<glm::vec4> geometryDrawColours;
    std::vector<glm::vec4> geometryEyeColours;
    uint64_t surfaceLayoutKey = 0;
    std::shared_ptr<vk::DeviceLocalBuffer> surfaceLayerBuffer;
    std::vector<VkDeviceAddress> surfaceLayerAddresses;
    bool surfaceLayerOwner = false;
    std::vector<uint8_t> surfaceLayerQualification;
    uint64_t auditId = 0;
    uint64_t lineLayoutKey = 0;
    int hashCode;
    double x, y, z;
    int rayTracingFlag;
    int postRenderFlag;
    int prebuiltBLAS;
    World::Coordinates coordinate;
    uint32_t geometryCount;
    std::vector<World::GeometryTypes> geometryTypes;
    std::vector<std::string> geometryGroupNames;
    std::vector<std::string> geometryContentNames;
    std::vector<std::vector<vk::VertexFormat::PBRVertex>> vertices;
    std::vector<std::vector<uint32_t>> indices;
    std::vector<std::vector<uint32_t>> topologyVertexFlags;
    std::vector<bool> authoredQuads;
    bool topologyPrepared = false;
    std::vector<mcvr::EntityRawGeometry> rawGeometry;
    uint32_t vertexCount(size_t i) const {
        return !rawGeometry.empty() && rawGeometry[i].present() ? rawGeometry[i].parameters.vertexCount :
                                                                  static_cast<uint32_t>(vertices[i].size());
    }
    uint32_t indexCount(size_t i) const {
        return !rawGeometry.empty() && rawGeometry[i].present() ? rawGeometry[i].parameters.indexCount :
                                                                  static_cast<uint32_t>(indices[i].size());
    }
    std::vector<uint32_t> emissiveOverlayTextureIDs;
    uint64_t worldToken;
    uint64_t frameToken;
    uint64_t resourceGeneration;
    uint64_t stageToken;
    int worldStage;
    std::vector<std::string> shaderKeys;
    std::vector<std::string> materialKeys;
    std::vector<VkDeviceAddress> indexBufferAddresses;
    std::vector<VkDeviceAddress> positionBufferAddresses;
    std::vector<VkDeviceAddress> materialBufferAddresses;
    std::shared_ptr<vk::BLAS> blas;
    std::vector<mcvr::ModelBlasPartition> blasPartitions;

    EntityBuildData(int hashCode,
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
                    uint64_t worldToken = 0,
                    uint64_t frameToken = 0,
                    uint64_t resourceGeneration = 0,
                    uint64_t stageToken = 0,
                    int worldStage = 0,
                    std::vector<std::string> &&shaderKeys = {},
                    std::vector<std::string> &&materialKeys = {});
};

struct Entity;

struct EntityBuildDataBatch : public SharedObject<EntityBuildDataBatch> {
    std::vector<std::shared_ptr<EntityBuildData>> datas;

    std::shared_ptr<vk::DeviceLocalBuffer> indexBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> positionBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> materialBuffer;
    std::shared_ptr<vk::BLASBatchBuilder> blasBatchBuilder;
    std::shared_ptr<EntityGpuConversion> gpuConversion;

    void addData(std::shared_ptr<EntityBuildData> data);
    void prepareTopology(mcvr::CpuPreparationBatch *cpuPreparation = nullptr);
    void buildMaterialView(const Entity &geometry);
    void build(std::shared_ptr<vk::ComputePipeline> *conversionPipeline = nullptr,
               mcvr::CpuPreparationBatch *cpuPreparation = nullptr);
};

struct EntityPostBuildDataBatch : public SharedObject<EntityPostBuildDataBatch> {
    std::vector<std::shared_ptr<EntityBuildData>> datas;

    void addData(std::shared_ptr<EntityBuildData> data);
};

struct Entity;
struct EntityBatch;
struct EntityPost;
struct EntityPostBatch;

struct Entity : public SharedObject<Entity> {
    // Rigid persistent models use RigidInstanceBatch and their own history namespace.
    uint64_t historyKey() const {
        return static_cast<uint32_t>(hashCode);
    }
    glm::mat4 instanceTransform{1.0f};
    std::vector<uint32_t> geometryMaterialFlags;
    std::shared_ptr<const mcvr::medium::Mesh> mediumMesh;
    std::vector<glm::vec4> geometryDrawColours;
    std::vector<glm::vec4> geometryEyeColours;
    uint64_t surfaceLayoutKey = 0;
    std::shared_ptr<vk::DeviceLocalBuffer> surfaceLayerBuffer;
    std::vector<VkDeviceAddress> surfaceLayerAddresses;
    uint64_t lineLayoutKey = 0;
    int hashCode;
    double x, y, z;
    int rayTracingFlag;
    int prebuiltBLAS;
    World::Coordinates coordinate;
    uint64_t worldToken;
    uint64_t frameToken;
    uint64_t resourceGeneration;
    uint64_t stageToken;
    int worldStage;
    std::shared_ptr<std::vector<std::string>> shaderKeys;
    std::shared_ptr<std::vector<std::string>> materialKeys;

    std::shared_ptr<vk::BLAS> blas;
    std::vector<mcvr::ModelBlasPartition> blasPartitions;
    std::shared_ptr<std::vector<VkDeviceAddress>> indexBufferAddresses;
    std::shared_ptr<std::vector<VkDeviceAddress>> positionBufferAddresses;
    std::shared_ptr<std::vector<VkDeviceAddress>> materialBufferAddresses;
    std::shared_ptr<vk::DeviceLocalBuffer> indexBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> positionBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> materialBuffer;

    uint32_t geometryCount;
    std::shared_ptr<std::vector<std::string>> geometryGroupNames;
    std::shared_ptr<std::vector<std::string>> geometryContentNames;
    std::shared_ptr<std::vector<uint32_t>> vertexCounts;
    std::shared_ptr<std::vector<uint32_t>> indexCounts;

    Entity(std::shared_ptr<EntityBuildData> entityBuildData);
};

struct EntityBatch : public SharedObject<EntityBatch> {
    struct WaterExclusion {
        World::Coordinates coordinate;
        glm::dvec3 origin;
        uint64_t worldToken, frameToken, resourceGeneration;
        std::vector<glm::vec4> planes;
    };

    EntityBatch() = default;
    std::vector<WaterExclusion> exclusions;
    std::vector<std::shared_ptr<Entity>> entities;

    std::shared_ptr<vk::DeviceLocalBuffer> indexBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> positionBuffer;
    std::shared_ptr<vk::DeviceLocalBuffer> materialBuffer;

    EntityBatch(std::shared_ptr<EntityBuildDataBatch> entityBuildDataBatch);
};

struct EntityPost : public SharedObject<EntityPost> {
    int postRenderFlag;
    double x, y, z;

    uint32_t geometryCount;
    std::vector<std::string> geometryContentNames;
    std::vector<uint32_t> indexCounts;

    std::vector<std::shared_ptr<vk::DeviceLocalBuffer>> vertexBuffers;
    std::vector<std::shared_ptr<vk::DeviceLocalBuffer>> indexBuffers;

    EntityPost(std::shared_ptr<EntityBuildData> entityBuildData);
};

struct EntityPostBatch : public SharedObject<EntityPostBatch> {
    std::vector<std::shared_ptr<EntityPost>> entities;

    EntityPostBatch(std::shared_ptr<EntityPostBuildDataBatch> entityPostBuildDataBatch);
};

// One resident local model: shared buffers/BLAS plus the scene metadata every instance repeats.
struct RigidModelResource {
    std::shared_ptr<const mcvr::RigidGeometryContent> geometryContent;
    std::shared_ptr<RigidModelResource> geometryOwner;
    bool sharedBlas = false;
    RigidModelResource &geometryResource() {
        return sharedBlas ? geometryOwner->geometryResource() : *this;
    }
    std::shared_ptr<EntityBatch> batch;
    std::shared_ptr<EntityBuildDataBatch> build;
    uint64_t world = 0, generation = 0, used = 0;
    size_t residentBytes = 0;
    mcvr::RigidBuildLifecycle lifecycle;
    uint64_t lastRecordingSerial = 0;
    // Immutable after creation; derived once from the single converted geometry.
    std::shared_ptr<vk::BLAS> blas;
    std::vector<mcvr::ModelBlasPartition> blasPartitions;
    mcvr::hitgroups::Id groupId = 0;
    uint32_t materialFlags = 0;
    mcvr::faces::ModelRules faces{std::span<const uint32_t>{}};
    VkDeviceAddress indexAddress = 0, positionAddress = 0, materialAddress = 0;
    uint32_t vertexCount = 0, indexCount = 0;
    // One BLAS can contain the declared base/coating components left after local composition.
    // The batch owns their buffers and layer records for all in-flight placements.
    struct Geometry {
        mcvr::hitgroups::Id group;
        uint32_t flags, vertexCount, indexCount;
        VkDeviceAddress index, position, material, surfaceLayers;
        glm::vec4 colour, eyeColour;
    };
    std::vector<Geometry> geometries;
};

// Placement of a resident model. Its publication owns the model; instances borrow it.
struct RigidInstance {
    const RigidModelResource *model;
    uint64_t key;
    uint64_t history;
    glm::mat4 transform;
    double x, y, z;
    uint32_t mask;
    glm::vec4 drawColour{1.0f};
    uint64_t space = 0;
    mcvr::rigid::SurfaceParameters surface;
    int coordinates = 0;
};

struct RetainedRigidPlacements {
    uint64_t worldToken, resourceGeneration;
    size_t geometryCount = 0, multiGeometryCount = 0;
    uint64_t vertexCount = 0;
    std::vector<std::shared_ptr<RigidModelResource>> models;
    std::vector<RigidInstance> instances;
};

struct RigidInstanceBatch : public SharedObject<RigidInstanceBatch> {
    std::vector<std::shared_ptr<RigidModelResource>> models;
    std::vector<RigidInstance> instances;
    struct Page {
        size_t start, end, retainedBefore;
        std::shared_ptr<const RetainedRigidPlacements> placements;
    };
    std::vector<Page> retained;
    size_t retainedCount = 0;
    uint64_t worldToken = 0, frameToken = 0, resourceGeneration = 0;

    size_t count() const {
        return instances.size() + retainedCount;
    }

    void appendRetained(std::shared_ptr<const RetainedRigidPlacements> page) {
        const auto start = count();
        const auto size = page->instances.size();
        if (size == 0) return;
        retained.push_back({start, start + size, retainedCount, std::move(page)});
        retainedCount += size;
    }

    // Most consumers visit indices in order. The cursor also supports the initial tail
    // lookup in SceneSlots and independent ranges in the CPU preparation workers.
    const RigidInstance &at(size_t index, size_t &page) const {
        if (retained.empty() || index < retained.front().start) return instances[index];
        if (index >= retained.back().end) return instances[index - retainedCount];
        if (index >= retained[page].end && page + 1 < retained.size() && index < retained[page + 1].end) {
            ++page;
        } else if (index >= retained[page].end || (page && index < retained[page - 1].end)) {
            // Worker ranges can start far into the sequence. Find the first page
            // ending after the index, including when the index is in the preceding gap.
            page = static_cast<size_t>(std::partition_point(retained.begin(), retained.end(),
                                                            [index](const Page &entry) { return entry.end <= index; }) -
                                       retained.begin());
        }
        const auto &entry = retained[page];
        return index < entry.start ? instances[index - entry.retainedBefore] :
                                     entry.placements->instances[index - entry.start];
    }

    void clearPlacements() {
        instances.clear();
        retained.clear();
        retainedCount = 0;
    }
};

struct EntityFrameInputs {
    RigidInstanceBatch &rigidInputsForWrite();

    std::vector<std::shared_ptr<struct ComputedSurfaceDispatch>> surfaceFields_;
    std::shared_ptr<RigidInstanceBatch> rigidInputs_ = RigidInstanceBatch::create();
    std::shared_ptr<const RigidInstanceBatch> rigidBatch_;
    std::shared_ptr<EntityBatch> entityBatch_;
    std::shared_ptr<EntityPostBatch> entityPostBatch_;
    std::shared_ptr<EntityBuildDataBatch> entityBuildDataBatch_;
    std::shared_ptr<EntityPostBuildDataBatch> entityPostBuildDataBatch_;

    std::shared_ptr<vk::BLASBatchBuilder> blasBatchBuilder_;
    std::shared_ptr<EntityBuildDataBatch> cloudBuildData_;
    std::shared_ptr<vk::BLASBatchBuilder> cloudBlasBuilder_;
    std::vector<std::shared_ptr<Entity>> queuedClouds_;
    uint64_t cloudRevision_ = 0;
    size_t cloudCaptureStart_ = 0;
    bool cloudCapturing_ = false, cloudBuildRecorded_ = false;

    struct StageCheckpoint {
        uint64_t token;
        size_t entityCount;
        size_t postCount;
        size_t surfaceCount;
    };
    uint64_t activeWorldToken_ = 0;
    uint64_t activeFrameToken_ = 0;
    uint64_t activeResourceGeneration_ = 0;
    size_t frameEntityCheckpoint_ = 0;
    size_t framePostCheckpoint_ = 0;
    bool worldMeshFrameOpen_ = false;
    std::vector<StageCheckpoint> worldMeshStages_;
    size_t residentModels = 0, residentBytes = 0;
    // Models refused by the long-lived cache still share one preparation within this input frame.
    std::unordered_map<uint64_t, std::shared_ptr<RigidModelResource>> transientRigidModels_;
};

class Entities : public SharedObject<Entities> {
    friend World;

  public:
    mcvr::CpuPreparationBatch *cpuPreparation() const {
        return cpuPreparation_.get();
    }

    uint64_t surfaceProgram(uint64_t generation, std::span<const uint32_t> spirv);
    uint64_t surfaceData(uint64_t generation, const void *data, size_t bytes);
    void releaseSurface(uint64_t generation, uint64_t handle);
    bool queueSurface(uint64_t world,
                      uint64_t frame,
                      uint64_t generation,
                      uint64_t stage,
                      int stageKind,
                      uint64_t program,
                      uint64_t source,
                      uint64_t contacts,
                      const void *parameters,
                      size_t bytes,
                      int noise,
                      int field,
                      uint32_t work,
                      uint32_t vertices,
                      uint32_t indices,
                      int identity,
                      double x,
                      double y,
                      double z);
    Entities(std::shared_ptr<Framework> framework);

    void resetFrame();
    void sealFrameInputs();
    void releaseRigidGeometry(uint64_t identity);
    void queueBuild(EntitiesBuildTask task);
    void queueRigidModels(const mcvr::rigid::SubmissionRecord *records,
                          size_t count,
                          const char *const *groups,
                          size_t groupCount,
                          std::span<const mcvr::rigid::ModelBinding> bindings = {});
    std::vector<uint64_t> updateRigidInstances(mcvr::rigid::SubmissionRows records,
                                               const char *const *groups,
                                               size_t groupCount,
                                               std::span<const mcvr::rigid::ModelBinding> bindings,
                                               std::span<const uint64_t> selected,
                                               std::span<const uint64_t> removed);
    // Replaces one retained selection group; an empty span ends it. Valid outside a scene frame.
    void retainRigidSelection(uint64_t group, std::span<const uint64_t> ids);
    void clearRetainedRigidSelections();
    // Selects every retained member that still has an accepted version into the open frame.
    size_t selectRetainedRigidInstances();
    std::shared_ptr<const RigidInstanceBatch> rigidInstanceBatch();
    void recordRigidModels(const std::shared_ptr<vk::CommandBuffer> &commands);
    void commitRigidModels();
    bool beginCachedCloud(uint64_t revision, double x, double y, double z);
    void endCachedCloud(bool success);
    void recordCachedCloudBuild(const std::shared_ptr<vk::CommandBuffer> &commands);
    void recordGpuConversion(const std::shared_ptr<vk::CommandBuffer> &commands);
    void commitCachedCloudBuild();
    int beginWorldMeshFrame(uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration);
    int beginWorldMeshStage(
        uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration, uint64_t stageToken, int stage);
    int queueWorldMesh(const WorldMeshBuildTask &task);
    int pollWorldMeshAudit(uint64_t auditId, bool consumeTerminal);
    void endWorldMeshStage(
        uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration, uint64_t stageToken, bool commit);
    void endWorldMeshFrame(uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration, bool commit);
    void invalidateWorldMeshGeneration(uint64_t resourceGeneration);
    bool acceptsWorldMeshGeneration(uint64_t worldToken, uint64_t frameToken, uint64_t resourceGeneration) const;
    void build();
    void close();
    // GPU idle, client left its world: drop the rigid-model and cloud caches and this frame's batches,
    // which world frames would otherwise refresh.
    void releaseScene();
    std::shared_ptr<EntityBatch> entityBatch();
    std::shared_ptr<EntityPostBatch> entityPostBatch();
    std::shared_ptr<vk::BLASBatchBuilder> blasBatchBuilder();

  private:
    std::unordered_map<uint64_t, std::shared_ptr<struct ComputedSurfaceResource>> surfaces_;
    uint64_t surfaceGeneration_ = 0;
    std::unique_ptr<mcvr::CpuPreparationBatch> cpuPreparation_;
    std::shared_ptr<RigidModelResource> residentRigidModel(const mcvr::rigid::SubmissionRecord &record,
                                                           const char *const *groups,
                                                           std::span<const mcvr::rigid::ModelBinding> bindings);
    std::unordered_map<uint64_t, std::shared_ptr<RigidModelResource>> rigidModels_;
    std::unordered_multimap<uint64_t, std::weak_ptr<RigidModelResource>> rigidGeometries_;
    size_t rigidModelBytes_ = 0;
    struct ResidentInstance {
        std::shared_ptr<RigidModelResource> resource;
        RigidInstance placement;
    };
    mcvr::scene::PersistentInstanceEngine<ResidentInstance> persistentInstances_;
    mcvr::scene::ResourcePins<const RigidModelResource *> persistentModelPins_{64u * 1024 * 1024};
    std::vector<const ResidentInstance *> rigidSelectionScratch_;
    mcvr::scene::RetainedSelections<ResidentInstance, std::shared_ptr<const RetainedRigidPlacements>>
        retainedSelections_;
    std::optional<ResidentInstance> removePersistentInstance(uint64_t id);
    EntityFrameInputs legacyFrame_;
    EntityFrameInputs &frameInputs();
    const EntityFrameInputs &frameInputs() const;
    std::shared_ptr<vk::ComputePipeline> conversionPipeline_;
    mcvr::SubmittedGeometryCache<EntityBatch> cloudCache_;
    std::mutex cloudMutex_, auditMutex_;
    uint64_t lastProducerFrameToken_ = 0;
    void setWorldMeshAuditState(uint64_t id, WorldMeshAuditState state);
    std::unordered_map<uint64_t, WorldMeshAuditState> worldMeshAuditStates_;
};
