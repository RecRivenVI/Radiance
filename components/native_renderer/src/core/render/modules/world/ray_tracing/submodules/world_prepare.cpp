#include "core/render/chunk_trace.hpp"
#include "core/logging.hpp"
#include "core/diagnostics/frame_profile.hpp"
#include "core/diagnostics/as_lifetime_trace.hpp"
#include "core/vulkan/staged_copies.hpp"
#include "core/render/material_faces.hpp"
#include "core/render/scene_scope.hpp"
#include "core/render/scene_space.hpp"
#include "core/render/instance_content.hpp"
#include "core/render/view_frame.hpp"
#include "core/render/modules/world/ray_tracing/submodules/world_prepare.hpp"
#include "core/render/medium_contact_publication.hpp"
#include "core/diagnostics/scene_replay.hpp"

#include "core/render/buffers.hpp"
#include "core/render/chunks.hpp"
#include "core/render/cpu_preparation_batch.hpp"
#include "core/render/entities.hpp"
#include "core/render/instancing.hpp"
#include "core/render/lod_scene.hpp"
#include "core/render/lod_layout.hpp"
#include "core/render/instancing_contract.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/render/water_clip.hpp"
#include "core/render/world.hpp"
#include "core/render/world_mesh_contract.hpp"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_set>
#include <utility>
#include <glm/gtc/type_ptr.hpp>

namespace {
bool verifySceneStore() {
    static const bool enabled = [] {
        const char *value = std::getenv("RADIANCE_SCENE_STORE");
        return value && std::string_view(value) == "verify";
    }();
    return enabled;
}
} // namespace

struct WorldPrepare::View {
    using SceneInstanceKey = std::pair<uint64_t, uint64_t>;
    struct EntityPose {
        std::shared_ptr<Entity> entity;
        glm::mat4 transform;
    };
    using EntityFrame = std::map<uint64_t, EntityPose>;

    struct Motion {
        std::shared_ptr<EntityFrame> entities;
        std::optional<mcvr::rigid::HistoryFrame> rigid;
        mcvr::SceneSlots slots;
        mcvr::RigidSceneColumns columns;
        std::map<std::shared_ptr<Chunk1>, glm::dmat4, std::owner_less<std::shared_ptr<Chunk1>>> chunks;
        std::map<SceneInstanceKey, glm::mat4> instances;
        std::map<SceneInstanceKey, mcvr::lod::HistoryEntry> lod;
    } motion;

    mcvr::PartitionedSceneLayout layout;
    mcvr::medium::ContactPublication<vk::DeviceLocalBuffer> contacts;
    explicit View(size_t slots) : contacts(slots) {}
};

WorldPrepare::WorldPrepare(uint32_t slots) : views_(slots), contexts_(slots) {}
WorldPrepare::~WorldPrepare() = default;

std::shared_ptr<const mcvr::PathTracingScene> WorldPrepare::record(const std::shared_ptr<FrameworkContext> &context,
                                                                   vk::HostVisibleBuffer &worldUniform,
                                                                   bool namedTraversal) {
    // History advances once per view recording, not once per swapchain slot.
    std::lock_guard lock(recordingMutex_);
    auto &slot = contexts_.at(context->frameIndex);
    if (!slot) {
        const auto frames = context->framework.lock()->mainFrameSlotCount();
        auto &view = views_.at(mcvr::view::viewForSlot(context->frameIndex, frames));
        if (!view) view = std::make_unique<View>(contexts_.size());
        slot = std::make_unique<WorldPrepareContext>(*this, *view);
    }
    slot->frameworkContext = context;
    slot->render(worldUniform, namedTraversal);
    auto scene = std::make_shared<const mcvr::PathTracingScene>(*slot);
    slot->lastPublishedScene = scene;
    return scene;
}

void WorldPrepare::releaseScene() {
    // GPU idle. Keep the pipelines and drop every resource acquired for this world.
    std::lock_guard lock(recordingMutex_);
    for (auto &slot : contexts_) slot.reset();
    for (auto &view : views_) view.reset();
}

void WorldPrepareContext::assembleStaticInstances(const std::shared_ptr<const mcvr::StaticChunkScene> &scene,
                                                  uint32_t instanceBase,
                                                  glm::dvec3 camera,
                                                  const std::shared_ptr<vk::DeviceLocalBuffer> &instances) {
    struct Push {
        VkDeviceAddress instances, pages;
        double cameraX, cameraY, cameraZ;
        uint32_t firstPage, instanceBase, padding[2]{};
    };
    static_assert(offsetof(Push, firstPage) == 40 && offsetof(Push, padding) == 48 && sizeof(Push) == 56);
    auto context = frameworkContext.lock();
    auto framework = context->framework.lock();
    auto device = framework->device();
    auto command = context->worldCommandBuffer;
    if (!owner.staticAssemblyPipeline_) {
        owner.staticAssemblyLayout_ = vk::DescriptorTableBuilder{}
                                          .definePushConstant({VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)})
                                          .build(device);
        auto shader = vk::Shader::create(
            device, (Renderer::folderPath / "shaders/world/scene_static_instance_assemble_comp.spv").string());
        owner.staticAssemblyPipeline_ = vk::ComputePipelineBuilder{}
                                            .defineShader(shader)
                                            .definePipelineLayout(owner.staticAssemblyLayout_)
                                            .build(device);
    }
    if (staticAssemblyPageSource.lock() != scene) {
        std::vector<glm::uvec4> pages;
        pages.reserve(scene->pages.size());
        uint32_t localInstanceBase = 0;
        for (const auto &page : scene->pages) {
            const auto count = uint32_t(page->instances.size());
            pages.emplace_back(localInstanceBase, count, 0, 0);
            localInstanceBase += count;
        }
        staticAssemblyPages = vk::HostVisibleBuffer::create(framework->vma(), device, pages.size() * sizeof(pages[0]),
                                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        staticAssemblyPages->uploadToBuffer(pages.data());
        staticAssemblyPageSource = scene;
    }
    framework->frameResourceRetainer().retain(staticAssemblyPages);

    instances->uploadToBuffer(command);
    command->barriersBufferImage({{.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                   .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                   .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                                   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                   .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                   .buffer = instances}},
                                 {});
    const auto cmd = command->vkCommandBuffer();
    const auto timestamp = context->auditGpu.begin(cmd, "scene-static-assembly-gpu");
    command->bindComputePipeline(owner.staticAssemblyPipeline_);
    const uint32_t limit = framework->physicalDevice()->properties().limits.maxComputeWorkGroupCount[0];
    Push push{instances->bufferAddress(),
              staticAssemblyPages->bufferAddress(),
              camera.x,
              camera.y,
              camera.z,
              0,
              instanceBase};
    for (uint32_t first = 0; first < scene->pages.size();) {
        const uint32_t count = std::min(limit, uint32_t(scene->pages.size()) - first);
        push.firstPage = first;
        vkCmdPushConstants(cmd, owner.staticAssemblyLayout_->vkPipelineLayout(), VK_SHADER_STAGE_COMPUTE_BIT, 0,
                           sizeof(push), &push);
        vkCmdDispatch(cmd, count, 1, 1);
        first += count;
    }
    context->auditGpu.end(cmd, timestamp);
}

namespace {
// The producer lock ends at acquire(). The retained page owners and copied
// transforms are the only chunk inputs later assembly may read.
struct SectionFrame {
    std::vector<WorldPrepareContext::ChunkFrameItem> &external;
    std::vector<ChunkPackedData> recordedLights;
    std::shared_ptr<const mcvr::StaticChunkScene> staticScene;
    std::shared_ptr<mcvr::LodFrameTables> lodTables;
    uint64_t cached = 0, rebuilt = 0, verified = 0;
    inline static const bool verify = [] {
        const char *value = std::getenv("MCVR_CHUNK_SCENE_VERIFY");
        return value && std::string_view(value) == "1";
    }();

    ~SectionFrame() {
        external.clear();
    }

