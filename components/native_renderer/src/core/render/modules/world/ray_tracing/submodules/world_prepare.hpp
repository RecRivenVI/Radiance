#pragma once

#include "common/shared.hpp"
#include "common/singleton.hpp"
#include "core/all_extern.hpp"
#include "core/vulkan/all_core_vulkan.hpp"
#include "core/render/rigid_instances.hpp"
#include "core/render/path_tracing_scene.hpp"
#include "core/render/scene_table.hpp"
#include "core/render/scene_slots.hpp"
#include "core/render/scene_history_upload.hpp"
#include "core/render/rigid_scene_columns.hpp"
#include "core/render/lod_layout.hpp"
#include "core/render/chunk_scene_metadata.hpp"
#include "core/render/partitioned_scene_layout.hpp"
namespace mcvr::medium {
template <class Buffer>
class ContactPublication;
using Publication = ContactPublication<vk::DeviceLocalBuffer>;
} // namespace mcvr::medium

#include <map>
#include <mutex>
#include <optional>
#include <queue>
#include <unordered_map>

namespace mcvr {
struct StaticChunkScene;
struct LodFrameTables;
struct ChunkSceneMetadata;
} // namespace mcvr

class Framework;
class FrameworkContext;
struct Entity;
struct Chunk1;
struct ChunkRenderData;
struct RigidInstanceBatch;

struct WorldPrepareContext;

class WorldPrepare : public SharedObject<WorldPrepare> {
    friend WorldPrepareContext;

  public:
    WorldPrepare();
    ~WorldPrepare();

    void init(std::shared_ptr<Framework> framework);

    void build();
    WorldPrepareContext &recording(uint32_t slot);
    // GPU idle, client left its world: drop the last frames' TLAS, scene buffers and history, which
    // hold every chunk, entity and Flywheel BLAS of those frames until the next world frame.
    void releaseScene();

  private:
    using EntityRenderDataBatch = std::map<uint64_t, std::pair<std::shared_ptr<Entity>, VkTransformMatrixKHR>>;
    using ChunkTransformBatch = std::map<std::shared_ptr<Chunk1>, glm::dmat4, std::owner_less<std::shared_ptr<Chunk1>>>;

    std::weak_ptr<Framework> framework_;

    std::map<uint32_t, std::queue<EntityRenderDataBatch>> previousEntityRenderDataBatches_;
    EntityRenderDataBatch emptyEntityRenderDataBatch_;
    std::recursive_mutex entityRenderDataBatchesMtx_;

    std::map<uint32_t, std::queue<ChunkTransformBatch>> previousChunkTransformBatches_;
    ChunkTransformBatch emptyChunkTransformBatch_;
    std::recursive_mutex chunkTransformBatchesMtx_;

    using SceneInstanceKey = std::pair<uint64_t, uint64_t>;
    std::map<uint32_t, std::map<SceneInstanceKey, glm::mat4>> previousInstanceTransforms_;
    std::recursive_mutex instanceTransformMtx_;

    // Rigid persistent-model history per view. Each frame retains the instance batch whose model
    // buffers its recorded previous-geometry addresses point into.
    struct RigidHistoryState {
        mcvr::rigid::HistoryFrame frame;
        std::shared_ptr<const RigidInstanceBatch> owner;
    };
    std::map<uint32_t, std::queue<std::shared_ptr<RigidHistoryState>>> previousRigidHistory_;
    std::map<uint32_t, mcvr::PartitionedSceneLayout> partitionLayouts_;
    std::map<uint32_t, mcvr::SceneSlots> rigidSlots_;
    std::map<uint32_t, mcvr::RigidSceneColumns> rigidColumns_;
    std::map<uint32_t, std::map<std::pair<uint64_t, uint64_t>, mcvr::lod::HistoryEntry>> previousLodHistory_;

    std::map<uint32_t, std::unique_ptr<mcvr::medium::Publication>> mediumContacts_;
    std::shared_ptr<vk::ComputePipeline> historyUploadPipeline_;
    std::shared_ptr<vk::DescriptorTable> staticAssemblyLayout_;
    std::shared_ptr<vk::ComputePipeline> staticAssemblyPipeline_;
    std::vector<std::shared_ptr<WorldPrepareContext>> contexts_;
};

struct WorldPrepareContext : public mcvr::PathTracingScene, public SharedObject<WorldPrepareContext> {
    std::weak_ptr<FrameworkContext> frameworkContext;
    std::weak_ptr<WorldPrepare> worldPrepare;

    std::shared_ptr<vk::TLASBuilder> tlasBuilder;
    uint64_t tlasRecordedFrame = 0;
    std::weak_ptr<const mcvr::PathTracingScene> lastPublishedScene;
    std::weak_ptr<const mcvr::StaticChunkScene> assembledStaticScene;
    std::optional<glm::dvec3> staticAssemblyCamera;
    glm::uvec2 staticAssemblyBase{};
    std::weak_ptr<const mcvr::StaticChunkScene> staticAssemblyPageSource;
    std::shared_ptr<vk::HostVisibleBuffer> staticAssemblyPages;

