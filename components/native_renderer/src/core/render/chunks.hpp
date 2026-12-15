#pragma once

#include "common/shared.hpp"
namespace mcvr::medium {
class Mesh;
}
namespace mcvr {
struct ChunkBufferArenas;
}
namespace vk {
class StagingLease;
}
#include "common/singleton.hpp"
#include "core/all_extern.hpp"
#include "core/vulkan/all_core_vulkan.hpp"

#include "core/vulkan/buffer_arena.hpp"
#include "core/render/emission.hpp"
#include "core/render/chunk_scene_metadata.hpp"
#include "core/render/scene_resource_version.hpp"
#include "core/render/section_handoff_state.hpp"
#include "core/render/static_chunk_scene.hpp"
#include "core/render/external_chunk_handle.hpp"
#include "core/render/world.hpp"
#include "core/render/chunk_build_worker.hpp"
#include "core/render/chunk_build_submission.hpp"
#include "core/render/chunk_scheduling.hpp"
#include "core/world_pipeline/section_admission.hpp"

#include <chrono>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <list>
#include <map>
#include <optional>
#include <mutex>
#include <queue>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <thread>

class Framework;
class FrameworkContext;
class FrameResourceRetainer;

struct ChunkPackedData {
    int32_t x;
    int32_t y;
    int32_t z;
    uint32_t geometryCount;
    uint32_t lightCount = 0;
    VkDeviceAddress lightBufferAddress = 0;
    bool operator==(const ChunkPackedData &) const = default;
};
static_assert(sizeof(ChunkPackedData) == 32);

struct ChunkBuildTask {
    int x = 0, y = 0, z = 0;
    int64_t id;
    int64_t generation = -1;
    int geometryCount;
    int *geometryTypes;
    const char **geometryGroupNames;
    int *geometryMaterialFlags;
    int *geometryTextures;
    int *vertexFormats;
    int *vertexCounts;
    vk::VertexFormat::PBRVertex **vertices;
    int priority = 0;
    bool collectEmission = true;
};

struct ChunkBuildData : public SharedObject<ChunkBuildData> {
    int64_t id;
    uint32_t slotGeneration = 0;
    mcvr::scene::Completion completion = mcvr::scene::Completion::pending;
    int priority = 0;
    std::chrono::steady_clock::time_point queuedAt = std::chrono::steady_clock::now();
    std::optional<glm::dvec3> schedulingPosition;
    glm::dvec3 schedulingHalfExtents{8};
    uint64_t schedulingSource = 0;
    int x, y, z;
    int64_t version;
    bool collectChunkEmission = false;
    uint32_t allVertexCount;
    uint32_t allIndexCount;
    uint32_t geometryCount;
    std::vector<World::GeometryTypes> geometryTypes;
    std::vector<std::string> geometryGroupNames;
    std::vector<uint32_t> geometryMaterialFlags;
    std::shared_ptr<const mcvr::medium::Mesh> mediumMesh;
    std::vector<std::vector<vk::VertexFormat::PBRVertex>> vertices;
    std::vector<std::vector<uint32_t>> indices;
    std::vector<VkDeviceAddress> indexBufferAddresses;
    std::vector<VkDeviceAddress> positionBufferAddresses;
    std::vector<VkDeviceAddress> materialBufferAddresses;
    vk::DeviceBufferArena::Slice indexBuffer;
    vk::DeviceBufferArena::Slice positionBuffer;
    vk::DeviceBufferArena::Slice materialBuffer;
    std::shared_ptr<vk::BLAS> blas;
    std::vector<mcvr::ChunkBlasPartition> blasPartitions;
    std::vector<LightInfo> lightInfos;
    std::vector<std::vector<uint32_t>> topologyVertexFlags;
    std::shared_ptr<vk::DeviceLocalBuffer> lightBuffer;
    uint32_t lightCount = 0;

    ChunkBuildData(int64_t id,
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
                   std::vector<std::vector<uint32_t>> &&indices);

    void buildLightInfos(const Emission &emission);
    uint64_t inputBytes() const {
        return uint64_t(allVertexCount) * sizeof(vk::VertexFormat::PBRVertex) +
               uint64_t(allIndexCount) * sizeof(uint32_t) + uint64_t(lightInfos.size()) * sizeof(LightInfo);
    }
    void buildLightBuffer(const std::shared_ptr<vk::VMA> &vma,
                          const std::shared_ptr<vk::Device> &device,
                          bool persistStaging = true);
};

