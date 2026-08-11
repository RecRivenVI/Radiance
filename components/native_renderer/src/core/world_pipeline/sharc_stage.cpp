#include "core/world_pipeline/sharc_stage.hpp"

#include "core/diagnostics/frame_profile.hpp"
#include "core/failure_state.hpp"
#include "core/logging.hpp"
#include "core/world_pipeline/scene_origin.hpp"
#include "core/world_pipeline/scene_service.hpp"
#include "core/world_pipeline/primary_hit_stage.hpp"
#include "core/render/buffers.hpp"
#include "core/render/path_tracing_scene.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/render/scene_scope.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iomanip>

namespace mcvr::world {

bool SharcStage::activeResolveEnabled() {
    static const bool enabled = [] {
#ifdef MCVR_BUILD_SCENE_REPLAY
        if (const auto *groups = std::getenv("RADIANCE_REPLAY_SHARC_RESOLVE_GROUPS"); groups && *groups) {
            return false;
        }
#endif
        const auto *value = std::getenv("RADIANCE_SHARC_PAGES");
        return value == nullptr || std::string_view(value) != "0";
    }();
    return enabled;
}

StageIOContract SharcStage::ioContract() {
    return {
        .name = "sharc_stage",
        .reads = {"trans_lut", "sky_cube", "volumetric_cloud_*"},
        .writes = {"sharc_hash_entries", "sharc_accumulation", "sharc_resolved"},
        .gpuSpanLabel = "sharc-update-gpu / sharc-resolve-gpu",
    };
}

void SharcStage::init(const std::shared_ptr<Framework> &framework,
                      const WorldResources &resources,
                      const BuiltInWorldOptions &options) {
    preClose();
    framework_ = framework;
    enabled_ = options.useSharc;
    activeResolve_ = activeResolveEnabled();
    prevCameraPos_ = glm::dvec3(0.0);
    gridOrigin_.reset();
    sharcFrameIndex_ = 0;
    isFirstFrame_ = true;
    if (!enabled_) { return; }

    auto device = framework->device();
    auto vma = framework->vma();
    const uint32_t frameCount = resources.frameCount();

    configBuffers_.resize(frameCount);
    audits_.resize(frameCount);

    const VkBufferUsageFlags storageUsage =
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    hashEntriesBuffer_ =
        vk::DeviceLocalBuffer::create(vma, device, false, static_cast<size_t>(kCapacity) * sizeof(uint64_t),
                                      storageUsage, 0, VMA_MEMORY_USAGE_GPU_ONLY);
    const VkDeviceSize lockBytes =
        activeResolve_ ? sizeof(VkDispatchIndirectCommand) + sizeof(uint32_t) * (kResolvePageWords + kResolveGroups) :
                         static_cast<VkDeviceSize>(kCapacity) * sizeof(uint32_t);
    const VkBufferUsageFlags lockUsage = storageUsage | (activeResolve_ ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : 0u);
    lockBuffer_ = vk::DeviceLocalBuffer::create(vma, device, false, lockBytes, lockUsage, 0, VMA_MEMORY_USAGE_GPU_ONLY);
    accumulationBuffer_ =
        vk::DeviceLocalBuffer::create(vma, device, false, static_cast<size_t>(kCapacity) * sizeof(uint32_t) * 4,
                                      storageUsage, 0, VMA_MEMORY_USAGE_GPU_ONLY);
    resolvedBuffer_ =
        vk::DeviceLocalBuffer::create(vma, device, false, static_cast<size_t>(kCapacity) * sizeof(uint32_t) * 4,
                                      storageUsage, 0, VMA_MEMORY_USAGE_GPU_ONLY);

    if (clearStorage() != VK_SUCCESS) { return; }

    for (uint32_t f = 0; f < frameCount; ++f) {
        configBuffers_[f] =
            vk::HostVisibleBuffer::create(vma, device, sizeof(SharcConfigData), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        auto table = resources.descriptorTable(f);
        table->bindBuffer(configBuffers_[f], 4, 0);
        table->bindBuffer(hashEntriesBuffer_, 4, 1);
        table->bindBuffer(accumulationBuffer_, 4, 2);
        table->bindBuffer(resolvedBuffer_, 4, 3);
        table->bindBuffer(lockBuffer_, 4, 4);
    }
}

void SharcStage::appendShaderRequests(const BuiltInWorldOptions &options,
                                      const std::unordered_map<std::string, std::string> &worldExtraDefines,
                                      std::vector<CompiledShaderRequest> &outRequests) const {
    if (!enabled_) { return; }

    const auto missSpecs = PrimaryHitStage::defaultMissShaders(options.packRoot);
    const auto hitSpecs = PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::World);
    auto hitDefines = worldExtraDefines;
    hitDefines["VPT_SECONDARY_ONLY"] = "1";
    hitDefines["VPT_SKIP_MEDIUM_CONTACT"] = "1";
#ifdef MCVR_BUILD_SCENE_REPLAY
    if (const auto *profile = std::getenv("RADIANCE_REPLAY_SHARC_SECONDARY");
        profile && profile[0] == '0' && profile[1] == '\0') {
        hitDefines.erase("VPT_SECONDARY_ONLY");
    }
#endif
    PrimaryHitStage::appendRtShaderRequests(missSpecs, hitSpecs, hitDefines, outRequests);

    auto updateDefs = worldExtraDefines;
    updateDefs["VPT_OUTPUT_WRITE_MASK"] = "1";
    updateDefs["USE_SHARC"] = "1";
    updateDefs["SHARC_UPDATE"] = "1";
    updateDefs["MCVR_SHARC_AUDIT"] = mcvr::diagnostics::SharcAudit::enabled() ? "1" : "0";
    if (activeResolve_) { updateDefs["RADIANCE_SHARC_ACTIVE_RESOLVE"] = "1"; }

    outRequests.push_back({
        .absolutePath = options.packRoot / "world/world.rgen",
        .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        .localDefines = updateDefs,
    });

    auto resolveDefs = std::move(updateDefs);
    outRequests.push_back({
        .absolutePath = options.packRoot / "sharc_resolve.comp",
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
        .localDefines = resolveDefs,
    });
    if (activeResolve_) {
        resolveDefs["RADIANCE_SHARC_COMPACT_PAGES"] = "1";
        outRequests.push_back({
            .absolutePath = options.packRoot / "sharc_resolve.comp",
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .localDefines = std::move(resolveDefs),
        });
    }
}

void SharcStage::buildPipelines(const std::shared_ptr<Framework> &framework,
                                const WorldResources &resources,
                                const BuiltInWorldOptions &options,
                                const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                                size_t &shaderOffset) {
    if (!enabled_) { return; }

    const auto missSpecs = PrimaryHitStage::defaultMissShaders(options.packRoot);
    const auto hitSpecs = PrimaryHitStage::defaultHitGroups(options.packRoot, PrimaryHitStage::HitGroupVariant::World);
    const size_t hitMissCount = PrimaryHitStage::rtHitMissShaderCount(missSpecs, hitSpecs);
    const size_t rgenIdx = shaderOffset + hitMissCount;
    const size_t resolveIdx = rgenIdx + 1;

    const auto layoutTable = resources.descriptorTable(0);
    updatePass_ = PrimaryHitStage::finalizeRtPassPipeline(framework, layoutTable, "world(sharc_update)", missSpecs,
                                                          hitSpecs, compiledShaders[rgenIdx], compiledShaders,
                                                          shaderOffset, resources.frameCount(), true);
    // Advance past rgen shader
    ++shaderOffset;
    if (shaderOffset != resolveIdx) { shaderOffset = resolveIdx; }

    auto device = framework->device();
    resolvePipeline_ = vk::ComputePipelineBuilder{}
                           .defineShader(compiledShaders[shaderOffset++])
                           .definePipelineLayout(layoutTable)
                           .build(device);
    if (activeResolve_) {
        compactPipeline_ = vk::ComputePipelineBuilder{}
                               .defineShader(compiledShaders[shaderOffset++])
                               .definePipelineLayout(layoutTable)
                               .build(device);
    }
}

void SharcStage::resetAuditSlot(uint32_t frameIndex) {
    if (frameIndex < audits_.size()) { audits_[frameIndex].reset(); }
}

VkResult SharcStage::clearStorage() {
    if (!enabled_ || hashEntriesBuffer_ == nullptr || lockBuffer_ == nullptr || accumulationBuffer_ == nullptr ||
        resolvedBuffer_ == nullptr) {
        return VK_SUCCESS;
    }

    auto framework = framework_.lock();
    auto device = framework->device();
    auto pool = vk::CommandPool::create(framework->physicalDevice(), device);
    auto cmd = vk::CommandBuffer::create(device, pool);
    cmd->begin(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
    recordClearStorage(cmd);
    cmd->end();
    const VkResult result = cmd->submitMainQueueIndividual(device);
    if (result != VK_SUCCESS) { return framework->recordFailure(result, "vkQueueSubmit(SHARC clear)"); }
    return framework->waitRenderQueueIdle();
}

void SharcStage::recordClearStorage(const std::shared_ptr<vk::CommandBuffer> &cmd) {
    constexpr auto stages = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                            VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    constexpr auto accesses = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                              VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
    cmd->barriersMemory({{.srcStageMask = stages,
                          .srcAccessMask = accesses,
                          .dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                          .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT}});
    for (const auto &buffer : {hashEntriesBuffer_, lockBuffer_, accumulationBuffer_, resolvedBuffer_}) {
        vkCmdFillBuffer(cmd->vkCommandBuffer(), buffer->vkBuffer(), 0, VK_WHOLE_SIZE, 0);
    }
    cmd->barriersMemory({{.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                          .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          .dstStageMask = stages,
                          .dstAccessMask = accesses}});
}

void SharcStage::updateConfig(const StageFrameContext &frame, const BuiltInWorldOptions &options) {
    const auto *worldUbo = reinterpret_cast<const vk::Data::WorldUBO *>(frame.snapshot->worldUniform->mappedPtr());
    if (worldUbo == nullptr) { return; }

    const glm::dvec3 currentCameraPos(worldUbo->cameraPos.x, worldUbo->cameraPos.y, worldUbo->cameraPos.z);
    // The finest SHaRC voxel is 2 / sceneScale and the grid key has 17 signed bits per axis.
    // Leave half of that range available to samples around the camera.
    const auto nearLimit = glm::dvec3(std::min(1024.0, 65536.0 / options.sharcSceneScale));
    const auto oldOrigin = gridOrigin_;
    if (gridOrigin_ || glm::any(glm::greaterThan(glm::abs(currentCameraPos), nearLimit))) {
        gridOrigin_ = sceneOrigin(currentCameraPos, gridOrigin_);
    }
    if (isFirstFrame_ || gridOrigin_ != oldOrigin) {
        if (!isFirstFrame_) recordClearStorage(frame.commandBuffer);
        if (gridOrigin_ && std::getenv("RADIANCE_SHARC_ORIGIN_TRACE")) {
            mcvr::log::info("SharcOrigin")
                << std::setprecision(17) << "camera=" << currentCameraPos.x << ',' << currentCameraPos.y << ','
                << currentCameraPos.z << " origin=" << gridOrigin_->x << ',' << gridOrigin_->y << ',' << gridOrigin_->z
                << " cacheReset=" << !isFirstFrame_;
        }
        prevCameraPos_ = currentCameraPos;
        sharcFrameIndex_ = 0;
        isFirstFrame_ = false;
    }

    auto splitAddress = [](VkDeviceAddress address) {
        return std::array<uint32_t, 2>{static_cast<uint32_t>(address & 0xFFFFFFFFu),
                                       static_cast<uint32_t>((address >> 32) & 0xFFFFFFFFu)};
    };

    SharcConfigData config{};
    const auto h = splitAddress(hashEntriesBuffer_->bufferAddress());
    const auto l = splitAddress(lockBuffer_->bufferAddress());
    const auto a = splitAddress(accumulationBuffer_->bufferAddress());
    const auto r = splitAddress(resolvedBuffer_->bufferAddress());
    config.hashEntriesAddress[0] = h[0];
    config.hashEntriesAddress[1] = h[1];
    config.lockAddress[0] = l[0];
    config.lockAddress[1] = l[1];
    config.accumulationAddress[0] = a[0];
    config.accumulationAddress[1] = a[1];
    config.resolvedAddress[0] = r[0];
    config.resolvedAddress[1] = r[1];
    const auto origin = gridOrigin_.value_or(glm::dvec3(0.0));
    config.cameraPosition = glm::vec4(glm::vec3(currentCameraPos - origin), gridOrigin_ ? 1.0f : 0.0f);
    config.cameraPositionPrev = glm::vec4(glm::vec3(prevCameraPos_ - origin), 0.0f);
    config.sceneScale = options.sharcSceneScale;
    config.radianceScale = 1000.0f;
    config.accumulationFrameNum = options.sharcAccumulationFrameNum;
    config.staleFrameNumMax = options.sharcStaleFrameNumMax;
    config.capacity = kCapacity;
    config.frameIndex = sharcFrameIndex_;
    config.enableAntiFireflyFilter = 1;
    config.useLockBuffer = 0;
    config.debugMode = options.sharcDebugMode;
    config.updateDownsampleFactor = options.sharcUpdateDownsampleFactor;
    if (mcvr::diagnostics::SharcAudit::enabled() && mcvr::profile::enabled() && !SceneRecordingScope::active()) {
        auto audit = mcvr::diagnostics::SharcAudit::create(frame.framework);
        const auto addr = splitAddress(audit->buffer->bufferAddress());
        config.auditAddress[0] = addr[0];
        config.auditAddress[1] = addr[1];
        audits_[frame.frameIndex] = std::move(audit);
    }

    configBuffers_[frame.frameIndex]->uploadToBuffer(&config);
    prevCameraPos_ = currentCameraPos;
    sharcFrameIndex_++;
}

void SharcStage::recordUpdateAndResolve(const StageFrameContext &frame,
                                        const WorldResources &resources,
                                        const BuiltInWorldOptions &options) {
    if (!enabled_) { return; }
    mcvr::profile::Scope profile("pt.pass-sharc");
    const auto &scene = frame.snapshot->pathTracing;
    if (!scene || !scene->tlas || updatePass_.pipeline == nullptr || resolvePipeline_ == nullptr) { return; }

    auto cmd = frame.commandBuffer;
    const uint32_t f = frame.frameIndex;
    scene->setupHitGroupSbt(updatePass_.hitGroupNameToIndex, updatePass_.fallbackHitGroupIndex,
                            updatePass_.shadowHitGroupIndex, updatePass_.hitGroupLayouts.at(f), cmd,
                            updatePass_.sbts.at(f), nullptr, "world");

    updateConfig(frame, options);
    frame.descriptorTable->bindBuffer(configBuffers_[f], 4, 0);

    const auto vkCmd = cmd->vkCommandBuffer();
    if (compactPipeline_) {
        cmd->barriersBufferImage(
            {{
                .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                                 VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                .srcQueueFamilyIndex = frame.mainQueueIndex,
                .dstQueueFamilyIndex = frame.mainQueueIndex,
                .buffer = lockBuffer_,
            }},
            {});
        const VkDispatchIndirectCommand reset{0, 1, 1};
        vkCmdUpdateBuffer(vkCmd, lockBuffer_->vkBuffer(), 0, sizeof(reset), &reset);
    }

    resources.transition(frame,
                         {WorldResourceId::TransLut, WorldResourceId::SkyCube, WorldResourceId::CloudBasicNoise,
                          WorldResourceId::CloudDetailNoise, WorldResourceId::CloudWeather, WorldResourceId::CloudCurl,
                          WorldResourceId::CloudCoverageNoise},
                         {WorldResourceId::PostStarCloudTransmittance,
                          WorldResourceId::MaterialState,
                          WorldResourceId::OutRadiance,
                          WorldResourceId::OutDiffuseAlbedoMetallic,
                          WorldResourceId::OutSpecularAlbedo,
                          WorldResourceId::OutNormalRoughness,
                          WorldResourceId::OutMotionVector,
                          WorldResourceId::OutLinearDepth,
                          WorldResourceId::OutSpecularHitDepth,
                          WorldResourceId::OutFirstHitDepth,
                          WorldResourceId::OutFirstHitDiffuseDirectLight,
                          WorldResourceId::OutFirstHitDiffuseIndirectLight,
                          WorldResourceId::OutFirstHitSpecular,
                          WorldResourceId::OutFirstHitClear,
                          WorldResourceId::OutFirstHitBaseEmission,
                          WorldResourceId::OutFogImage,
                          WorldResourceId::OutFirstHitRefraction,
                          WorldResourceId::OutReflectionGuide,
                          WorldResourceId::OutReflectionMotionDepth,
                          WorldResourceId::OutTransmissionGuide,
                          WorldResourceId::OutTransmissionMotionDepth,
                          WorldResourceId::OutReflectionMaterialFactor,
                          WorldResourceId::OutTransmissionMaterialFactor,
                          WorldResourceId::GuideInputBuffer});

    const uint32_t downsample = std::max(1u, options.sharcUpdateDownsampleFactor);
    const uint32_t updateWidth = (frame.renderWidth + downsample - 1) / downsample;
    const uint32_t updateHeight = (frame.renderHeight + downsample - 1) / downsample;

    if (frame.gpuProfiling) {
        mcvr::profile::emit(mcvr::profile::frame, 5, "pt.dispatch/sharc-update/width", updateWidth, 0);
        mcvr::profile::emit(mcvr::profile::frame, 5, "pt.dispatch/sharc-update/height", updateHeight, 0);
        if (!compactPipeline_) {
            mcvr::profile::emit(mcvr::profile::frame, 5, "pt.dispatch/sharc-resolve/entries", kCapacity, 0);
        }
    }

    const int updateStamp =
        (frame.gpuProfiling && frame.auditGpu != nullptr) ? frame.auditGpu->begin(vkCmd, "sharc-update-gpu") : -1;
    cmd->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR)
        ->bindRTPipeline(updatePass_.pipeline);
    const uint32_t outputWriteMask = resources.outputWriteMask();
    vkCmdPushConstants(vkCmd, frame.descriptorTable->vkPipelineLayout(), VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0,
                       sizeof(outputWriteMask), &outputWriteMask);
    cmd->raytracing(updatePass_.sbts.at(f), updateWidth, updateHeight, 1);
    if (frame.auditGpu != nullptr && updateStamp >= 0) { frame.auditGpu->end(vkCmd, updateStamp); }

    const int resolveStamp =
        (frame.gpuProfiling && frame.auditGpu != nullptr) ? frame.auditGpu->begin(vkCmd, "sharc-resolve-gpu") : -1;
    cmd->barriersMemory({{
        .srcStageMask =
            VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | (compactPipeline_ ? VK_PIPELINE_STAGE_2_TRANSFER_BIT : 0),
        .srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT |
                         (compactPipeline_ ? VK_ACCESS_2_TRANSFER_WRITE_BIT : 0),
        .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
    }});

    cmd->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_COMPUTE);
    if (compactPipeline_) {
        cmd->bindComputePipeline(compactPipeline_);
        vkCmdDispatch(vkCmd, (kResolvePageWords + kResolveWorkgroupSize - 1) / kResolveWorkgroupSize, 1, 1);
        cmd->barriersMemory({{
            .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                             VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        }});
        cmd->bindComputePipeline(resolvePipeline_);
        vkCmdDispatchIndirect(vkCmd, lockBuffer_->vkBuffer(), 0);
    } else {
        cmd->bindComputePipeline(resolvePipeline_);
        uint32_t resolveGroupCount = kResolveGroups;
#ifdef MCVR_BUILD_SCENE_REPLAY
        static const int replayResolveGroups = [] {
            const char *v = std::getenv("RADIANCE_REPLAY_SHARC_RESOLVE_GROUPS");
            return v != nullptr && v[0] != '\0' ? std::atoi(v) : -1;
        }();
        if (replayResolveGroups >= 0) {
            resolveGroupCount = std::min(resolveGroupCount, static_cast<uint32_t>(replayResolveGroups));
        }
        if (resolveGroupCount > 0)
#endif
            vkCmdDispatch(vkCmd, resolveGroupCount, 1, 1);
    }
    if (frame.auditGpu != nullptr && resolveStamp >= 0) { frame.auditGpu->end(vkCmd, resolveStamp); }
}