    // Interned hit-group ids, one per instance record plus one per geometry.
    std::vector<mcvr::hitgroups::Id> hitGroups;
    std::vector<uint32_t> capturedGroupOffsets;
    std::vector<uint32_t> capturedCustomIndices;
    glm::uvec2 capturedStaticInstances{};
    glm::dvec3 recordingCamera{}, referenceOrigin{};
    mcvr::PartitionedSceneLayout partitionLayout;
    struct PartitionDirectory {
        std::shared_ptr<const mcvr::SceneTable::Directory> fixed, rigid, combined;
        size_t capacity = 0, fixedBytes = 0;
    };
    std::array<PartitionDirectory, 8> partitionDirectories;
    std::shared_ptr<const mcvr::StaticChunkScene> staticInstanceSource;
    mcvr::RigidSceneColumn<uint32_t, 64> staticInstanceOffsets;
    mcvr::RigidSceneColumn<glm::uvec2, 64> staticInstanceKeys;
    std::optional<glm::uvec2> staticSampleBase;
    uint32_t staticSampleGeometries = 0;
    std::shared_ptr<const std::vector<glm::mat4>> staticIdentityHistory;
    std::shared_ptr<const mcvr::SceneTable::Directory> staticIdentityDirectory;
    void prepareStaticInstanceColumns(const std::shared_ptr<const mcvr::StaticChunkScene> &scene,
                                      std::optional<glm::uvec2> sampleBase);
    std::shared_ptr<const mcvr::SceneTable::Directory>
    partitionDirectory(size_t column,
                       size_t stride,
                       const std::shared_ptr<const mcvr::SceneTable::Directory> &fixed,
                       const std::shared_ptr<const mcvr::SceneTable::Directory> &rigid,
                       size_t reservedRows);
    struct ChunkFrameItem {
        std::shared_ptr<Chunk1> identity;
        std::shared_ptr<mcvr::ChunkSceneMetadata> metadata;
        std::shared_ptr<ChunkRenderData> reference;
        std::shared_ptr<vk::BLAS> blas;
        std::vector<mcvr::ChunkBlasPartition> blasPartitions;
        uint32_t geometryCount;
        bool custom, external;
        glm::dmat4 objectToWorld;
        uint64_t contactSpace;
        glm::dmat4 objectToSpace;
        glm::vec4 colourPlane{}, colourTarget{};
    };
    std::vector<ChunkFrameItem> chunkFrameScratch;
    struct RigidPose {
        VkTransformMatrixKHR transform;
        glm::mat4 previous;
        bool indexHistory, positionHistory;
    };
    std::vector<RigidPose> rigidPoseScratch;
    std::vector<mcvr::SceneSlots::SelectionPage> rigidSelectionPageScratch;

    // Recording-context scratch only. SceneTableCache copies dynamic content before returning;
    // submitted GPU versions never borrow these vectors.
    struct MetadataScratch {
        std::vector<uint32_t> offsets;
        std::vector<uint64_t> indices, positions, materials, lastIndices, lastPositions;
        std::vector<glm::mat4> transforms;
        std::vector<vk::VertexFormat::InstanceAppearance> appearances;
        std::vector<glm::vec4> water;

        void clear() {
            offsets.clear();
            indices.clear();
            positions.clear();
            materials.clear();
            lastIndices.clear();
            lastPositions.clear();
            transforms.clear();
            appearances.clear();
            water.assign(1, glm::vec4(0));
        }
        size_t capacityBytes() const {
            return offsets.capacity() * sizeof(uint32_t) +
                   (indices.capacity() + positions.capacity() + materials.capacity() + lastIndices.capacity() +
                    lastPositions.capacity()) *
                       sizeof(uint64_t) +
                   transforms.capacity() * sizeof(glm::mat4) +
                   appearances.capacity() * sizeof(vk::VertexFormat::InstanceAppearance) +
                   water.capacity() * sizeof(glm::vec4);
        }
    } metadataScratch;

    std::array<mcvr::SceneTableCache<vk::DeviceLocalBuffer>, 10> metadataTables;
    std::array<size_t, 10> metadataCapacity{};
    uint64_t metadataProfileEpoch = 0;
    uint64_t metadataRecordedFrame = 0;
    std::array<std::vector<uint8_t>, 10> observedMetadata;
    mcvr::SceneHistoryUpload historyUpload;
    std::shared_ptr<vk::HostVisibleBuffer> packedHistory;
    std::shared_ptr<vk::DescriptorTable> historyUploadTable;

    WorldPrepareContext(std::shared_ptr<FrameworkContext> frameworkContext, std::shared_ptr<WorldPrepare> worldprepare);

    bool uploadHistory(std::span<const glm::mat4> matrices,
                       bool completedExclusiveSlot,
                       VkBufferUsageFlags usage,
                       glm::uvec2 staticHistory,
                       glm::uvec2 sourceStaticHistory);

    void assembleStaticInstances(const std::shared_ptr<const mcvr::StaticChunkScene> &scene,
                                 uint32_t instanceBase,
                                 uint32_t groupBase,
                                 glm::dvec3 camera,
                                 const std::shared_ptr<vk::DeviceLocalBuffer> &instances);

    void uploadBuffer(std::vector<uint32_t> &blasOffsets,
                      std::vector<uint64_t> &indexBufferAddrs,
                      std::vector<uint64_t> &positionBufferAddrs,
                      std::vector<uint64_t> &materialBufferAddrs,
                      std::vector<uint64_t> &lastIndexBufferAddrs,
                      std::vector<uint64_t> &lastPositionBufferAddrs,
                      std::vector<glm::mat4> &lastObjToWorldMats,
                      std::vector<vk::VertexFormat::InstanceAppearance> &instanceAppearances,
                      const std::vector<glm::vec4> &waterExclusions,
                      const std::shared_ptr<const mcvr::StaticChunkScene> &staticScene,
                      size_t staticGeometryPrefix,
                      std::span<const glm::uvec2> sampleKeys,
                      const mcvr::RigidSceneColumns::Publication &rigid,
                      std::optional<glm::uvec2> packedStaticHistory = std::nullopt,
                      bool partitionedInstances = false,
                      glm::uvec2 sourceStaticHistory = {});
    void render(bool advanceChunkBuilds = true, bool namedTraversal = false);
};
