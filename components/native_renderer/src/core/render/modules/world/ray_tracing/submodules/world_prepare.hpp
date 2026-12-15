#pragma once

#include "common/shared.hpp"
#include "core/all_extern.hpp"
#include "core/vulkan/all_core_vulkan.hpp"
#include "core/render/path_tracing_scene.hpp"
#include "core/render/scene_metadata_layout.hpp"
#include "core/render/scene_slots.hpp"
#include "core/render/scene_history_upload.hpp"
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

class FrameworkContext;
struct Chunk1;
struct ChunkRenderData;
struct WorldPrepareContext;

// The service owns the recorder. Only the published scene may outlive a recording.
class WorldPrepare {
    friend WorldPrepareContext;

  public:
    explicit WorldPrepare(uint32_t slots);
    ~WorldPrepare();

    std::shared_ptr<const mcvr::PathTracingScene>
    record(const std::shared_ptr<FrameworkContext> &context, vk::HostVisibleBuffer &worldUniform, bool namedTraversal);
    void releaseScene();

  private:
    struct View;
    std::mutex recordingMutex_;
    std::shared_ptr<vk::ComputePipeline> historyUploadPipeline_;
    std::shared_ptr<vk::DescriptorTable> staticAssemblyLayout_;
    std::shared_ptr<vk::ComputePipeline> staticAssemblyPipeline_;
    std::vector<std::unique_ptr<View>> views_;
    std::vector<std::unique_ptr<WorldPrepareContext>> contexts_;
};

struct WorldPrepareContext : mcvr::PathTracingScene {
    WorldPrepare &owner;
    WorldPrepare::View &view;
    std::weak_ptr<FrameworkContext> frameworkContext;

    std::shared_ptr<vk::TLASBuilder> tlasBuilder;
    uint64_t tlasRecordedFrame = 0;
    std::weak_ptr<const mcvr::PathTracingScene> lastPublishedScene;
    std::weak_ptr<const mcvr::StaticChunkScene> assembledStaticScene;
    std::optional<glm::dvec3> staticAssemblyCamera;
    uint32_t staticAssemblyBase = 0;
    std::weak_ptr<const mcvr::StaticChunkScene> staticAssemblyPageSource;
    std::shared_ptr<vk::HostVisibleBuffer> staticAssemblyPages;

    struct ChunkFrameItem {
        std::shared_ptr<Chunk1> identity;
        std::shared_ptr<mcvr::ChunkSceneMetadata> metadata;
        std::shared_ptr<ChunkRenderData> reference;
        uint32_t geometryCount;
        bool custom;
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

    mcvr::SceneMetadataScratch metadataScratch;
    mcvr::SceneMetadataLayout metadataLayout;

    struct TableState {
        size_t stride;
        mcvr::SceneTableCache<vk::DeviceLocalBuffer> cache;
        std::vector<uint8_t> observed;
        size_t capacity = 0;
    };
    template <class Row>
    struct Column : TableState {
        Column() : TableState{sizeof(Row)} {}
    };
    struct MetadataTables {
        Column<uint32_t> offsets;
        mcvr::GeometryColumns<Column<uint64_t>, Column<vk::VertexFormat::InstanceAppearance>> geometry;
        Column<glm::mat4> transforms;
        Column<glm::vec4> water;
        Column<glm::uvec2> sampleKeys;
    } metadataTables;
    uint64_t metadataProfileEpoch = 0;
    uint64_t metadataRecordedFrame = 0;
    mcvr::SceneHistoryUpload historyUpload;
    std::shared_ptr<vk::HostVisibleBuffer> packedHistory;
    std::shared_ptr<vk::DescriptorTable> historyUploadTable;

    WorldPrepareContext(WorldPrepare &owner, WorldPrepare::View &view) : owner(owner), view(view) {}

    bool uploadHistory(std::span<const glm::mat4> matrices,
                       bool completedExclusiveSlot,
                       VkBufferUsageFlags usage,
                       const mcvr::ScenePartitions &parts);

    void assembleStaticInstances(const std::shared_ptr<const mcvr::StaticChunkScene> &scene,
                                 uint32_t instanceBase,
                                 glm::dvec3 camera,
                                 const std::shared_ptr<vk::DeviceLocalBuffer> &instances);

    void uploadMetadata(const mcvr::SceneMetadata &frame, const mcvr::ScenePartitions &parts);
    void render(vk::HostVisibleBuffer &worldUniform, bool namedTraversal);
};