    void acquire(World &world, FrameworkContext &context, mcvr::profile::Phases &profile, bool recordFrame) {
        const auto chunks = world.chunks();
        const auto &worldCommandBuffer = context.worldCommandBuffer;
        // Keep one coherent publication across near/far geometry and handoffs, then
        // release the producer lock before entity history, table assembly and upload.
        profile.next("pt.prepare.chunk-lock-wait");
        {
            std::unique_lock lock(chunks->mutex());
            profile.next("pt.prepare.static-scene-refresh");
            const auto staticBuilds = chunks->staticSceneBuilds();
            const auto staticPageBuilds = chunks->staticScenePageBuilds();
            staticScene = chunks->staticScene();
            if (mcvr::profile::enabled()) {
                mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scene.static-rebuild",
                                    chunks->staticSceneBuilds() - staticBuilds, 0);
                mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scene.static-page-rebuild",
                                    chunks->staticScenePageBuilds() - staticPageBuilds, 0);
                mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scene.static-records", staticScene->instanceCount,
                                    staticScene->storageBytes());
                mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scene.static-geometries",
                                    staticScene->geometryCount, 0);
            }

            const auto &snapshotChunks = chunks->chunks();
            if (verify) {
                staticScene->eachInstance([&](const auto &page, size_t i) {
                    const auto &entry = page.instances[i];
                    const auto &chunk = snapshotChunks.at(entry.slot);
                    const auto &metadata = page.owners[i];
                    if (chunk->sceneMetadata() != metadata || glm::ivec3(chunk->x, chunk->y, chunk->z) != entry.origin)
                        throw std::logic_error("Static chunk snapshot ownership mismatch");
                    const mcvr::ChunkSceneMetadata::Partition *matchedPart = nullptr;
                    for (const auto &part : metadata->partitions) {
                        if (part.blas == entry.blas) {
                            matchedPart = &part;
                            break;
                        }
                    }
                    if (!matchedPart) throw std::logic_error("Static chunk snapshot BLAS partition mismatch");
                    const auto chunkGeomBase = entry.geometryOffset - matchedPart->firstGeometry;
                    for (uint32_t j = 0; j < matchedPart->geometryCount; ++j) {
                        const uint32_t g = matchedPart->firstGeometry + j;
                        const auto k = chunkGeomBase + g;
                        const auto group = chunk->geometryGroupNames && g < chunk->geometryGroupNames->size() ?
                                               (*chunk->geometryGroupNames)[g] :
                                               "default";
                        if (page.indices[k] != (*chunk->indexBufferAddresses)[g] ||
                            page.positions[k] != (*chunk->positionBufferAddresses)[g] ||
                            page.materials[k] != (*chunk->materialBufferAddresses)[g] ||
                            page.appearances[k].materialFlags !=
                                matchedPart->faces.shaderFlags((*chunk->geometryMaterialFlags)[g]) ||
                            page.groups[k] != mcvr::hitgroups::intern(group) ||
                            page.packedInstances[i].instanceShaderBindingTableRecordOffset !=
                                mcvr::hitgroups::builtinPairOffset(group))
                            throw std::logic_error("Static chunk snapshot geometry mismatch");
                    }
                    ++verified;
                });
            }
            profile.next("pt.prepare.chunk-snapshot");
            for (size_t i = !mcvr::chunkTrace::enabled ? chunks->primaryChunkCount() : 0; i < snapshotChunks.size();
                 ++i) {
                const auto &chunk = snapshotChunks[i];
                if (mcvr::chunkTrace::enabled) {
                    const auto version = chunk->blas ? chunk->blasVersion : chunk->desiredVersion;
                    if (version != chunk->lastTracedVersion || bool(chunk->blas) != chunk->lastTracedPresent) {
                        if (chunk->blas || chunk->lastTracedPresent) {
                            mcvr::chunkTrace::note(chunk->blas ? "tlas-record" : "tlas-absent", i, version,
                                                   context.chunkTraceSerial);
                        }
                        chunk->lastTracedVersion = version;
                        chunk->lastTracedPresent = bool(chunk->blas);
                    }
                }
                if (i < chunks->primaryChunkCount() || !chunk->blas) continue;
                const auto builds = chunk->sceneMetadataCache.builds();
                auto metadata = chunk->sceneMetadata();
                rebuilt += builds != chunk->sceneMetadataCache.builds();
                cached += builds == chunk->sceneMetadataCache.builds();
                const auto *space = chunk->space ? (chunk->retiredSpace ? &*chunk->retiredSpace :
                                                                          &world.spaceState().at(chunk->space)) :
                                                   nullptr;
                auto transform = space ? space->matrix * chunk->customTransform : chunk->customTransform;
                if (!chunk->hasCustomTransform) {
                    transform = glm::dmat4(1);
                    transform[3] = glm::dvec4(chunk->x, chunk->y, chunk->z, 1);
                }
                // A held section can outlive its space. Contact preparation must use the
                // same publication as TLAS placement without resolving its parent again.
                external.push_back({chunk, std::move(metadata), verify ? chunk->tryGetValid() : nullptr,
                                    chunk->geometryCount, chunk->hasCustomTransform, transform, chunk->space,
                                    space ? chunk->customTransform : transform,
                                    space ? space->sectionColour.plane : glm::vec4(0),
                                    space ? space->sectionColour.target : glm::vec4(0)});
            }
            const auto lights = chunks->recordChunkLights(context.frameIndex, worldCommandBuffer);
            if (recordFrame) recordedLights.assign(lights.begin(), lights.end());
            if (!SceneRecordingScope::active()) lodTables = world.lodScene()->tables(*chunks, worldCommandBuffer);
            // Residency census: device bytes owned by published slots, each buffer counted once even
            // when a build batch shares it, against builds still queued or in flight. Profile counters
            // only in an explicit residency audit; RADIANCE_CHUNK_CENSUS=1 also logs it about every 60 frames.
            static const bool censusLog = [] {
                const char *value = std::getenv("RADIANCE_CHUNK_CENSUS");
                return value && std::string_view(value) == "1";
            }();
            static std::atomic<uint64_t> censusFrames{0};
            const bool censusProfile = mcvr::profile::residencyCensusEnabled() && mcvr::profile::frame % 30 == 0;
            const bool censusLogNow = censusLog && ++censusFrames % 60 == 0;
            if (censusProfile || censusLogNow) {
                profile.next("pt.prepare.chunk-residency-census");
                std::unordered_set<const void *> counted;
                uint64_t slots = 0, slotBytes = 0;
                for (const auto &chunk : snapshotChunks) {
                    if (!chunk->blas) continue;
                    ++slots;
                    slotBytes += chunk->sceneMetadata()->accountStorage(counted);
                }
                const auto chunkBuildScheduler = chunks->chunkBuildScheduler();
                const auto census =
                    chunkBuildScheduler != nullptr ? chunkBuildScheduler->census() : ChunkBuildScheduler::Census{};
                if (censusProfile) {
                    mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.resident.slots", slots, slotBytes);
                    mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.resident.queued", census.queued, 0);
                    mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.resident.inflight", census.chunks,
                                        census.bytes);
                }
                if (censusLogNow)
                    mcvr::log::info("ChunkResidency")
                        << "slots=" << slots << " slotBytes=" << slotBytes << " queued=" << census.queued
                        << " inflightBatches=" << census.batches << " inflightChunks=" << census.chunks
                        << " inflightBytes=" << census.bytes << chunks->orphanCensus()
                        << context.framework.lock()->frameResourceRetainer().census() << std::endl;
            }
        }
    }
};
} // namespace