struct Chunk1;

struct ChunkBuildDataBatch : public SharedObject<ChunkBuildDataBatch> {
    struct GeometryUpload {
        std::shared_ptr<vk::DeviceLocalBuffer> buffer;
        VkDeviceSize stagingOffset = 0, bytes = 0, destinationOffset = 0;
    };

    std::vector<std::shared_ptr<ChunkBuildData>> batchData;
    // Transient upload source shared by the batch. The destinations are each chunk's own
    // geometry buffers, so a published chunk never keeps another chunk's memory alive.
    std::shared_ptr<vk::StagingLease> geometryStaging;
    std::vector<GeometryUpload> geometryUploads;
    std::shared_ptr<vk::BLASBatchBuilder> blasBatchBuilder;
    std::unique_ptr<vk::BLASCompactionQueries> compactionQueries;
    std::vector<std::shared_ptr<vk::BLAS>> compactionSources;
    std::chrono::steady_clock::time_point submittedAt{};
    uint64_t completionValue = 0;
    uint64_t profileBatchId = 0;
    uint64_t reservedInputBytes = 0;
    int64_t reservedGpuNs = 0;
    std::vector<uint64_t> compactionSizes;
    size_t compactionCursor = 0;
    uint32_t compactionUnits = 0;
    bool profileCollected = false;
    bool interactive = false;

    ChunkBuildDataBatch(std::vector<std::shared_ptr<ChunkBuildData>> &&batchData);
    ChunkBuildDataBatch(uint32_t maxBatchSize,
                        mcvr::chunkInput::Queue &queuedIndex,
                        std::vector<std::shared_ptr<Chunk1>> &chunks,
                        std::vector<std::shared_ptr<ChunkBuildData>> &chunkBuildDatas,
                        glm::dvec3 cameraPos,
                        uint64_t inFlightBytes,
                        uint64_t admissionSequence,
                        uint64_t byteBudget,
                        uint64_t &sourceCursor,
                        std::vector<mcvr::chunkScheduling::QueuedSection> *selectionScratch);
    void build(bool compact, mcvr::ChunkBufferArenas *arenas);
};

class ChunkBuildScheduler : public SharedObject<ChunkBuildScheduler> {
  public:
    ChunkBuildScheduler(mcvr::chunkInput::Queue &queuedIndex,
                        std::vector<std::shared_ptr<Chunk1>> &chunks,
                        std::vector<std::shared_ptr<ChunkBuildData>> &chunkBuildDatas,
                        std::recursive_mutex &mutex,
                        std::vector<ChunkPackedData> &chunkPackedData,
                        uint64_t &chunkPackedRevision,
                        mcvr::ExternalChunkHandleTable &externalHandles,
                        uint32_t chunkBuildingBatchSize,
                        uint32_t chunkBuildingTotalBatches);
    ~ChunkBuildScheduler();
    // Never join while holding the chunk publication mutex.
    void stopWorker();
    void notifyWork();
    // The caller drains GPU submissions while this scope prevents any new worker step.
    mcvr::ChunkBuildWorker::Pause pauseWorker();

    void tryCheckBatchesFinish(FrameworkContext *context = nullptr);
    void waitAllBatchesFinish();
    void tryScheduleBatches(uint32_t maxBatchSize, uint64_t recordingFrame = 0);
    void finishFrame(uint64_t frame);

    uint32_t chunkBuildingBatchSize();
    uint32_t chunkBuildingTotalBatches();
    size_t pendingBuildCount() const;
    size_t activeBatchCount() const;
    std::pair<uint64_t, uint64_t> pendingInput() const;

    // Diagnostics only: builds waiting for admission and submitted batches not yet completed.
    struct Census {
        size_t queued = 0, batches = 0, chunks = 0;
        uint64_t bytes = 0; // device-local geometry and BLAS storage of in-flight batches
    };
    Census census() const;
    void collectInFlightBuffers(std::set<std::weak_ptr<vk::DeviceLocalBuffer>,
                                         std::owner_less<std::weak_ptr<vk::DeviceLocalBuffer>>> &buffers) const;

