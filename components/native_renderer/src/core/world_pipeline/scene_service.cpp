#include "core/world_pipeline/scene_service.hpp"

#include "core/world_pipeline/section_admission.hpp"
#include "core/render/buffers.hpp"
#include "core/render/chunks.hpp"
#include "core/render/modules/world/ray_tracing/submodules/world_prepare.hpp"
#include "core/render/renderer.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/scene_scope.hpp"
#include "core/render/world.hpp"

#include <stdexcept>
#include <utility>

namespace mcvr::world {
namespace {
    SceneRecordingKey recordingKey(const FrameworkContext &context, uint64_t epoch) {
        const auto *view = SceneRecordingScope::active();
        const auto serial = view ? context.uiPtRecordingGeneration : context.frameSerial;
        if (view && serial == 0) throw std::logic_error("Auxiliary scene has no parent recording generation");
        return {context.worldCommandBuffer.get(), view, epoch, serial, context.frameIndex};
    }
} // namespace

SceneService::SceneService(const std::shared_ptr<Framework> &framework)
    : pathTracing_(std::make_unique<WorldPrepare>(framework->recordingContextCount())) {}

SceneService::~SceneService() = default;

void SceneService::releaseWorld() {
    invalidateSnapshots();
    publishSectionBacklog(0, 0);
    pathTracing_->releaseScene();
}

void SceneService::invalidateSnapshots() {
    ++snapshotEpoch_;
}

std::shared_ptr<const PublishedSceneSnapshot>
SceneService::acquireForRecording(const std::shared_ptr<const PublishedSceneSnapshot> &snapshot,
                                  const FrameworkContext &context) const {
    if (snapshot && snapshot->recording != recordingKey(context, snapshotEpoch_)) {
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

    {
        mcvr::profile::Scope schedule("pt.prepare.chunk-schedule");
        if (const auto scheduler = chunks->chunkBuildScheduler()) {
            scheduler->tryCheckBatchesFinish(context.get());
            scheduler->tryScheduleBatches(scheduler->chunkBuildingBatchSize(), context->frameSerial);
        }
    }
    const auto [pendingCount, pendingBytes] = chunks->buildBacklog();
    publishSectionBacklog(pendingCount, pendingBytes);
    auto publishedPathTracing = pathTracing_->record(context, *worldUniform, namedTraversal);
    auto snapshot = std::make_shared<const PublishedSceneSnapshot>(PublishedSceneSnapshot{
        .recording = recordingKey(*context, snapshotEpoch_),
        .world = publishedPathTracing->tlas,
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
