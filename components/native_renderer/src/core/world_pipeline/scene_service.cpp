#include "core/world_pipeline/scene_service.hpp"

#include "core/world_pipeline/scene_origin.hpp"
#include "core/world_pipeline/section_admission.hpp"
#include "core/render/buffers.hpp"
#include "core/render/chunks.hpp"
#include "core/render/instancing.hpp"
#include "core/render/modules/world/ray_tracing/submodules/world_prepare.hpp"
#include "core/render/renderer.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/scene_scope.hpp"
#include "core/render/static_chunk_scene.hpp"
#include "core/render/world.hpp"
#include "core/vulkan/buffer_arena.hpp"

#include <algorithm>
#include <limits>
#include <unordered_map>

namespace mcvr::world {
namespace {
    SceneRecordingKey recordingKey(const FrameworkContext &context, uint64_t epoch) {
        const auto *view = SceneRecordingScope::active();
        const auto serial = view ? context.uiPtRecordingGeneration : context.frameSerial;
        if (view && serial == 0) throw std::logic_error("Auxiliary scene has no parent recording generation");
        return {context.worldCommandBuffer.get(), view, epoch, serial, context.frameIndex};
    }
} // namespace

struct SceneService::Storage {
    explicit Storage(const std::shared_ptr<Framework> &framework) : pathTracing(WorldPrepare::create(framework)) {
        pathTracing->build();
    }

    uint64_t snapshotEpoch = 1;
    std::shared_ptr<WorldPrepare> pathTracing;
};

SceneService::SceneService(const std::shared_ptr<Framework> &framework)
    : storage_(std::make_unique<Storage>(framework)) {}

SceneService::~SceneService() = default;

void SceneService::releaseWorld() {
    invalidateSnapshots();
    publishSectionBacklog(0, 0);
    storage_->pathTracing->releaseScene();
}

void SceneService::invalidateSnapshots() {
    ++storage_->snapshotEpoch;
}

std::shared_ptr<const PublishedSceneSnapshot>
SceneService::acquireForRecording(const std::shared_ptr<const PublishedSceneSnapshot> &snapshot,
                                  const FrameworkContext &context) const {
    if (snapshot && snapshot->recording != recordingKey(context, storage_->snapshotEpoch)) {
        throw std::logic_error("Scene snapshot does not belong to the active view recording");
    }
    return snapshot;
}

std::shared_ptr<const PublishedSceneSnapshot>
SceneService::prepareFrame(const std::shared_ptr<FrameworkContext> &context,
                           std::shared_ptr<vk::DescriptorTable> textures,
                           bool namedTraversal) {
    mcvr::profile::Scope prepare("default-scene-prepare");
    const auto framework = context->framework.lock();
    const auto world = Renderer::instance().world();
    const auto chunks = world->chunks();
    const auto buffers = Renderer::instance().buffers();
    const auto worldUniform = buffers->worldUniformBuffer();
    if (!worldUniform) throw std::logic_error("scene preparation requires the recording slot's world UBO");

    if (const auto scheduler = chunks->chunkBuildScheduler()) {
        scheduler->tryCheckBatchesFinish(context.get());
        scheduler->tryScheduleBatches(scheduler->chunkBuildingBatchSize(), context->frameSerial);
    }
    const auto [pendingCount, pendingBytes] = chunks->buildBacklog();
    publishSectionBacklog(pendingCount, pendingBytes);
    auto &geometry = storage_->pathTracing->recording(context->frameIndex);
    geometry.render(false, namedTraversal);
    auto publishedPathTracing = std::make_shared<const PathTracingScene>(geometry);
    geometry.lastPublishedScene = publishedPathTracing;
    auto snapshot = std::make_shared<const PublishedSceneSnapshot>(PublishedSceneSnapshot{
        .recording = recordingKey(*context, storage_->snapshotEpoch),
        .world = geometry.tlas,
        .pathTracing = std::move(publishedPathTracing),
        .worldUniform = worldUniform,
        .previousWorldUniform = buffers->lastWorldUniformBuffer(),
        .skyUniform = buffers->skyUniformBuffer(),
        .textures = std::move(textures),
        .textureMapping = buffers->textureMappingBuffer(),
        .sectionLights = Renderer::options.collectChunkEmission ? chunks->chunkPackedData() : nullptr,
    });
    framework->frameResourceRetainer().retain(snapshot);
    return snapshot;
}

} // namespace mcvr::world