  private:
    struct BuildTimestamps;
    void scheduleBatches(uint32_t maxBatchSize);
    void pollBatches(bool wait, bool allowCompaction = true);
    VkResult compactBatch(ChunkBuildDataBatch &batch,
                          const std::shared_ptr<vk::CommandBuffer> &commands,
                          const std::shared_ptr<vk::Fence> &fence,
                          uint32_t maximum);
    void publishCompleted(FrameworkContext *context = nullptr, bool drainAll = true);
    mcvr::chunkInput::Queue &queuedIndex_;
    std::vector<std::shared_ptr<Chunk1>> &chunks_;
    std::vector<std::shared_ptr<ChunkBuildData>> &chunkBuildDatas_;
    std::recursive_mutex &mutex_;
    std::vector<ChunkPackedData> &chunkPackedData_;
    uint64_t &chunkPackedRevision_;
    mcvr::ExternalChunkHandleTable &externalHandles_;

    std::queue<std::shared_ptr<vk::Fence>> freeFences_;
    std::queue<std::shared_ptr<vk::CommandBuffer>> freeCommandBuffers_;
    std::list<std::shared_ptr<vk::Fence>> buildingFences_;
    std::list<std::shared_ptr<vk::CommandBuffer>> buildingCommandBuffers_;
    std::list<std::shared_ptr<ChunkBuildDataBatch>> buildingBatches_;
    std::unique_ptr<mcvr::ChunkBufferArenas> bufferArenas_;
    std::unique_ptr<BuildTimestamps> buildTimestamps_;
    struct Completed {
        std::shared_ptr<ChunkBuildDataBatch> batch;
    };
    // Publication only consumes completed owners. It must not wait for the
    // worker to allocate or record a compaction under the pipeline lock.
    mutable std::mutex completedMutex_;
    std::vector<Completed> completed_;
    std::shared_ptr<vk::CommandPool> commandPool_;
    mutable std::mutex pipelineMutex_;
    mcvr::ChunkBuildWorker worker_;
    glm::dvec3 camera_{}; // Updated under mutex_; background selection never reads the mutable world.
    std::atomic<uint64_t> selectedCount_{0}, selectedBytes_{0};
    std::atomic<uint32_t> preparingBatches_{0};
    bool useSecondaryQueue_ = false;
    uint64_t admissionSequence_ = 0;
    uint64_t sourceCursor_ = UINT64_MAX;
    std::vector<mcvr::chunkScheduling::QueuedSection> selectionScratch_;
    mcvr::chunkScheduling::UploadPacer uploadPacer_{mcvr::chunkScheduling::Clock::now()};
    bool gpuBudgetEnabled_ = false;
    std::atomic<uint64_t> gpuBudgetFrame_{0};
    mcvr::chunkScheduling::FrameGpuBudget gpuBudget_;

    uint32_t chunkBuildingBatchSize_;
    uint32_t chunkBuildingTotalBatches_;
};

struct ChunkRenderData : public SharedObject<ChunkRenderData> {
    int x, y, z;
    std::shared_ptr<vk::BLAS> blas;
    std::shared_ptr<std::vector<VkDeviceAddress>> indexBufferAddresses;
    std::shared_ptr<std::vector<VkDeviceAddress>> positionBufferAddresses;
    std::shared_ptr<std::vector<VkDeviceAddress>> materialBufferAddresses;
    vk::DeviceBufferArena::Slice indexBuffer;
    vk::DeviceBufferArena::Slice positionBuffer;
    vk::DeviceBufferArena::Slice materialBuffer;
    std::shared_ptr<std::vector<LightInfo>> lightInfos;
    std::shared_ptr<vk::DeviceLocalBuffer> lightBuffer;
    uint32_t lightCount = 0;
    uint32_t geometryCount;
    std::shared_ptr<std::vector<std::string>> geometryGroupNames;
    std::shared_ptr<std::vector<uint32_t>> geometryMaterialFlags;
    std::shared_ptr<const mcvr::medium::Mesh> mediumMesh;
    std::vector<mcvr::ChunkBlasPartition> blasPartitions;
};

struct Chunk1 : public SharedObject<Chunk1> {
    bool publicationHeld = false;
    bool releaseAfterHandoff = false;
    int64_t settledVersion = -1;
    std::optional<int64_t> heldEmpty;
    std::shared_ptr<ChunkBuildData> heldBuild;
    std::optional<mcvr::scene::SpacePose> retiredSpace;
    uint64_t space = 0;
    constexpr static float T_HALF = 200; // ms
    constexpr static float T_WEIGHT = 1.0;

