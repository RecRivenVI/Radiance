#pragma once

#include "core/all_extern.hpp"

#include <memory>

class Framework;
class FrameworkContext;
class WorldPrepare;
struct SceneRecordingState;

namespace mcvr {
struct PathTracingScene;
} // namespace mcvr

namespace vk {
class CommandBuffer;
class DescriptorTable;
class DeviceLocalBuffer;
class HostVisibleBuffer;
class TLAS;
} // namespace vk

namespace mcvr::world {

struct SceneRecordingKey {
    const vk::CommandBuffer *producer;
    const SceneRecordingState *view;
    uint64_t epoch;
    uint64_t frameSerial;
    uint32_t slot;

    bool operator==(const SceneRecordingKey &) const = default;
};

struct PublishedSceneSnapshot {
    SceneRecordingKey recording;
    std::shared_ptr<vk::TLAS> world;
    std::shared_ptr<const PathTracingScene> pathTracing;
    std::shared_ptr<vk::HostVisibleBuffer> worldUniform;
    std::shared_ptr<vk::HostVisibleBuffer> previousWorldUniform;
    std::shared_ptr<vk::HostVisibleBuffer> skyUniform;
    std::shared_ptr<vk::DescriptorTable> textures;
    std::shared_ptr<vk::HostVisibleBuffer> textureMapping;
    std::shared_ptr<vk::DeviceLocalBuffer> sectionLights;
};

class SceneService {
  public:
    explicit SceneService(const std::shared_ptr<Framework> &framework);
    ~SceneService();

    std::shared_ptr<const PublishedSceneSnapshot> prepareFrame(const std::shared_ptr<FrameworkContext> &context,
                                                               std::shared_ptr<vk::DescriptorTable> textures,
                                                               bool namedTraversal = false);
    // These snapshots own their resources through GPU retirement, but their mapped data is leased to
    // one recording. Reusing a fenced slot can overwrite that data, even if someone still owns a pointer.
    std::shared_ptr<const PublishedSceneSnapshot>
    acquireForRecording(const std::shared_ptr<const PublishedSceneSnapshot> &snapshot,
                        const FrameworkContext &context) const;
    void invalidateSnapshots();
    void releaseWorld();

  private:
    uint64_t snapshotEpoch_ = 1;
    std::unique_ptr<WorldPrepare> pathTracing_;
};

} // namespace mcvr::world