void WorldPrepareContext::render(vk::HostVisibleBuffer &worldUniform, bool namedTraversal) {
    mcvr::profile::Scope profileOperation("pt.world-prepare");
    mcvr::profile::Phases profile("pt.prepare.setup");
    std::shared_ptr<Framework> framework = Renderer::instance().framework();
    std::shared_ptr<FrameworkContext> context = frameworkContext.lock();
    std::shared_ptr<vk::VMA> vma = framework->vma();
    std::shared_ptr<vk::Device> device = framework->device();
    std::shared_ptr<vk::PhysicalDevice> physicalDevice = framework->physicalDevice();
    std::shared_ptr<vk::CommandBuffer> worldCommandBuffer = context->worldCommandBuffer;

    if (mcvr::replay::render(*this, namedTraversal)) return;
    auto world = Renderer::instance().world();
    auto entities = world->entities();
    auto instancing = world->instancing();
    const auto cameraPos = world->getCameraPos();

    profile.next("pt.prepare.record-models");
    entities->recordGpuConversion(worldCommandBuffer);
    const auto entityBlasStamp = SceneRecordingScope::active() ?
                                     -1 :
                                     context->auditGpu.begin(worldCommandBuffer->vkCommandBuffer(), "entity-blas-gpu");
    if (entities->blasBatchBuilder() != nullptr) { entities->blasBatchBuilder()->submit(worldCommandBuffer); }
    entities->recordCachedCloudBuild(worldCommandBuffer);
    entities->recordRigidModels(worldCommandBuffer);
    context->auditGpu.end(worldCommandBuffer->vkCommandBuffer(), entityBlasStamp);
    for (auto &builder : instancing->drainPendingBlasBuilders()) {
        if (builder != nullptr) {
            framework->frameResourceRetainer().retain(builder);
            builder->submit(worldCommandBuffer);
        }
    }
    if (!SceneRecordingScope::active()) world->lodScene()->record(worldCommandBuffer);

    worldCommandBuffer->barriersMemory({vk::CommandBuffer::MemoryBarrier{
        .srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        .srcAccessMask =
            VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        .dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
    }});

    const bool recordFrame = mcvr::replay::captureRequested();
    SectionFrame sections{chunkFrameScratch};
    sections.acquire(*world, *context, profile, recordFrame);
    const auto &staticScene = sections.staticScene;
    framework->frameResourceRetainer().retain(staticScene);
    profile.next("pt.prepare.metadata-init");
    const bool captureLayout = namedTraversal || recordFrame;
    const bool verifyRigid = verifySceneStore();
    const bool collectNames = captureLayout || verifyRigid;
    const bool logicalMetadata = collectNames || mcvr::diagnostics::as_lifetime::membershipEnabled();
    uint32_t blasAccu = 0;
    size_t staticGeometryPrefix = 0;
    glm::uvec2 staticHistory(0);
    uint32_t originalStaticGeometryBase = 0;
    bool staticOnDevice = false;
    const auto previousScratchBytes = metadataScratch.capacityBytes();
    metadataScratch.clear();
    auto &blasOffset = metadataScratch.offsets;
    std::vector<mcvr::hitgroups::Id> exactNames;
    static const auto defaultGroup = mcvr::hitgroups::intern("default");
    auto &indexBufferAddrs = metadataScratch.geometry.indices;
    auto &positionBufferAddrs = metadataScratch.geometry.positions;
    auto &materialBufferAddrs = metadataScratch.geometry.materials;
    auto &lastIndexBufferAddrs = metadataScratch.geometry.lastIndices;
    auto &lastPositionBufferAddrs = metadataScratch.geometry.lastPositions;
    auto &lastObjToWorldMats = metadataScratch.transforms;
    auto &instanceAppearances = metadataScratch.geometry.appearances;
    auto &waterExclusions = metadataScratch.water;
    world->spaceState().forEachWaterVolume([&](const auto &volume, glm::dmat4 pose) {
        pose[3] = pose * glm::dvec4(volume.origin, 1.0) - glm::dvec4(cameraPos, 0.0);
        mcvr::water::appendVoxelVolume(waterExclusions, volume.dimensions, volume.occupancy, pose);
    });
    auto identityAppearance = [] {
        vk::VertexFormat::InstanceAppearance value{};
        value.colorMultiply = glm::vec4(1.0f);
        value.colorReplace = glm::vec4(1.0f);
        value.fluidProgress = 1.0f;
        return value;
    };

    // These counts are already published with the geometry. Allocate each CPU table once
    // instead of repeatedly relocating address/appearance arrays as the scene is appended.
    // Only capacity is predicted: the traversal below still validates and retains every owner.
    size_t instanceCapacity = 0, geometryCapacity = 0;
    const auto preparedEntityBatch = entities->entityBatch();
    const auto preparedInstances = instancing->preparedInstances();
    if (mcvr::profile::enabled()) {
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.shared.instances", preparedInstances.size(), 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.shared.resident-models", instancing->residentModelCount(),
                            0);
    }
    const auto preparedRigid = entities->rigidInstanceBatch();
    if (preparedEntityBatch) {
        for (const auto &entity : preparedEntityBatch->entities) {
            instanceCapacity += entity->blasPartitions.size();
            geometryCapacity += entity->geometryCount;
        }
    }
    if (preparedRigid) {
        instanceCapacity += preparedRigid->count();
        size_t multi = 0;
        for (const auto &instance : preparedRigid->instances) {
            const auto size = instance.model->geometries.size();
            geometryCapacity += size;
            multi += size > 1;
        }
        for (const auto &page : preparedRigid->retained) {
            geometryCapacity += page.placements->geometryCount;
            multi += page.placements->multiGeometryCount;
        }
        if (mcvr::profile::enabled()) {
            mcvr::profile::emit(mcvr::profile::frame, 5, "entity.rigid.multi-geometry-instances", multi, 0);
        }
    }
    for (const auto &prepared : preparedInstances) {
        const auto &geometry = prepared.model->geometry;
        if (geometry && geometry->blas) {
            instanceCapacity += geometry->blasPartitions.size();
            geometryCapacity += geometry->geometryCount;
        }
    }
    for (const auto &chunk : sections.external) {
        instanceCapacity += chunk.metadata->partitions.size();
        geometryCapacity += chunk.geometryCount;
    }
    const auto dynamicInstanceCapacity = instanceCapacity + (logicalMetadata ? staticScene->instanceCount : 0);
    metadataScratch.reserve(dynamicInstanceCapacity, geometryCapacity);
    if (collectNames) exactNames.reserve(geometryCapacity + staticScene->geometryCount);

    auto scene = SceneRecordingScope::active();
    auto &motion = view.motion;
    if (scene && scene->resetHistory) motion = {};
    const bool rigidAccepted =
        preparedRigid && preparedRigid->count() != 0 &&
        entities->acceptsWorldMeshGeneration(preparedRigid->worldToken, preparedRigid->frameToken,
                                             preparedRigid->resourceGeneration);
    auto &layout = view.layout;
    layout.reserve(staticScene->residentCount, uint32_t(staticScene->instanceCount));
    auto *recordingUbo = static_cast<vk::Data::WorldUBO *>(worldUniform.mappedPtr());
    auto referenceOrigin = mcvr::sectionReferenceOrigin(cameraPos);
    if (scene) {
        if (!scene->batchTlas) scene->referenceOrigin = referenceOrigin;
        referenceOrigin = scene->referenceOrigin.value_or(referenceOrigin);
    }
    const glm::vec3 cameraOffset(cameraPos - referenceOrigin);
    recordingUbo->sceneCameraOffset = glm::vec4(cameraOffset, 0);
    struct RigidVerification {
        uint64_t key;
        uint32_t slot, tail, base;
        VkTransformMatrixKHR transform;
        glm::mat4 previous;
        uint32_t mask, flags;
        const RigidModelResource *model;
        bool indexHistory, positionHistory;
        bool resident;
        std::vector<vk::VertexFormat::InstanceAppearance> appearances;
    };
    std::vector<RigidVerification> rigidVerification;
    std::span<const mcvr::SceneSlots::Selection> rigidSelection;
    std::vector<glm::uvec4> rigidSampleOrder;
    bool verifiedSpace = false;
    uint32_t reservedRigidSlots = 0, reservedRigidRecords = 0;
    auto &rigidColumns = motion.columns;
    {
        mcvr::profile::Scope time("pt.prepare.rigid-slots");
        auto &slots = motion.slots;
        const size_t count = rigidAccepted ? preparedRigid->count() : 0;
        rigidSampleOrder.reserve(count);
        auto &selectionPages = rigidSelectionPageScratch;
        selectionPages.clear();
        if (rigidAccepted) {
            selectionPages.reserve(preparedRigid->retained.size());
            for (const auto &retained : preparedRigid->retained)
                selectionPages.push_back({retained.start, retained.end, retained.placements});
        }
        size_t page = 0;
        const bool reused = slots.reconcile(
            count,
            [&](size_t index) {
                const auto &instance = preparedRigid->at(index, page);
                return mcvr::SceneSlots::SelectionKey{instance.history, uint32_t(instance.model->geometries.size())};
            },
            mcvr::RigidSceneColumns::zeroHistorySlot, selectionPages);
        rigidSelection = slots.selection();
        if (mcvr::profile::enabled()) {
            mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.rigid-insert", slots.additions(), 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.rigid-remove", slots.removals(), 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.rigid-relocate", slots.moves(), 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.rigid-selection", rigidSelection.size(), 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.rigid-selection-reconciled", reused ? 0 : count,
                                0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.rigid-selection-keys", slots.keyReads(), 0);
        }
        reservedRigidSlots = slots.slotCount();
        blasOffset.resize(reservedRigidSlots);
        lastObjToWorldMats.resize(reservedRigidSlots, glm::mat4(1));
        reservedRigidRecords = slots.recordCount();
        blasAccu = reservedRigidRecords;
        if (collectNames) exactNames.resize(reservedRigidRecords);
        rigidColumns.resize(reservedRigidSlots, reservedRigidRecords);
        rigidColumns.beginPoses(reservedRigidSlots);
        for (const auto &retired : slots.retired()) {
            rigidColumns.clear(retired.record, retired.geometries);
            rigidColumns.sources[retired.slot] = {};
        }
    }
    auto &contacts = view.contacts;
    using ContactPublication = decltype(view.contacts);
    contacts.begin();
    struct PendingContact {
        mcvr::medium::SourceKey key;
        std::shared_ptr<const mcvr::medium::Mesh> mesh;
        glm::dmat4 pose, local;
        uint64_t space;
        bool fixed;
        uint32_t base, count;
    };
    std::vector<PendingContact> pendingContacts;
    const auto addContacts = [&](mcvr::medium::SourceKey key, const auto &mesh, const glm::dmat4 &pose,
                                 const glm::dmat4 &local, uint64_t space, bool fixed, uint32_t base, uint32_t count) {
        if (!mesh || mesh->complete && mesh->triangles.empty()) return;
        pendingContacts.push_back({key, mesh, pose, local, space, fixed, base, count});
    };
    auto previousTlasBuilder = std::move(tlasBuilder);
    auto previousTlas = std::move(tlas);
    const auto previousAssemblyCamera = std::exchange(staticAssemblyCamera, std::nullopt);
    const auto previousAssemblyScene = assembledStaticScene.lock();
    const auto previousAssemblyBase = staticAssemblyBase;
    assembledStaticScene.reset();
    // Sample keys below use this frame's model order even when the GPU reuses a
    // previous or shared TLAS. Keep its owner independent of the published builder.
    const auto frameBuilder = vk::TLASBuilder::create();
    auto &instanceBuilder = frameBuilder->beginInstanceBuilder();
    instanceBuilder.instances.reserve(dynamicInstanceCapacity);
    instanceBuilder.instanceModels.reserve(dynamicInstanceCapacity);
    VkAccelerationStructureInstanceKHR vacant{};
    vacant.transform.matrix[0][0] = vacant.transform.matrix[1][1] = vacant.transform.matrix[2][2] = 1;
    instanceBuilder.instances.resize(reservedRigidSlots, vacant);
    instanceBuilder.instanceModels.resize(reservedRigidSlots);
    int blasIndex = int(reservedRigidSlots);
    bool hasPriorityInstances = false;

    profile.next("pt.prepare.entity-metadata");
    if (preparedEntityBatch) {
        for (const auto &control : preparedEntityBatch->exclusions) {
            if (control.worldToken != 0 && !entities->acceptsWorldMeshGeneration(control.worldToken, control.frameToken,
                                                                                 control.resourceGeneration))
                continue;
            const auto pose = mcvr::space::entityTransform(control.coordinate, glm::mat4(1), control.origin, cameraPos,
                                                           &recordingUbo->cameraViewMatInv);
            mcvr::water::appendVolume(waterExclusions, control.planes, pose);
        }

        const auto previous = std::move(motion.entities);
        // The previous vertex addresses are read by this frame's GPU work, even if
        // the same view records again before the frame fence signals.
        if (previous) framework->frameResourceRetainer().retain(previous);
        motion.entities = std::make_shared<WorldPrepare::View::EntityFrame>();
        auto &current = *motion.entities;
        for (const auto &entity : preparedEntityBatch->entities) {
            if (entity->worldToken != 0 && !entities->acceptsWorldMeshGeneration(entity->worldToken, entity->frameToken,
                                                                                 entity->resourceGeneration)) {
                continue;
            }
            if (entity->prebuiltBLAS >= 0) throw std::runtime_error("prebuilt blas not implemented yet!");
            const mcvr::faces::ModelRules faceRules(entity->geometryMaterialFlags);
            const glm::dvec3 origin{entity->x, entity->y, entity->z};
            const auto pose = mcvr::space::entityTransform(entity->coordinate, entity->instanceTransform, origin,
                                                           cameraPos, &recordingUbo->cameraViewMatInv);
            const auto transform = mcvr::space::affineRows<VkTransformMatrixKHR>(pose);
            const bool priority = (entity->rayTracingFlag & mcvr::abi::QUERY_PRIORITY) != 0;
            hasPriorityInstances |= priority;
            const VkGeometryInstanceFlagsKHR flags =
                faceRules.instanceFlags(transform) | (priority ? VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR : 0);

            auto contactPose = glm::dmat4(entity->coordinate == World::WORLD ? entity->instanceTransform : pose);
            contactPose[3] += glm::dvec4(entity->coordinate == World::WORLD ? origin : cameraPos, 0);
            const auto key = entity->historyKey();
            addContacts({1, key, 0}, entity->mediumMesh, contactPose, contactPose, 0, false, blasAccu,
                        entity->geometryCount);

            const WorldPrepare::View::EntityPose *last = nullptr;
            if (key) {
                if (previous) {
                    const auto match = previous->find(key);
                    if (match != previous->end()) last = &match->second;
                }
                current.insert_or_assign(key, WorldPrepare::View::EntityPose{entity, pose});
            }
            const auto *old = last ? last->entity.get() : nullptr;
            const bool sameLayout = old && old->geometryCount == entity->geometryCount &&
                                    old->lineLayoutKey == entity->lineLayoutKey &&
                                    old->surfaceLayoutKey == entity->surfaceLayoutKey;

            for (const auto &partition : entity->blasPartitions) {
                const auto pair =
                    mcvr::hitgroups::builtinPairOffset((*entity->geometryGroupNames)[partition.firstGeometry]);
                instanceBuilder.defineInstance(transform, blasIndex++, entity->rayTracingFlag, pair, flags,
                                               partition.blas);
                blasOffset.push_back(blasAccu + partition.firstGeometry);
                lastObjToWorldMats.push_back(last ? last->transform : glm::mat4(1));
            }
            if (collectNames) {
                for (const auto &name : *entity->geometryGroupNames)
                    exactNames.push_back(mcvr::hitgroups::intern(name));
            }

            for (int j = 0; j < entity->geometryCount; j++) {
                indexBufferAddrs.push_back((*entity->indexBufferAddresses)[j]);
                positionBufferAddrs.push_back((*entity->positionBufferAddresses)[j]);
                materialBufferAddrs.push_back((*entity->materialBufferAddresses)[j]);
                const bool matched = sameLayout && (*old->vertexCounts)[j] == (*entity->vertexCounts)[j] &&
                                     (*old->indexCounts)[j] == (*entity->indexCounts)[j];
                lastIndexBufferAddrs.push_back(matched ? (*old->indexBufferAddresses)[j] : 0);
                lastPositionBufferAddrs.push_back(matched ? (*old->positionBufferAddresses)[j] : 0);
                auto appearance = identityAppearance();
                appearance.materialFlags = faceRules.shaderFlags(entity->geometryMaterialFlags[j]);
                if (j < entity->geometryDrawColours.size() && entity->geometryDrawColours[j] != glm::vec4(1.0f)) {
                    appearance.colorMultiply = entity->geometryDrawColours[j];
                    appearance.flags |= mcvr::abi::APPEARANCE_DRAW_COLOUR;
                }
                if (j < entity->geometryEyeColours.size() && entity->geometryEyeColours[j] != glm::vec4(1)) {
                    appearance.colorReplace = entity->geometryEyeColours[j];
                    appearance.flags |= mcvr::abi::APPEARANCE_EYE_COLOUR;
                }
                if (j < entity->surfaceLayerAddresses.size()) {
                    const auto address = entity->surfaceLayerAddresses[j];
                    appearance.surfaceLayerAddressLo = uint32_t(address);
                    appearance.surfaceLayerAddressHi = uint32_t(address >> 32);
                    appearance.surfaceLayerPrimitiveCount = (*entity->indexCounts)[j] / 3;
                }
                instanceAppearances.push_back(appearance);
            }
            blasAccu += entity->geometryCount;
        }
    } else {
        motion.entities.reset();
    }

    // Rigid persistent-model instances. Geometry, BLAS, hit group and face rules are resolved once
    // per resident model; each instance contributes its transform, mask and motion history.
    const uint32_t rigidStart = uint32_t(blasIndex);
    profile.next("pt.prepare.rigid-metadata");
    uint64_t rigidGeometryRows = 0, rigidAppearanceRows = 0, rigidHistoryRows = 0;
    {
        const auto previous = std::exchange(motion.rigid, std::nullopt);
        auto *current = verifyRigid ? &motion.rigid.emplace() : nullptr;
        if (rigidAccepted) {
            framework->frameResourceRetainer().retain(preparedRigid);
            if (current) current->reserve(preparedRigid->count());
            const auto inverseView = glm::dmat4(recordingUbo->cameraViewMatInv);
            const auto localPose = [](const auto &instance) {
                auto pose = glm::dmat4(instance.transform);
                pose[3] += glm::dvec4(instance.x, instance.y, instance.z, 0);
                return pose;
            };
            const auto toScene = [&](const auto &instance, const glm::dmat4 &objectPose) {
                auto scenePose = mcvr::space::worldToScene(objectPose, cameraPos);
                if (instance.coordinates == mcvr::abi::COORDINATE_CAMERA)
                    scenePose = inverseView * objectPose;
                else if (instance.coordinates == mcvr::abi::COORDINATE_CAMERA_SHIFT) {
                    scenePose = objectPose;
                    scenePose[3] += glm::dvec4(glm::dvec3(inverseView[3]), 0);
                }
                return scenePose;
            };
            const auto preparePose = [&](size_t index, const auto &instance, const glm::dmat4 *parent) {
                VkTransformMatrixKHR transform;
                if (!parent && instance.coordinates == mcvr::abi::COORDINATE_WORLD) {
                    // No space composition: only the origin needs double precision.
                    transform = mcvr::space::affineRows<VkTransformMatrixKHR>(mcvr::space::stableOriginToScene(
                        {instance.x, instance.y, instance.z}, instance.transform, cameraPos));
                } else {
                    const auto local = localPose(instance);
                    const auto scenePose = toScene(instance, parent ? *parent * local : local);
                    transform = mcvr::space::affineRows<VkTransformMatrixKHR>(scenePose);
                }
                const auto resolve = [&](const mcvr::rigid::HistoryEntry *entry) {
                    return mcvr::rigid::previous(entry, instance.key, instance.model->vertexCount,
                                                 instance.model->indexCount);
                };
                const auto last = resolve(rigidColumns.previousPose(rigidSelection[index].poseSlot));
                if (verifyRigid) {
                    const auto expected = resolve(previous ? previous->find(instance.history) : nullptr);
                    if (last.transform != expected.transform || last.indexAddress != expected.indexAddress ||
                        last.positionAddress != expected.positionAddress || last.hasTransform != expected.hasTransform)
                        throw std::logic_error("Rigid scene store mismatch: " + std::to_string(instance.history) +
                                               " previous source");
                }
                const auto previousTransform = glm::transpose(
                    glm::mat4(glm::make_vec4(last.transform.data()), glm::make_vec4(last.transform.data() + 4),
                              glm::make_vec4(last.transform.data() + 8), glm::vec4(0, 0, 0, 1)));
                return RigidPose{transform, previousTransform, last.indexAddress != 0, last.positionAddress != 0};
            };
            auto &poses = rigidPoseScratch;
            poses.clear();
            const size_t count = preparedRigid->count();
            if (auto *cpu = entities->cpuPreparation(); cpu && !scene && count >= 512) {
                mcvr::profile::Scope parallel("pt.prepare.rigid-pose-dispatch");
                std::map<uint64_t, glm::dmat4> parents;
                size_t page = 0;
                for (size_t i = 0; i < count; ++i) {
                    const auto &instance = preparedRigid->at(i, page);
                    if (instance.space && !parents.contains(instance.space))
                        parents.emplace(instance.space, world->spaceState().at(instance.space).matrix);
                }
                const auto &frozenParents = std::as_const(parents);
                poses.resize(count);
                constexpr size_t grain = 64;
                cpu->run((count + grain - 1) / grain, [&](size_t job) {
                    const auto end = std::min((job + 1) * grain, count);
                    size_t page = 0;
                    for (size_t i = job * grain; i < end; ++i) {
                        const auto &instance = preparedRigid->at(i, page);
                        poses[i] =
                            preparePose(i, instance, instance.space ? &frozenParents.at(instance.space) : nullptr);
                    }
                });
                if (mcvr::profile::enabled())
                    mcvr::profile::emit(mcvr::profile::frame, 5, "rigid.pose.background-jobs", cpu->backgroundJobs(),
                                        0);
            }
            size_t page = 0;
            for (size_t i = 0; i < count; ++i) {
                const auto &instance = preparedRigid->at(i, page);
                const auto &model = *instance.model;
                const auto pose =
                    poses.empty() ?
                        preparePose(i, instance,
                                    instance.space ? &world->spaceState().at(instance.space).matrix : nullptr) :
                        poses[i];
                const auto &transform = pose.transform;
                const auto &range = rigidSelection[i].range;
                const uint32_t geometryBase = range ? range->record : blasAccu;
                auto instanceFlags = model.faces.instanceFlags(transform);
                if ((instance.mask & mcvr::abi::QUERY_PRIORITY) != 0) {
                    hasPriorityInstances = true;
                    instanceFlags |= VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
                }
                if (verifyRigid) {
                    verifiedSpace |= instance.space != 0;
                    rigidVerification.push_back({instance.history, range ? range->slot : uint32_t(blasIndex),
                                                 uint32_t(blasIndex) + (range ? 0u : 1u), geometryBase, transform,
                                                 pose.previous, instance.mask, instanceFlags, &model, pose.indexHistory,
                                                 pose.positionHistory, range.has_value()});
                }
                // One logical resident placement keeps its geometry columns. Each
                // canonical BLAS run gets a separate traversal instance into those columns.
                for (size_t partitionIndex = 0; partitionIndex < model.blasPartitions.size(); ++partitionIndex) {
                    const auto &partition = model.blasPartitions[partitionIndex];
                    const bool residentHead = range && partitionIndex == 0;
                    const uint32_t slot = residentHead ? range->slot : uint32_t(blasIndex++);
                    const auto identity = uint32_t(instance.history) ^ uint32_t(instance.history >> 32u);
                    const auto key = range ? std::min(identity, UINT32_MAX - 1) : UINT32_MAX;
                    rigidSampleOrder.emplace_back(slot, partition.geometryCount, key, partition.firstGeometry);
                    const auto pair =
                        mcvr::hitgroups::builtinPairOffset(model.geometries[partition.firstGeometry].group);
                    if (residentHead) {
                        auto &entry = instanceBuilder.instances[slot];
                        entry.transform = transform;
                        entry.instanceCustomIndex = slot;
                        entry.mask = instance.mask;
                        entry.instanceShaderBindingTableRecordOffset = pair;
                        entry.flags = instanceFlags;
                        entry.accelerationStructureReference = partition.blas->blasDeviceAddress();
                        instanceBuilder.instanceModels[slot] = partition.blas.get();
                        instanceBuilder.owners.push_back(partition.blas);
                        blasOffset[slot] = geometryBase + partition.firstGeometry;
                        lastObjToWorldMats[slot] = pose.previous;
                    } else {
                        instanceBuilder.defineInstance(transform, slot, instance.mask, pair, instanceFlags,
                                                       partition.blas);
                        blasOffset.push_back(geometryBase + partition.firstGeometry);
                        lastObjToWorldMats.push_back(pose.previous);
                    }
                }
                if (collectNames) {
                    if (!range) exactNames.resize(geometryBase + model.geometries.size());
                    for (size_t j = 0; j < model.geometries.size(); ++j)
                        exactNames[geometryBase + j] = model.geometries[j].group;
                }
                const auto &mesh = model.batch->entities.front()->mediumMesh;
                if (mesh && (!mesh->complete || !mesh->triangles.empty())) {
                    const auto local = localPose(instance);
                    auto contactPose = instance.space ? world->spaceState().at(instance.space).matrix * local : local;
                    if (instance.coordinates != mcvr::abi::COORDINATE_WORLD) {
                        contactPose = toScene(instance, contactPose);
                        contactPose[3] += glm::dvec4(cameraPos, 0);
                    }
                    addContacts({2, instance.history, instance.key}, mesh, contactPose, local, instance.space, false,
                                geometryBase, uint32_t(model.geometries.size()));
                }
                bool geometryChanged = true, appearanceChanged = true, historyChanged = true;
                if (range) {
                    auto &source = rigidColumns.sources[range->slot];
                    geometryChanged = source.model != &model || source.record != range->record;
                    appearanceChanged = geometryChanged ||
                                        std::memcmp(&source.surface, &instance.surface, sizeof(source.surface)) != 0 ||
                                        std::memcmp(&source.colour, &instance.drawColour, sizeof(source.colour)) != 0;
                    historyChanged = geometryChanged || source.indexHistory != pose.indexHistory ||
                                     source.positionHistory != pose.positionHistory;
                    if (geometryChanged || appearanceChanged || historyChanged)
                        source = {&model,
                                  range->record,
                                  instance.surface,
                                  instance.drawColour,
                                  pose.indexHistory,
                                  pose.positionHistory};
                }
                const auto buildAppearance = [&](const auto &geometry) {
                    auto appearance = identityAppearance();
                    appearance.materialFlags = model.faces.shaderFlags(geometry.flags);
                    const auto &surface = instance.surface;
                    if (surface.flags) appearance.flags |= mcvr::abi::APPEARANCE_LOCAL_SURFACE;
                    appearance.flags |= surface.flags & ~mcvr::abi::APPEARANCE_COLOR_MULTIPLY;
                    if (surface.flags & mcvr::abi::APPEARANCE_COLOR_MULTIPLY)
                        appearance.flags |= mcvr::abi::APPEARANCE_SOURCE_COLOUR;
                    appearance.sourceColour = glm::make_vec4(surface.colour);
                    appearance.light = {surface.light & 65535, (surface.light >> 16) & 65535};
                    appearance.overlay = {surface.overlay & 65535, (surface.overlay >> 16) & 65535};
                    appearance.uvTransform0 = {surface.uv[0], surface.uv[1], surface.uv[2], 0};
                    appearance.uvTransform1 = {surface.uv[3], surface.uv[4], surface.uv[5], 0};
                    const auto colour = geometry.colour * instance.drawColour;
                    if (colour != glm::vec4(1)) {
                        appearance.colorMultiply = colour;
                        appearance.flags |= mcvr::abi::APPEARANCE_DRAW_COLOUR;
                    }
                    if (geometry.eyeColour != glm::vec4(1)) {
                        appearance.colorReplace = geometry.eyeColour;
                        appearance.flags |= mcvr::abi::APPEARANCE_EYE_COLOUR;
                    }
                    appearance.surfaceLayerAddressLo = uint32_t(geometry.surfaceLayers);
                    appearance.surfaceLayerAddressHi = uint32_t(geometry.surfaceLayers >> 32);
                    appearance.surfaceLayerPrimitiveCount = geometry.surfaceLayers ? geometry.indexCount / 3 : 0;
                    return appearance;
                };
                if (!range || geometryChanged || appearanceChanged || historyChanged || verifyRigid) {
                    for (uint32_t part = 0; part < model.geometries.size(); ++part) {
                        const auto &geometry = model.geometries[part];
                        const auto lastIndex = pose.indexHistory ? geometry.index : 0;
                        const auto lastPosition = pose.positionHistory ? geometry.position : 0;
                        if (verifyRigid) rigidVerification.back().appearances.push_back(buildAppearance(geometry));
                        if (range) {
                            const auto row = geometryBase + part;
                            if (geometryChanged) {
                                rigidColumns.geometry.indices.set(row, geometry.index);
                                rigidColumns.geometry.positions.set(row, geometry.position);
                                rigidColumns.geometry.materials.set(row, geometry.material);
                                ++rigidGeometryRows;
                            }
                            if (historyChanged) {
                                rigidColumns.geometry.lastIndices.set(row, lastIndex);
                                rigidColumns.geometry.lastPositions.set(row, lastPosition);
                                ++rigidHistoryRows;
                            }
                            if (appearanceChanged) {
                                rigidColumns.geometry.appearances.set(row, buildAppearance(geometry));
                                ++rigidAppearanceRows;
                            }
                        } else {
                            indexBufferAddrs.push_back(geometry.index);
                            positionBufferAddrs.push_back(geometry.position);
                            materialBufferAddrs.push_back(geometry.material);
                            lastIndexBufferAddrs.push_back(lastIndex);
                            lastPositionBufferAddrs.push_back(lastPosition);
                            instanceAppearances.push_back(buildAppearance(geometry));
                        }
                    }
                }

                mcvr::rigid::HistoryEntry entry{.history = instance.history,
                                                .model = instance.key,
                                                .indexAddress = model.indexAddress,
                                                .positionAddress = model.positionAddress,
                                                .vertexCount = model.vertexCount,
                                                .indexCount = model.indexCount};
                std::memcpy(entry.transform.data(), &transform, sizeof(transform));
                if (current) current->add(entry);
                rigidColumns.recordPose(rigidSelection[i].poseSlot, entry);

                if (!range) blasAccu += static_cast<uint32_t>(model.geometries.size());
            }
        }
        if (current) current->finish();
    }
    const uint32_t rigidEnd = uint32_t(blasIndex);
    if (mcvr::profile::enabled()) {
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.geometry-written", rigidGeometryRows, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.history-written", rigidHistoryRows, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.appearance-written", rigidAppearanceRows,
                            rigidAppearanceRows * sizeof(vk::VertexFormat::InstanceAppearance));
    }

    // Shared-model instance scenes. Model vertex/material/index buffers and BLAS are reused;
    // only the TLAS transform and the small appearance record vary per instance.
    profile.next("pt.prepare.instances-metadata");
    const auto previousInstanceTransforms = std::exchange(motion.instances, {});
    for (const auto &prepared : preparedInstances) {
        auto geometry = prepared.model->geometry;
        if (geometry == nullptr || geometry->blas == nullptr) continue;
        const mcvr::faces::ModelRules faceRules(prepared.model->materialFlags);
        framework->frameResourceRetainer().retain(prepared.model);
        glm::mat4 objectToWorld =
            prepared.space ?
                glm::mat4(mcvr::space::worldToScene(
                    world->spaceState().at(prepared.space).matrix * glm::dmat4(prepared.transform), cameraPos)) :
                mcvr::instancing::cameraRelativeTransform(prepared.renderOrigin, prepared.transform, cameraPos);
        const auto transform = mcvr::space::affineRows<VkTransformMatrixKHR>(objectToWorld);

        auto contactLocal = glm::dmat4(prepared.transform);
        auto contactPose = prepared.space ? world->spaceState().at(prepared.space).matrix * contactLocal : contactLocal;
        if (!prepared.space) contactPose[3] += glm::dvec4(glm::dvec3(prepared.renderOrigin), 0);
        if (!prepared.space) contactLocal = contactPose;
        addContacts({3, prepared.engine, prepared.id}, geometry->mediumMesh, contactPose, contactLocal, prepared.space,
                    false, blasAccu, geometry->geometryCount);
        const auto &groups = prepared.model->groupIds;
        for (const auto &partition : geometry->blasPartitions) {
            instanceBuilder.defineInstance(transform, blasIndex++, 0x01,
                                           mcvr::hitgroups::builtinPairOffset(groups[partition.firstGeometry]),
                                           faceRules.instanceFlags(transform), partition.blas);
            blasOffset.push_back(blasAccu + partition.firstGeometry);
        }
        if (collectNames) exactNames.insert(exactNames.end(), groups.begin(), groups.end());
        for (int j = 0; j < geometry->geometryCount; ++j) {
            indexBufferAddrs.push_back((*geometry->indexBufferAddresses)[j]);
            positionBufferAddrs.push_back((*geometry->positionBufferAddresses)[j]);
            materialBufferAddrs.push_back((*geometry->materialBufferAddresses)[j]);
            lastIndexBufferAddrs.push_back((*geometry->indexBufferAddresses)[j]);
            lastPositionBufferAddrs.push_back((*geometry->positionBufferAddresses)[j]);
            auto appearance = prepared.appearance;
            appearance.materialFlags = faceRules.shaderFlags(prepared.model->materialFlags[j]);
            if ((appearance.flags & mcvr::abi::APPEARANCE_EXPLICIT_LIGHTING) == 0u) {
                appearance.lightTransform = objectToWorld;
                appearance.lightTransform[3][0] += static_cast<float>(cameraPos.x);
                appearance.lightTransform[3][1] += static_cast<float>(cameraPos.y);
                appearance.lightTransform[3][2] += static_cast<float>(cameraPos.z);
            }
            instanceAppearances.push_back(appearance);
        }
        const WorldPrepare::View::SceneInstanceKey historyKey{prepared.engine, prepared.id};
        auto previous = previousInstanceTransforms.find(historyKey);
        for (size_t partition = 0; partition < geometry->blasPartitions.size(); ++partition)
            lastObjToWorldMats.push_back(previous == previousInstanceTransforms.end() ? objectToWorld :
                                                                                        previous->second);
        motion.instances.emplace(historyKey, objectToWorld);
        blasAccu += geometry->geometryCount;
    }

    static const bool crumblingDiagnostics = [] {
        const char *value = std::getenv("RADIANCE_CRUMBLING_DIAGNOSTICS");
        return value != nullptr && std::string_view(value) == "1";
    }();
    static int diagCrumblingLogs = 0;
    if (crumblingDiagnostics && diagCrumblingLogs < 8) {
        size_t entityCrumblingGeoms = 0;
        size_t entityCrumblingVertices = 0;
        if (preparedEntityBatch != nullptr) {
            for (const auto &ent : preparedEntityBatch->entities) {
                if (ent == nullptr || ent->geometryGroupNames == nullptr) continue;
                for (int j = 0; j < ent->geometryCount && j < static_cast<int>(ent->geometryGroupNames->size()); ++j) {
                    if ((*ent->geometryGroupNames)[j] == "crumbling") {
                        ++entityCrumblingGeoms;
                        if (ent->vertexCounts != nullptr && j < static_cast<int>(ent->vertexCounts->size())) {
                            entityCrumblingVertices += static_cast<size_t>((*ent->vertexCounts)[j]);
                        }
                    }
                }
            }
        }
        size_t instCrumblingCount = 0;
        for (const auto &prepared : preparedInstances) {
            if (prepared.crumbling) { ++instCrumblingCount; }
        }
        if (entityCrumblingGeoms > 0 || instCrumblingCount > 0) {
            ++diagCrumblingLogs;
            mcvr::log::info("DiagCrumblingNative") << "tlas entityCrumblingGeoms=" << entityCrumblingGeoms
                                                   << " entityCrumblingVertices=" << entityCrumblingVertices
                                                   << " instCrumblingCount=" << instCrumblingCount
                                                   << " instancingTotal=" << preparedInstances.size() << std::endl;
        }
    }
    profile.next("pt.prepare.chunk-metadata");
    {
        const auto previousChunkTransformBatch = std::exchange(motion.chunks, {});
        const auto cached = sections.cached + staticScene->instanceCount;
        const auto rebuilt = sections.rebuilt;
        uint64_t customHistory = 0, verified = sections.verified;
        profile.next("pt.prepare.static-scene-append");
        staticGeometryPrefix = indexBufferAddrs.size();
        originalStaticGeometryBase = blasAccu;
        for (size_t index = 0; index < staticScene->pages.size(); ++index) {
            const auto &page = staticScene->pages[index];
            contacts.staticSources(page, staticScene->placements[index].resident, [&](auto remember) {
                for (const uint32_t i : page->mediumInstances) {
                    const auto &entry = page->instances[i];
                    const auto &metadata = page->owners[i];
                    auto pose = glm::dmat4(1);
                    pose[3] = glm::dvec4(glm::dvec3(entry.origin), 1);
                    remember({4, entry.slot, 0}, metadata->mediumMesh, pose, entry.geometryOffset,
                             uint32_t(metadata->indices.size()));
                }
            });
        }
        if (logicalMetadata) staticScene->appendHeader(blasAccu, blasOffset, exactNames, collectNames);
        if (mcvr::profile::enabled())
            mcvr::profile::emit(mcvr::profile::frame, 5, "metadata.static-copy-avoided", staticScene->geometryCount,
                                staticScene->geometryCount *
                                    (5 * sizeof(uint64_t) + sizeof(vk::VertexFormat::InstanceAppearance)));
        profile.next("pt.prepare.static-instance-append");
        staticHistory = {uint32_t(blasIndex), uint32_t(staticScene->instanceCount)};
        staticOnDevice = staticHistory.y != 0;
        if (logicalMetadata) {
            staticScene->appendPackedInstances(lastObjToWorldMats, instanceBuilder.instances,
                                               instanceBuilder.instanceModels, instanceBuilder.owners);
        } else {
            instanceBuilder.owners.push_back(staticScene);
        }
        if (mcvr::profile::enabled())
            mcvr::profile::emit(mcvr::profile::frame, 5, "world.static.cpu-transform-rows",
                                staticOnDevice ? 0 : staticHistory.y, 0);
        blasAccu += uint32_t(staticScene->geometryCount);
        blasIndex += int(staticScene->instanceCount);
        profile.next("pt.prepare.external-metadata");
        for (const auto &chunk : sections.external) {
            const auto &metadata = chunk.metadata;
            framework->frameResourceRetainer().retain(metadata);
            glm::dmat4 objectToWorld = chunk.objectToWorld;
            const auto absoluteObjectToWorld = objectToWorld;
            addContacts({5, uint64_t(reinterpret_cast<uintptr_t>(chunk.identity.get())), 0}, metadata->mediumMesh,
                        objectToWorld, chunk.objectToSpace, chunk.contactSpace, false, blasAccu, chunk.geometryCount);
            objectToWorld = mcvr::space::worldToScene(objectToWorld, cameraPos);
            // An external slot may receive its first transform after geometry publication.
            motion.chunks.emplace(chunk.identity, objectToWorld);
            customHistory += chunk.custom;

            const auto transform = mcvr::space::affineRows<VkTransformMatrixKHR>(objectToWorld);
            const size_t firstGeometry = indexBufferAddrs.size();

            metadata->append(chunk.custom, metadataScratch.geometry, collectNames ? &exactNames : nullptr);
            if (sections.verify) {
                const auto &chunk1 = chunk.reference;
                if (metadata->partitions.empty() || metadata->groups.size() != chunk.geometryCount)
                    throw std::logic_error("Chunk scene cache TLAS/group mismatch");
                for (const auto &part : metadata->partitions) {
                    const auto sliceFlags = std::span<const uint32_t>(*chunk1->geometryMaterialFlags)
                                                .subspan(part.firstGeometry, part.geometryCount);
                    const mcvr::faces::ModelRules referenceFaces(sliceFlags);
                    if (part.faces.instanceFlags(transform) != referenceFaces.instanceFlags(transform))
                        throw std::logic_error("Chunk scene cache partition mismatch");
                    for (uint32_t j = 0; j < part.geometryCount; ++j) {
                        const uint32_t g = part.firstGeometry + j;
                        const auto k = firstGeometry + g;
                        auto expected = identityAppearance();
                        expected.materialFlags = referenceFaces.shaderFlags((*chunk1->geometryMaterialFlags)[g]);
                        const auto group = chunk1->geometryGroupNames && g < chunk1->geometryGroupNames->size() ?
                                               (*chunk1->geometryGroupNames)[g] :
                                               "default";
                        if (metadata->groups[g] != mcvr::hitgroups::intern(group) ||
                            mcvr::hitgroups::builtinPairOffset(metadata->groups[part.firstGeometry]) !=
                                mcvr::hitgroups::builtinPairOffset(group) ||
                            indexBufferAddrs[k] != (*chunk1->indexBufferAddresses)[g] ||
                            positionBufferAddrs[k] != (*chunk1->positionBufferAddresses)[g] ||
                            materialBufferAddrs[k] != (*chunk1->materialBufferAddresses)[g] ||
                            lastIndexBufferAddrs[k] != (chunk.custom ? (*chunk1->indexBufferAddresses)[g] : 0) ||
                            lastPositionBufferAddrs[k] != (chunk.custom ? (*chunk1->positionBufferAddresses)[g] : 0) ||
                            std::memcmp(&expected, &instanceAppearances[k], sizeof(expected)))
                            throw std::logic_error("Chunk scene cache geometry mismatch");
                    }
                }
                ++verified;
            }

            if (chunk.colourTarget.w != 0) {
                const auto localPlane =
                    glm::vec4(glm::transpose(absoluteObjectToWorld) * glm::dvec4(chunk.colourPlane));
                for (uint32_t j = 0; j < chunk.geometryCount; ++j) {
                    auto &appearance = instanceAppearances[firstGeometry + j];
                    appearance.sectionColourPlane = localPlane;
                    appearance.sectionColourTarget = chunk.colourTarget;
                }
            }
            const auto previousObjectToWorld =
                mcvr::previousChunkTransform(previousChunkTransformBatch, chunk.identity, objectToWorld, chunk.custom);
            if (sections.verify && !chunk.custom && previousObjectToWorld != objectToWorld)
                throw std::logic_error("Static chunk history must use its current camera-relative transform");
            glm::mat4 lastObjToWorldMat = glm::mat4(previousObjectToWorld);

            for (const auto &part : metadata->partitions) {
                const auto flags = part.instanceFlags(transform);
                const auto pair = mcvr::hitgroups::builtinPairOffset(metadata->groups[part.firstGeometry]);
                instanceBuilder.defineInstance(transform, blasIndex++, mcvr::abi::QUERY_WORLD, pair, flags, part.blas);
                lastObjToWorldMats.push_back(lastObjToWorldMat);
                blasOffset.push_back(blasAccu + part.firstGeometry);
            }
            blasAccu += chunk.geometryCount;
        }
        if (mcvr::profile::enabled()) {
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scene.cache-hit", cached, 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scene.cache-build", rebuilt, 0);
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.scene.custom-history", customHistory, 0);
        }
        if (sections.verify) {
            static std::atomic<uint64_t> verifiedFrames{0}, verifiedChunks{0};
            const auto chunkTotal = verifiedChunks.fetch_add(verified, std::memory_order_relaxed) + verified;
            const auto frameTotal = verifiedFrames.fetch_add(1, std::memory_order_relaxed) + 1;
            if (frameTotal == 1 || frameTotal % 300 == 0)
                mcvr::log::info("ChunkSceneCheck")
                    << "cache=1 frames=" << frameTotal << " checkedChunks=" << chunkTotal << " cached=" << cached
                    << " rebuilt=" << rebuilt << " customHistory=" << customHistory << std::endl;
        }
    }

    recordingUbo->lodGeometry = 0;
    profile.next("pt.prepare.voxy-metadata");
    if (const auto &tables = sections.lodTables) {
        auto &previous = motion.lod;
        std::map<std::pair<uint64_t, uint64_t>, mcvr::lod::HistoryEntry> current;
        static const bool verifyLodHistory = [] {
            const char *value = std::getenv("MCVR_LOD_HISTORY_VERIFY");
            return value && std::string_view(value) == "1";
        }();
        uint32_t movingHistoryChecked = 0;
        framework->frameResourceRetainer().retain(tables);
        if (const auto &held = tables->handoffNear) {
            for (const auto &page : held->pages) {
                const uint32_t pageGeometryBase = blasAccu;
                for (size_t i = 0; i < page->instances.size(); ++i) {
                    const auto &entry = page->instances[i];
                    const auto objectToWorld =
                        mcvr::space::worldOriginFloatLocal(glm::mat4(1), glm::dvec3(entry.origin), cameraPos);
                    const auto transform = mcvr::space::affineRows<VkTransformMatrixKHR>(objectToWorld);
                    instanceBuilder.defineInstance(transform, blasIndex, mcvr::abi::QUERY_WORLD,
                                                   page->packedInstances[i].instanceShaderBindingTableRecordOffset,
                                                   entry.flags, entry.blas);
                    lastObjToWorldMats.push_back(objectToWorld);
                    blasOffset.push_back(pageGeometryBase + entry.geometryOffset);
                    ++blasIndex;
                }
                for (const uint32_t i : page->mediumInstances) {
                    const auto &entry = page->instances[i];
                    const auto &metadata = page->owners[i];
                    auto contactPose = glm::dmat4(1);
                    contactPose[3] = glm::dvec4(glm::dvec3(entry.origin), 1);
                    addContacts({6, entry.slot, 0}, metadata->mediumMesh, contactPose, contactPose, 0, true,
                                pageGeometryBase + entry.geometryOffset, uint32_t(metadata->indices.size()));
                }
                if (collectNames) exactNames.insert(exactNames.end(), page->groups.begin(), page->groups.end());
                indexBufferAddrs.insert(indexBufferAddrs.end(), page->indices.begin(), page->indices.end());
                positionBufferAddrs.insert(positionBufferAddrs.end(), page->positions.begin(), page->positions.end());
                materialBufferAddrs.insert(materialBufferAddrs.end(), page->materials.begin(), page->materials.end());
                lastIndexBufferAddrs.insert(lastIndexBufferAddrs.end(), page->lastIndices.begin(),
                                            page->lastIndices.end());
                lastPositionBufferAddrs.insert(lastPositionBufferAddrs.end(), page->lastPositions.begin(),
                                               page->lastPositions.end());
                instanceAppearances.insert(instanceAppearances.end(), page->appearances.begin(),
                                           page->appearances.end());
                blasAccu += uint32_t(page->indices.size());
            }
        }
        // The immutable table owns these versions through GPU completion.
        for (const auto &section : tables->sections) {
            const auto &node = section.node;
            const auto objectToWorld =
                mcvr::space::worldOriginFloatLocal(glm::mat4(1), glm::dvec3(node->origin), cameraPos);
            const auto transform = mcvr::space::affineRows<VkTransformMatrixKHR>(objectToWorld);
            const auto flags = section.forceOpaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR :
                                                     VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
            instanceBuilder.defineInstance(transform, blasIndex, mcvr::abi::QUERY_WORLD,
                                           mcvr::hitgroups::builtinPairOffset(defaultGroup), flags, node->blas);
            if (collectNames) exactNames.push_back(defaultGroup);
            indexBufferAddrs.push_back(node->indices->buffer->bufferAddress());
            positionBufferAddrs.push_back(node->positions->bufferAddress());
            materialBufferAddrs.push_back(node->quads->bufferAddress());
            // Static records are inserted during upload; this cursor includes that directory.
            if (!recordingUbo->lodGeometry)
                recordingUbo->lodGeometry =
                    layout.geometry(blasAccu, originalStaticGeometryBase, uint32_t(staticScene->geometryCount)) + 1;
            const auto identity = std::make_pair(node->revision, node->positions->bufferAddress());
            const auto historyKey = std::make_pair(node->epoch, node->key);
            auto old = previous.find(historyKey);
            const bool hasPrevious = old != previous.end() && old->second.matches(identity);
            lastIndexBufferAddrs.push_back(hasPrevious ? node->indices->buffer->bufferAddress() : 0);
            lastPositionBufferAddrs.push_back(hasPrevious ? node->positions->bufferAddress() : 0);
            // Previous-scene positions are relative to the previous camera, not this frame's origin.
            lastObjToWorldMats.push_back(hasPrevious ? old->second.previousTransform(identity, objectToWorld) :
                                                       objectToWorld);
            if (verifyLodHistory && hasPrevious) {
                const auto *lastUbo = static_cast<const vk::Data::WorldUBO *>(
                    Renderer::instance().buffers()->lastWorldUniformBuffer()->mappedPtr());
                const auto expected = mcvr::space::worldOriginFloatLocal(glm::mat4(1), glm::dvec3(node->origin),
                                                                         glm::dvec3(lastUbo->cameraPos));
                for (int column = 0; column < 4; ++column)
                    if (glm::length(lastObjToWorldMats.back()[column] - expected[column]) > 1e-4f)
                        throw std::logic_error("LOD history is not relative to the previous shader camera");
                if (glm::length(cameraPos - glm::dvec3(lastUbo->cameraPos)) > 1e-5) ++movingHistoryChecked;
            }
            auto contactPose = glm::dmat4(1);
            contactPose[3] = glm::dvec4(glm::dvec3(node->origin), 1);
            addContacts({7, node->epoch, node->key}, node->contactBounds, contactPose, contactPose, 0, true, blasAccu,
                        1);
            auto appearance = identityAppearance();
            appearance.flags = mcvr::abi::APPEARANCE_LOD;
            appearance.overlay = {node->origin.x, node->origin.y};
            appearance.light = {node->origin.z, int(node->level)};
            // The LOD tag selects this union; surface-layer ownership remains null.
            appearance.lightSectionStart = uint32_t(tables->header->bufferAddress());
            appearance.lightSectionCount = uint32_t(tables->header->bufferAddress() >> 32);
            instanceAppearances.push_back(appearance);
            blasOffset.push_back(blasAccu++);
            ++blasIndex;
            current.emplace(historyKey, mcvr::lod::HistoryEntry{identity, objectToWorld});
        }
        previous = std::move(current);
        if (verifyLodHistory && movingHistoryChecked) {
            static std::atomic<uint64_t> movingFrames{0};
            if (movingFrames.fetch_add(1) % 60 == 0)
                mcvr::log::info("LodHistoryCheck")
                    << "moving-node-transforms=" << movingHistoryChecked << " previous-shader-camera=PASS" << std::endl;
        }
    }

    worldUniform.flush();

    if (verifyRigid) {
        mcvr::profile::Scope verification("pt.prepare.rigid-verify");
        size_t staticIndex = staticHistory.x;
        staticScene->eachInstance([&](const auto &page, size_t local) {
            const auto &packed = instanceBuilder.instances.at(staticIndex);
            for (int axis = 0; axis < 3; ++axis) {
                int32_t origin;
                std::memcpy(&origin, &packed.transform.matrix[axis][3], sizeof(origin));
                if (origin != page.instances[local].origin[axis])
                    throw std::logic_error("Static assembly input origin differs from its publication");
            }
            if (lastObjToWorldMats.at(staticIndex) != glm::mat4(1))
                throw std::logic_error("Unused static history must remain identity");
            ++staticIndex;
        });
        for (const auto &expected : rigidVerification) {
            const auto require = [&](bool agrees, const char *field) {
                if (!agrees)
                    throw std::logic_error("Rigid scene store mismatch: " + std::to_string(expected.key) + " " + field);
            };
            const auto &partitions = expected.model->blasPartitions;
            require(!partitions.empty() && partitions.front().blas == expected.model->blas, "primary BLAS");
            for (size_t p = 0; p < partitions.size(); ++p) {
                const auto &part = partitions[p];
                const auto slot = p ? expected.tail + p - 1 : expected.slot;
                const auto &instance = instanceBuilder.instances.at(slot);
                require(instance.instanceCustomIndex == slot &&
                            blasOffset.at(slot) == expected.base + part.firstGeometry,
                        "instance offset");
                require(std::memcmp(&instance.transform, &expected.transform, sizeof(instance.transform)) == 0, "pose");
                require(instance.mask == expected.mask && instance.flags == expected.flags, "mask and flags");
                require(instance.accelerationStructureReference == part.blas->blasDeviceAddress(), "BLAS");
                for (uint32_t g = 0; g < part.geometryCount; ++g) {
                    const auto group = expected.model->geometries.at(part.firstGeometry + g).group;
                    require(instance.instanceShaderBindingTableRecordOffset ==
                                mcvr::hitgroups::builtinPairOffset(group),
                            "SBT pair");
                }
                require(lastObjToWorldMats.at(slot) == expected.previous, "history pose");
            }
            for (uint32_t part = 0; part < expected.model->geometries.size(); ++part) {
                const auto &geometry = expected.model->geometries[part];
                const auto row = expected.base + part;
                const auto index = expected.resident ? row : row - reservedRigidRecords;
                const auto verifyAddresses = [&](const auto &columns) {
                    require(columns.indices.at(index) == geometry.index &&
                                columns.positions.at(index) == geometry.position &&
                                columns.materials.at(index) == geometry.material,
                            "geometry buffers");
                    require(columns.lastIndices.at(index) == (expected.indexHistory ? geometry.index : 0) &&
                                columns.lastPositions.at(index) == (expected.positionHistory ? geometry.position : 0),
                            "history buffers");
                };
                require(exactNames.at(row) == geometry.group, "SBT geometry");
                if (expected.resident)
                    verifyAddresses(rigidColumns.geometry);
                else
                    verifyAddresses(metadataScratch.geometry);
                const auto &actual =
                    expected.resident ? rigidColumns.geometry.appearances.at(index) : instanceAppearances.at(index);
                require(std::memcmp(&actual, &expected.appearances[part], sizeof(actual)) == 0, "appearance");
            }
        }
        struct VerifyWork {
            std::atomic<uint64_t> frames{0}, nonEmpty{0}, spaces{0}, geometry{0}, appearance{0};
        };
        static VerifyWork verified[2];
        auto &work = verified[scene != nullptr];
        const auto geometry = work.geometry.fetch_add(rigidGeometryRows, std::memory_order_relaxed) + rigidGeometryRows;
        const auto appearance =
            work.appearance.fetch_add(rigidAppearanceRows, std::memory_order_relaxed) + rigidAppearanceRows;
        const auto nonEmpty =
            work.nonEmpty.fetch_add(!rigidVerification.empty(), std::memory_order_relaxed) + !rigidVerification.empty();
        const auto spaces = work.spaces.fetch_add(verifiedSpace, std::memory_order_relaxed) + verifiedSpace;
        const auto frames = work.frames.fetch_add(1, std::memory_order_relaxed) + 1;
        if (frames % 60 == 0)
            mcvr::log::info("SceneStore")
                << "verify view=" << (scene ? "auxiliary" : "main") << " frames=" << frames << " nonempty=" << nonEmpty
                << " spaces=" << spaces << " geometry=" << geometry << " appearance=" << appearance << " at="
                << std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count()
                << std::endl;
        if (mcvr::profile::enabled())
            mcvr::profile::emit(mcvr::profile::frame, 5, "scene.store.rigid-verified", rigidVerification.size(), 0);
    }
    const uint32_t staticGeometryCount = uint32_t(staticScene->geometryCount);
    const auto residentGeometry = [&](uint32_t logical) {
        if (logical >= originalStaticGeometryBase && logical - originalStaticGeometryBase < staticGeometryCount)
            return staticScene->residentGeometry(logical - originalStaticGeometryBase);
        return layout.geometry(logical, originalStaticGeometryBase, staticGeometryCount);
    };
    const uint32_t partitionedGeometryCount = layout.staticGeometries + blasAccu - staticGeometryCount;
    for (const auto &contact : pendingContacts)
        contacts.scene.add(contact.key, contact.mesh, contact.pose, contact.local, contact.space, contact.fixed,
                           residentGeometry(contact.base), contact.count);
    profile.next("pt.prepare.medium-contacts");
    constexpr auto contactUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    const auto contactBarrier = [&](const auto &buffer, VkPipelineStageFlags2 sourceStage, VkAccessFlags2 sourceAccess,
                                    VkPipelineStageFlags2 targetStage, VkAccessFlags2 targetAccess) {
        worldCommandBuffer->barriersBufferImage({{.srcStageMask = sourceStage,
                                                  .srcAccessMask = sourceAccess,
                                                  .dstStageMask = targetStage,
                                                  .dstAccessMask = targetAccess,
                                                  .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                                  .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                                  .buffer = buffer}},
                                                {});
    };
    const auto exposeContacts = [&](const auto &buffer) {
        contactBarrier(buffer, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT);
    };
    {
        mcvr::profile::Phases contactsProfile("pt.medium.contact-pairs");
        contacts.publish(
            partitionedGeometryCount,
            [&](std::span<const std::byte> bytes) {
                mcvr::profile::Scope upload("pt.medium.buffer-upload");
                auto buffer = vk::DeviceLocalBuffer::create(vma, device, false, bytes.size(), contactUsage);
                buffer->writeToStagingBuffer(
                    [&](void *destination, size_t) { std::memcpy(destination, bytes.data(), bytes.size()); });
                buffer->uploadToBuffer(worldCommandBuffer);
                exposeContacts(buffer);
                return buffer;
            },
            [&](const auto &buffer) { framework->frameResourceRetainer().retain(buffer); },
            [&](std::span<const mcvr::medium::Filter> directory, const std::shared_ptr<vk::DeviceLocalBuffer> &reusable,
                std::span<const ContactPublication::Range> ranges) {
                auto buffer = reusable;
                if (!buffer) {
                    mcvr::profile::Scope allocation("pt.medium.directory-allocation");
                    const auto capacity = std::bit_ceil(std::max<size_t>(directory.size_bytes(), 4096));
                    buffer = vk::DeviceLocalBuffer::create(vma, device, false, capacity, contactUsage);
                    if (mcvr::profile::enabled())
                        mcvr::profile::emit(mcvr::profile::frame, 5, "medium.directory.allocation", 1, capacity);
                }
                // Each descriptor is an actual staging-to-device copy. Its size is
                // the sole source of transport telemetry, including a cold allocation.
                const auto plan = vk::stagedCopies(ranges, sizeof(mcvr::medium::Filter));
                const auto &copies = plan.regions;
                const auto staged = plan.bytes;
                if (staged) {
                    buffer->writeToStagingBuffer(staged, [&](void *destination, size_t) {
                        for (const auto &copy : copies)
                            std::memcpy(static_cast<std::byte *>(destination) + copy.srcOffset,
                                        reinterpret_cast<const std::byte *>(directory.data()) + copy.dstOffset,
                                        copy.size);
                    });
                }
                const auto submitted = vk::recordStagedCopies(*buffer, worldCommandBuffer->vkCommandBuffer(), copies);
                framework->frameResourceRetainer().retain(buffer);
                if (submitted) exposeContacts(buffer);
                return ContactPublication::DirectoryTransfer{buffer, submitted, 0};
            },
            [&](const char *name) { contactsProfile.next(name); });
    }
    profile.next("pt.prepare.instance-layout");
    mediumContactBuffer = contacts.directoryBuffer;
    if (mcvr::profile::enabled()) {
        mcvr::profile::emit(mcvr::profile::frame, 5, "medium.directory.shared-upload", contacts.transportBytes != 0,
                            contacts.transportBytes);
        mcvr::profile::emit(mcvr::profile::frame, 5, "medium.proof.publications", contacts.prepared, contacts.gpuBytes);
        mcvr::profile::emit(mcvr::profile::frame, 5, "medium.proof.cpu-resident", contacts.scene.sources().size(),
                            contacts.cpuBytes);
        mcvr::profile::emit(mcvr::profile::frame, 5, "medium.directory.host-upload", contacts.directoryRows,
                            contacts.uploadedBytes);
        mcvr::profile::emit(mcvr::profile::frame, 5, "medium.directory.gpu-copy", 0, contacts.copiedBytes);
        mcvr::profile::emit(mcvr::profile::frame, 5, "medium.directory.compared-rows", contacts.comparedRows, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "medium.proof.lifetime-visits", contacts.scene.lifetimeVisits, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "medium.proof.settling-visits", contacts.scene.settlingVisits, 0);
        if (mcvr::profile::frame % 60 == 0)
            mcvr::profile::emit(mcvr::profile::frame, 5, "medium.proof.cpu-mesh", contacts.scene.pairs().size(),
                                contacts.scene.meshBytes());
    }
    const uint32_t insertedRows = logicalMetadata ? 0u : staticHistory.y;
    const auto totalInstances = instanceBuilder.instances.size() + insertedRows;
    if (totalInstances != size_t(blasIndex) || totalInstances > (1u << 24u))
        throw std::logic_error("Invalid TLAS instance layout");
    if (collectNames && exactNames.size() != blasAccu) throw std::logic_error("Incomplete named geometry layout");
    profile.next("pt.prepare.tlas-build-record");
    namedInput.reset();
    if (captureLayout) {
        auto input = std::make_shared<mcvr::NamedSceneInput>();
        input->names = std::move(exactNames);
        input->owners = instanceBuilder.owners;
        input->instances.reserve(instanceBuilder.instances.size());
        for (size_t index = 0; index < instanceBuilder.instances.size(); ++index) {
            auto value = instanceBuilder.instances[index];
            if (!value.accelerationStructureReference) continue;
            const auto model = instanceBuilder.instanceModels[index]->shared_from_this();
            const auto count = model->sourceGeometries.size();
            const auto first = blasOffset.at(index);
            if (first > input->names.size() || !count || count > input->names.size() - first)
                throw std::logic_error("Incomplete named scene geometry");
            if (staticOnDevice && index >= staticHistory.x && index < size_t(staticHistory.x) + staticHistory.y) {
                for (int axis = 0; axis < 3; ++axis) {
                    int32_t origin;
                    std::memcpy(&origin, &value.transform.matrix[axis][3], sizeof(origin));
                    value.transform.matrix[axis][3] = float(double(origin) - cameraPos[axis]);
                }
            }
            value.instanceCustomIndex = uint32_t(index);
            input->instances.push_back(
                {value, model, residentGeometry(first), lastObjToWorldMats[index], first, uint32_t(count)});
        }
        namedInput = std::move(input);
    }
    if (mcvr::profile::enabled()) {
        const auto scratchBytes = metadataScratch.capacityBytes();
        mcvr::profile::emit(mcvr::profile::frame, 5, "metadata.cpu-capacity-growth",
                            scratchBytes > previousScratchBytes,
                            scratchBytes > previousScratchBytes ? scratchBytes - previousScratchBytes : 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "world.tlas.instances", totalInstances, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "world.tlas.geometries", blasAccu, 0);
    }
    if (!totalInstances) {
        framework->frameResourceRetainer().retain(previousTlasBuilder);
        framework->frameResourceRetainer().retain(previousTlas);
        tlas = nullptr;
        tlasRecordedFrame = 0;
        metadataTables = {};
        metadataLayout = {};
        return;
    }

    const uint32_t hostStaticCount = staticHistory.y - insertedRows;
    for (size_t index = 0; index < instanceBuilder.instances.size(); ++index) {
        auto &instance = instanceBuilder.instances[index];
        if (index < staticHistory.x || index >= size_t(staticHistory.x) + hostStaticCount) {
            for (int axis = 0; axis < 3; ++axis) instance.transform.matrix[axis][3] += cameraOffset[axis];
        }
        instance.instanceCustomIndex = layout.instance(uint32_t(index), staticHistory.x, hostStaticCount);
    }
    if (staticOnDevice) {
        assembledStaticScene = staticScene;
        staticAssemblyCamera = referenceOrigin;
        staticAssemblyBase = staticHistory.x;
    }
    const bool sameStaticAssembly =
        previousAssemblyCamera == staticAssemblyCamera &&
        (!staticOnDevice || (previousAssemblyScene == staticScene && previousAssemblyBase == staticAssemblyBase));
    // Only the entity and rigid producers can publish QUERY_PRIORITY. Chunks,
    // generated static instances, and distant terrain use QUERY_WORLD.
    mayContainPriorityInstances = scene != nullptr || hasPriorityInstances;
    if (scene && scene->batchTlas) {
        framework->frameResourceRetainer().retain(previousTlasBuilder);
        framework->frameResourceRetainer().retain(previousTlas);
        tlas = scene->batchTlas;
        // The shared scene owns the recorded build. This unfinished builder is
        // not a reusable TLAS publication on a subsequent ordinary frame.
        tlasRecordedFrame = 0;
    } else if (!scene && previousTlas && previousTlasBuilder && sameStaticAssembly &&
               mcvr::sameInstanceContent(instanceBuilder.instances, instanceBuilder.instanceModels,
                                         previousTlasBuilder->beginInstanceBuilder().instances,
                                         previousTlasBuilder->beginInstanceBuilder().instanceModels)) {
        tlas = std::move(previousTlas);
        tlasBuilder = std::move(previousTlasBuilder);
        tlasRecordedFrame = context->frameSerial;
        if (mcvr::profile::enabled()) mcvr::profile::emit(mcvr::profile::frame, 5, "world.tlas.reuse", 1, 0);
    } else {
        const auto tlasStamp = SceneRecordingScope::active() ?
                                   -1 :
                                   context->auditGpu.begin(worldCommandBuffer->vkCommandBuffer(), "tlas-build-gpu");
        constexpr VkBufferUsageFlags historyUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        const VkBufferUsageFlags fullInstanceUsage =
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | historyUsage;
        const bool completedExclusiveTlas = !scene && !SceneRecordingScope::active() && context->frameSerial != 0 &&
                                            tlasRecordedFrame != context->frameSerial && previousTlasBuilder &&
                                            previousTlasBuilder.use_count() == 1 && lastPublishedScene.expired() &&
                                            (!previousTlas || previousTlas.use_count() <= 2);
        if (completedExclusiveTlas) {
            frameBuilder->adoptStorageFrom(*previousTlasBuilder, fullInstanceUsage);
        } else {
            framework->frameResourceRetainer().retain(previousTlasBuilder);
            framework->frameResourceRetainer().retain(previousTlas);
        }
        bool staticReady = false;
        if (insertedRows) {
            const bool kept = instanceBuilder.reserveInput(device, vma, totalInstances, historyUsage, !scene);
            // Only a completed, exclusive buffer can retain the translated rows in place.
            // The same publication at another camera origin must start from integer origins again.
            staticReady = kept && completedExclusiveTlas && sameStaticAssembly;
            const auto &buffer = instanceBuilder.instanceBuffer;
            const auto dynamic = std::span(instanceBuilder.instances);
            if (staticReady) {
                if (!dynamic.empty()) {
                    buffer->uploadToStagingBuffer(dynamic.data(), dynamic.size_bytes(), 0);
                    buffer->uploadToBuffer(worldCommandBuffer->vkCommandBuffer(),
                                           staticScene->dynamicRanges(staticHistory.x, dynamic.size()));
                }
            } else {
                buffer->writeToStagingBuffer(totalInstances * sizeof(VkAccelerationStructureInstanceKHR),
                                             [&](void *target, size_t bytes) {
                                                 staticScene->stageInstances({static_cast<std::byte *>(target), bytes},
                                                                             dynamic, staticHistory.x);
                                             });
            }
            frameBuilder->useGpuInstances(buffer, uint32_t(totalInstances));
            tlasBuilder = frameBuilder;
        } else {
            tlasBuilder = instanceBuilder.endInstanceBuilder(device, vma, historyUsage, !scene);
        }
        if (mcvr::profile::enabled()) {
            const auto uploaded = staticReady ? instanceBuilder.instances.size() : totalInstances;
            mcvr::profile::emit(mcvr::profile::frame, 5, "world.tlas.host-upload", uploaded,
                                uploaded * sizeof(VkAccelerationStructureInstanceKHR));
        }
        tlasBuilder->defineBuildProperty(VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR);
        tlasBuilder->querySizeInfo(device)->allocateBuffers(physicalDevice, device, vma, !scene);
        if (staticOnDevice && !staticReady)
            assembleStaticInstances(staticScene, staticHistory.x, referenceOrigin, instanceBuilder.instanceBuffer);
        tlas = tlasBuilder->buildAndSubmit(device, worldCommandBuffer, staticOnDevice,
                                           completedExclusiveTlas ? previousTlas : nullptr);
        if (completedExclusiveTlas && previousTlas && tlas != previousTlas) {
            framework->frameResourceRetainer().retain(previousTlas);
        }
        tlasRecordedFrame = context->frameSerial;
        context->auditGpu.end(worldCommandBuffer->vkCommandBuffer(), tlasStamp);
        if (mcvr::profile::enabled()) mcvr::profile::emit(mcvr::profile::frame, 5, "world.tlas.build", 1, 0);

        if (scene) {
            scene->batchTlas = tlas;
            ++scene->batchTlasBuilds;
        }
    }

    worldCommandBuffer->barriersMemory({vk::CommandBuffer::MemoryBarrier{
        .srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
    }});

    profile.next("pt.prepare.metadata-upload");
    auto &sampleKeys = metadataScratch.sampleKeys;
    glm::uvec2 staticSampleBase{};
    {
        // Resident sources keep their stochastic sequence when geometry slots move.
        // Transient sources keep the legacy dense sequence.
        sampleKeys.resize(blasOffset.size(), glm::uvec2(UINT32_MAX));
        uint32_t logicalInstance = 0, logicalGeometry = 0;
        const auto sample = [&](uint32_t slot, uint32_t geometries) {
            const auto row =
                !logicalMetadata && slot >= staticHistory.x + staticHistory.y ? slot - staticHistory.y : slot;
            sampleKeys[row] = {logicalInstance++, logicalGeometry};
            logicalGeometry += geometries;
        };
        const auto sampleDense = [&](uint32_t first, uint32_t end) {
            for (uint32_t i = first; i < end; ++i) {
                if (staticHistory.y && i == staticHistory.x) {
                    staticSampleBase = {logicalInstance, logicalGeometry};
                    if (!logicalMetadata) {
                        logicalInstance += staticHistory.y;
                        logicalGeometry += staticGeometryCount;
                        i += staticHistory.y - 1;
                        continue;
                    }
                }
                const auto *model = instanceBuilder.instanceModels[i < staticHistory.x ? i : i - insertedRows];
                sample(i, model ? uint32_t(model->sourceGeometries.size()) : 0);
            }
        };
        sampleDense(reservedRigidSlots, rigidStart);
        glm::uvec2 logicalKey{};
        for (const auto &draw : rigidSampleOrder) {
            if (draw.w == 0) logicalKey = {logicalInstance++, logicalGeometry};
            sampleKeys[draw.x] =
                draw.z == UINT32_MAX ? logicalKey + glm::uvec2(0, draw.w) : glm::uvec2(draw.z, draw.z + draw.w);
            logicalGeometry += draw.y;
        }
        sampleDense(rigidEnd, uint32_t(totalInstances));
    }
    const glm::uvec2 sourceStaticHistory = logicalMetadata ? staticHistory : glm::uvec2(0);
    const mcvr::ScenePartitions parts{.chunks = staticScene,
                                      .rigid = rigidColumns.publish(),
                                      .reserved = layout,
                                      .hostStaticRows = sourceStaticHistory,
                                      .staticSampleBase = staticSampleBase,
                                      .packHistory = true};
#ifdef MCVR_BUILD_SCENE_REPLAY
    if (tlasBuilder && recordFrame) {
        std::vector<mcvr::medium::Filter> capturedContacts(blasAccu);
        for (uint32_t geometry = 0; geometry < blasAccu; ++geometry)
            capturedContacts[geometry] = contacts.directory.at(residentGeometry(geometry));
        mcvr::replay::capture(worldCommandBuffer,
                              {*namedInput, metadataScratch.view(), parts, staticGeometryPrefix,
                               std::as_bytes(std::span(capturedContacts)), sections.recordedLights});
    }
#endif
    const auto remapOffsets = [&](auto values) {
        for (auto &offset : values) offset = layout.geometry(offset, originalStaticGeometryBase, staticGeometryCount);
    };
    remapOffsets(std::span(blasOffset).first(sourceStaticHistory.x));
    remapOffsets(std::span(blasOffset).subspan(size_t(sourceStaticHistory.x) + sourceStaticHistory.y));
    uploadMetadata(metadataScratch.view(), parts);
    profile.next("pt.prepare.cleanup");
}