    constexpr static float D_HALF = 128; // blocks
    constexpr static float D_SENSITIVITY = 1.35;
    constexpr static float D_PRIORITY_FLOOR = 0.4;
    constexpr static float D_WEIGHT = 1.1;

    int x, y, z;
    int64_t latestVersion = 0;
    int64_t desiredVersion = -1;
    mcvr::world::SectionRelocation relocation;
    std::chrono::steady_clock::time_point lastUpdate;

    std::shared_ptr<vk::BLAS> blas;
    std::vector<mcvr::ChunkBlasPartition> blasPartitions;
    int64_t blasVersion = -1;
    int64_t lastTracedVersion = -2;
    bool lastTracedPresent = false;
    std::shared_ptr<std::vector<VkDeviceAddress>> indexBufferAddresses;
    std::shared_ptr<std::vector<VkDeviceAddress>> positionBufferAddresses;
    std::shared_ptr<std::vector<VkDeviceAddress>> materialBufferAddresses;
    vk::DeviceBufferArena::Slice indexBuffer;
    vk::DeviceBufferArena::Slice positionBuffer;
    vk::DeviceBufferArena::Slice materialBuffer;
    std::shared_ptr<std::vector<LightInfo>> lightInfos;
    std::shared_ptr<vk::DeviceLocalBuffer> lightBuffer;
    uint32_t lightCount = 0;
    uint32_t geometryCount;
    std::shared_ptr<std::vector<std::string>> geometryGroupNames;
    std::shared_ptr<std::vector<uint32_t>> geometryMaterialFlags;
    std::shared_ptr<const mcvr::medium::Mesh> mediumMesh;
    bool hasCustomTransform = false;
    glm::dmat4 customTransform = glm::dmat4(1.0);

    mcvr::ChunkSceneCache sceneMetadataCache;
    std::shared_ptr<mcvr::ChunkScenePublications> scenePublications;
    uint32_t sceneSlot = 0;
    std::shared_ptr<mcvr::ChunkSceneMetadata> sceneMetadata();

    float buildFactor(std::chrono::steady_clock::time_point currentTime, glm::vec3 cameraPos, glm::vec3 chunkPos);

    bool enqueue(std::shared_ptr<ChunkBuildData> chunkBuildData);
    void markDirty(int64_t generation);
    void settleEmpty(int64_t generation);
    void invalidate(int64_t generation = -1);
    void clearPublication();
    void retainResources(FrameResourceRetainer &frr);
    void releaseEmissionResources(FrameResourceRetainer &frr);
    std::shared_ptr<ChunkRenderData> tryGetValid();
};

class Chunks : public SharedObject<Chunks> {
    friend World;

  public:
    Chunks(std::shared_ptr<Framework> framework);

    void reset(uint32_t numChunks, uint32_t sizeX, uint32_t sizeY, uint32_t sizeZ, int32_t bottomSectionCoord);
    void resetScheduler();
    void markChunkDirty(int64_t handle, int64_t generation);
    void invalidateChunk(int64_t handle, int64_t generation = -1);
    bool settleUnpublishedPrimary(int64_t handle, int64_t generation, std::optional<glm::ivec3> origin = std::nullopt);
    bool stagePrimaryRelocation(FrameworkContext &frame, int64_t handle, int64_t generation, glm::ivec3 origin);
    void relocateChunk(int64_t handle, int x, int y, int z, int64_t generation = -1);
    void queueChunkBuild(ChunkBuildTask task);
    int64_t allocateExternalChunk();
    void bindExternalChunkSpace(int64_t id, uint64_t space, const glm::dmat4 &local);
    void releaseExternalChunk(int64_t id);
    void setCollectChunkEmission(bool collect);