void SharcStage::sealAudit(const StageFrameContext &frame) {
    if (frame.frameIndex < audits_.size() && audits_[frame.frameIndex] != nullptr) {
        audits_[frame.frameIndex]->seal(frame.commandBuffer);
    }
}

void SharcStage::releaseWorldScene() {
    for (auto &layout : updatePass_.hitGroupLayouts) { layout.reset(); }
    const VkResult res = clearStorage();
    if (res != VK_SUCCESS) { mcvr::failure::raise(mcvr::failure::Kind::runtime, res, "world unload SHARC reset"); }
    sharcFrameIndex_ = 0;
    gridOrigin_.reset();
    isFirstFrame_ = true;
}

void SharcStage::onResourceReload() {
    if (clearStorage() != VK_SUCCESS) { return; }
    sharcFrameIndex_ = 0;
    gridOrigin_.reset();
    isFirstFrame_ = true;
}

void SharcStage::preClose() {
    audits_.clear();
    configBuffers_.clear();
    hashEntriesBuffer_.reset();
    lockBuffer_.reset();
    accumulationBuffer_.reset();
    resolvedBuffer_.reset();
    updatePass_ = {};
    resolvePipeline_.reset();
    compactPipeline_.reset();
    enabled_ = false;
}

} // namespace mcvr::world