    bool isChunkReady(int64_t id);
    uint64_t beginHandoff();
    void holdHandoff(uint64_t handoff, int64_t section);
    bool holdChangedHandoff(uint64_t handoff, int64_t section, int64_t removalVersion);
    void sealHandoff(uint64_t handoff);
    void joinHandoff(uint64_t handoff, uint64_t other);
    // A disengaged result means there is an actual publication to order.
    std::optional<bool> commitHandoffWithoutPublication(uint64_t handoff);
    bool commitHandoff(uint64_t handoff);
    std::string handoffStatus(uint64_t handoff);
    void retireHeldSpace(uint64_t space, const mcvr::scene::SpacePose &pose);
    void closeHandoff(uint64_t handoff);
    bool closeHandoffWithoutPublication(uint64_t handoff);
    uint32_t countReadyPrimaryChunks();
    std::string performanceSnapshot();
    std::pair<uint64_t, uint64_t> buildBacklog();
    bool canSkipBuildAdmission();

    void close();
    // GPU idle, client left its world: drop every slot, queued build and in-flight batch until the
    // next world initializes its section grid. Unlike close(), the renderer keeps running.
    void releaseScene();

    std::recursive_mutex &mutex();
    std::vector<std::shared_ptr<Chunk1>> &chunks();
    std::shared_ptr<ChunkBuildScheduler> chunkBuildScheduler();
    // Diagnostics only (RADIANCE_CHUNK_CENSUS=1): tracked chunk buffers alive although neither their
    // slot nor an in-flight batch references them. Empty when disabled.
    std::string orphanCensus();
    std::shared_ptr<vk::DeviceLocalBuffer> chunkPackedData();
    // Caller holds mutex() while recording the matching geometry publication.
    // Borrowed from this publication until the caller releases the chunk lock.
    std::span<const ChunkPackedData> recordChunkLights(uint32_t frameIndex,
                                                       const std::shared_ptr<vk::CommandBuffer> &commands);
    glm::ivec4 chunkGridInfo();
    void setChunkStorageSectionPos(glm::ivec3 sectionPos);
    glm::ivec4 chunkStorageSectionPos();
    uint32_t primaryChunkCount() const {
        return primaryChunkCount_;
    }
    // Caller holds mutex(); the immutable value is safe to retain for in-flight frames.
    const std::shared_ptr<const mcvr::StaticChunkScene> &staticScene();
    uint64_t staticSceneBuilds() const {
        return staticSceneCache_.builds();
    }
    uint64_t staticScenePageBuilds() const {
        return staticSceneCache_.pageBuilds();
    }

  private:
    using Handoff = mcvr::scene::SectionHandoffState<Chunk1>;
    uint64_t nextHandoff_ = 0;
    std::map<uint64_t, std::shared_ptr<Handoff>> handoffs_;
    std::map<int64_t, std::weak_ptr<Handoff>> heldSections_;
    void finishHandoff(const std::shared_ptr<Handoff> &handoff);
    void releaseHandoffSection(int64_t handle, const std::shared_ptr<Chunk1> &chunk, bool discard);
    void
    publishPrimaryRelocation(uint32_t slot, const std::weak_ptr<Chunk1> &owner, int64_t generation, glm::ivec3 origin);
    void allocateChunkPackedDataBuffers();
    void releaseEmissionResources();

    std::recursive_mutex mutex_;
    std::vector<std::shared_ptr<Chunk1>> chunks_;
    std::shared_ptr<mcvr::ChunkScenePublications> scenePublications_;
    mcvr::StaticChunkSceneCache staticSceneCache_;
    std::vector<ChunkPackedData> chunkPackedData_;
    uint64_t chunkPackedRevision_ = 1;
    std::vector<uint64_t> uploadedChunkPackedRevisions_;
    std::vector<std::shared_ptr<vk::DeviceLocalBuffer>> chunkPackedDataBuffers_;
    std::vector<std::shared_ptr<ChunkBuildData>> chunkBuildDatas_;
    mcvr::chunkInput::Queue queuedIndex_;
    mcvr::chunkInput::Queue relocatingInputs_;
    std::shared_ptr<ChunkBuildScheduler> chunkBuildScheduler_;
    std::atomic<std::shared_ptr<Emission>> sectionEmission_;

    int32_t sizeX_ = 0;
    int32_t sizeY_ = 0;
    int32_t sizeZ_ = 0;
    int32_t bottomSectionCoord_ = 0;
    glm::ivec3 chunkStorageSectionPos_ = glm::ivec3(0);
    uint32_t primaryChunkCount_ = 0;
    mcvr::ExternalChunkHandleTable externalHandles_;
};
