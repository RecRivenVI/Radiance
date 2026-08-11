#include "core/world_pipeline/world_resources.hpp"

#include "core/diagnostics/audit_sink.hpp"
#include "core/diagnostics/device_loss_trace.hpp"
#include "core/diagnostics/frame_profile.hpp"
#include "core/diagnostics/scene_replay.hpp"
#include "core/diagnostics/sharc_audit.hpp"
#include "core/failure_state.hpp"
#include "core/logging.hpp"
#include "core/world_pipeline/scene_service.hpp"
#include "core/render/buffers.hpp"
#include "core/render/modules/world/nrd/nrd_module.hpp"
#include "core/render/modules/world/svgf/blue_noise.hpp"
#include "core/render/path_tracing_scene.hpp"
#include "core/render/pipeline.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/render/scene_release_policy.hpp"
#include "core/render/scene_scope.hpp"
#include "core/util/parallel.hpp"
#include "core/vulkan/inline_update.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace mcvr::world {
namespace {

    void configureStagedGuides(Framework &framework, BuiltInWorldOptions &options, uint32_t width, uint32_t height) {
        const uint64_t pixels = uint64_t{width} * height;
        VkPhysicalDeviceSubgroupProperties subgroup{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
        VkPhysicalDeviceRayTracingPipelinePropertiesKHR rayProperties{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR, &subgroup};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &rayProperties};
        vkGetPhysicalDeviceProperties2(framework.physicalDevice()->vkPhysicalDevice(), &properties);
        const uint64_t guideRows = (pixels + 63) / 64;
        const auto &limits = properties.properties.limits;
        const bool stagedGuides =
            options.stagedOpticalGuides && framework.device()->rayTracingIndirectEnabled() &&
            pixels * WorldResources::kOpticalGuideEntryBytes + 16 <= limits.maxStorageBufferRange &&
            guideRows * 64 <= rayProperties.maxRayDispatchInvocationCount &&
            64 <= uint64_t{limits.maxComputeWorkGroupCount[0]} * limits.maxComputeWorkGroupSize[0] &&
            guideRows <= uint64_t{limits.maxComputeWorkGroupCount[1]} * limits.maxComputeWorkGroupSize[1] &&
            std::filesystem::is_regular_file(options.packRoot / "world/optical_guide_dispatch.comp") &&
            (!options.layeredCoverageActive() ||
             std::filesystem::is_regular_file(options.packRoot / "world/coverage_background.rgen"));
        options.stagedOpticalGuides = stagedGuides;
        options.shaderDefinitions["VPT_STAGED_OPTICAL_GUIDES"] = stagedGuides ? "1" : "0";
        const auto operations = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT;
        options.splitSecondaryPaths =
            options.stagedOpticalGuidesActive() && options.sharcDebugMode == 0 &&
            !options.coverageMode.ends_with(".blend") && width < 65536 && height < 32768 &&
            (subgroup.supportedStages & VK_SHADER_STAGE_RAYGEN_BIT_KHR) != 0 &&
            (subgroup.supportedOperations & operations) == operations &&
            pixels * WorldResources::kSecondaryQueueEntryBytes + WorldResources::kSecondaryCommandBytes <=
                limits.maxStorageBufferRange &&
            std::filesystem::is_regular_file(options.packRoot / "world/world_primary.rgen");
#ifdef MCVR_BUILD_SCENE_REPLAY
        if (const auto *split = std::getenv("RADIANCE_REPLAY_SECONDARY_PATH");
            split != nullptr && std::string_view(split) == "0") {
            options.splitSecondaryPaths = false;
        }
#endif
    }

    const std::vector<ShaderPackLoader::VariableConfig> &builtInExecutionVariables() {
        static const std::vector<ShaderPackLoader::VariableConfig> vars = {
            {.name = "VPT_TRANS_LUT_READY", .type = "bool", .defaultValue = "false"},
            {.name = "VPT_VOLUMETRIC_CLOUD_HISTORY_PING_INPUT", .type = "bool", .defaultValue = "true"},
            {.name = "VPT_VOLUMETRIC_CLOUD_HISTORY_READY", .type = "bool", .defaultValue = "false"},
        };
        return vars;
    }

    std::string builtInExecutionSource() {
        return ShaderPackLoader::buildExecutionSource(builtInExecutionVariables(), WorldResources::kExecutionSet);
    }

    std::vector<uint8_t> readBinaryAsset(const std::filesystem::path &path, size_t expectedBytes) {
        std::ifstream stream(path, std::ios::binary | std::ios::ate);
        if (!stream.is_open()) { throw std::runtime_error("Failed to open built-in shader texture: " + path.string()); }
        const std::streamsize size = stream.tellg();
        if (size < 0 || static_cast<size_t>(size) != expectedBytes) {
            throw std::runtime_error("Built-in shader texture byte size mismatch for " + path.string() + ": expected " +
                                     std::to_string(expectedBytes) + ", got " + std::to_string(size));
        }
        stream.seekg(0, std::ios::beg);
        std::vector<uint8_t> data(expectedBytes);
        if (!stream.read(reinterpret_cast<char *>(data.data()), size)) {
            throw std::runtime_error("Failed to read built-in shader texture: " + path.string());
        }
        return data;
    }

    std::string requestCacheKey(const CompiledShaderRequest &req,
                                const std::unordered_map<std::string, std::string> &filteredDefines,
                                const std::string &executionSource) {
        std::ostringstream key;
        key << req.absolutePath.generic_string() << '|' << static_cast<int>(req.stage) << '|'
            << (req.injectExecutionSource ? executionSource : "");
        std::vector<std::pair<std::string, std::string>> sorted(filteredDefines.begin(), filteredDefines.end());
        std::sort(sorted.begin(), sorted.end());
        for (const auto &[k, v] : sorted) { key << '|' << k << '=' << v; }
        return key.str();
    }

} // namespace

GpuStageScope::GpuStageScope(const StageFrameContext &frame, std::string_view passName) {
    if (frame.gpuProfiling && frame.auditGpu != nullptr && frame.commandBuffer != nullptr) {
        auditGpu_ = frame.auditGpu;
        cmd_ = frame.commandBuffer->vkCommandBuffer();
        std::string label = "pt-pass/" + std::string(passName);
        std::replace_if(label.begin(), label.end(), [](char c) { return c == ',' || c == '\n' || c == '\r'; }, '_');
        stamp_ = auditGpu_->begin(cmd_, label.c_str());
    }
    if (frame.framework && frame.commandBuffer) {
        frame.framework->device()->checkpoint(frame.commandBuffer->vkCommandBuffer(), std::string(passName));
    }
    if (mcvr::diagnostics::device_loss::enabled()) {
        mcvr::diagnostics::device_loss::note(
            "rt-pass-record", VK_SUCCESS, mcvr::diagnostics::device_loss::passFingerprint(passName), frame.frameIndex);
    }
}

GpuStageScope::~GpuStageScope() {
    if (auditGpu_ != nullptr && stamp_ >= 0) { auditGpu_->end(cmd_, stamp_); }
}

RtPassPipelineInstance buildRtPassPipeline(const std::shared_ptr<Framework> &framework,
                                           const RtPassPipelineConfig &config) {
    RtPassPipelineInstance result;
    const auto device = framework->device();

    vk::RayTracingPipelineBuilder builder;
    auto &stageBuilder = builder.beginShaderStage();

    std::vector<std::pair<VkShaderModule, VkShaderStageFlagBits>> stageKeys;
    auto addStage = [&](const std::shared_ptr<vk::Shader> &shader, VkShaderStageFlagBits stage) {
        const auto key = std::pair(shader->vkShaderModule(), stage);
        const auto found = std::find(stageKeys.begin(), stageKeys.end(), key);
        if (found != stageKeys.end()) return static_cast<uint32_t>(found - stageKeys.begin());
        const auto index = static_cast<uint32_t>(stageKeys.size());
        stageKeys.push_back(key);
        stageBuilder.defineShaderStage(shader, stage);
        return index;
    };

    addStage(config.rayGenShader, VK_SHADER_STAGE_RAYGEN_BIT_KHR);

    std::vector<uint32_t> missStageIndices;
    missStageIndices.reserve(config.missShaders.size());
    for (const auto &[name, shader] : config.missShaders) {
        (void)name;
        missStageIndices.push_back(addStage(shader, VK_SHADER_STAGE_MISS_BIT_KHR));
    }

    struct HitStageIndices {
        VkRayTracingShaderGroupTypeKHR type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
        uint32_t closestHit = VK_SHADER_UNUSED_KHR;
        uint32_t anyHit = VK_SHADER_UNUSED_KHR;
        uint32_t intersection = VK_SHADER_UNUSED_KHR;
    };
    std::vector<HitStageIndices> hitStageIndices;
    hitStageIndices.reserve(config.hitGroups.size());

    for (size_t i = 0; i < config.hitGroups.size(); ++i) {
        const auto &group = config.hitGroups[i];
        result.hitGroupNameToIndex[group.name] = static_cast<uint32_t>(i);
        if (group.name == config.defaultHitGroupName) { result.fallbackHitGroupIndex = static_cast<uint32_t>(i); }
        if (group.name == "shadow") { result.shadowHitGroupIndex = static_cast<uint32_t>(i); }

        HitStageIndices indices;
        indices.type = group.type;
        if (group.closestHit) { indices.closestHit = addStage(group.closestHit, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR); }
        if (group.anyHit) { indices.anyHit = addStage(group.anyHit, VK_SHADER_STAGE_ANY_HIT_BIT_KHR); }
        if (group.intersection) {
            indices.intersection = addStage(group.intersection, VK_SHADER_STAGE_INTERSECTION_BIT_KHR);
        }
        hitStageIndices.push_back(indices);
    }
    if (!result.hitGroupNameToIndex.contains("shadow")) { result.shadowHitGroupIndex = result.fallbackHitGroupIndex; }
    stageBuilder.endShaderStage();

    auto &groupBuilder = builder.beginShaderGroup();
    groupBuilder.defineShaderGroup(VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR, 0, VK_SHADER_UNUSED_KHR,
                                   VK_SHADER_UNUSED_KHR, VK_SHADER_UNUSED_KHR);
    for (uint32_t missIdx : missStageIndices) {
        groupBuilder.defineShaderGroup(VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR, missIdx, VK_SHADER_UNUSED_KHR,
                                       VK_SHADER_UNUSED_KHR, VK_SHADER_UNUSED_KHR);
    }
    for (const auto &indices : hitStageIndices) {
        groupBuilder.defineShaderGroup(indices.type, VK_SHADER_UNUSED_KHR, indices.closestHit, indices.anyHit,
                                       indices.intersection);
    }
    groupBuilder.endShaderGroup();

    if (mcvr::diagnostics::device_loss::enabled()) {
        mcvr::log::info("PathTracing") << "CPU pipeline-create begin pass=" << config.passName
                                       << " stages=" << stageKeys.size() << " groups=" << hitStageIndices.size()
                                       << " update=" << config.isSharcUpdate << std::endl;
    }
    result.pipeline = builder.definePipelineLayout(config.layoutTable).build(device);
    if (mcvr::diagnostics::device_loss::enabled()) {
        mcvr::log::info("PathTracing") << "CPU pipeline-create end pass=" << config.passName << std::endl;
    }

    if (const char *report = std::getenv("RADIANCE_RT_STACK_REPORT"); report != nullptr && report[0] == '1') {
        const auto bytes = [&](uint32_t group, VkShaderGroupShaderKHR shader) {
            return vkGetRayTracingShaderGroupStackSizeKHR(device->vkDevice(), result.pipeline->vkPipeline(), group,
                                                          shader);
        };
        std::ostringstream line;
        line << "rt-stack pass=" << config.passName << " update=" << config.isSharcUpdate
             << " raygen=" << bytes(0, VK_SHADER_GROUP_SHADER_GENERAL_KHR);
        uint32_t group = 1;
        for (size_t i = 0; i < config.missShaders.size(); ++i, ++group) {
            line << " miss" << i << '=' << bytes(group, VK_SHADER_GROUP_SHADER_GENERAL_KHR);
        }
        for (uint32_t hit = 0; hit < hitStageIndices.size(); ++hit, ++group) {
            line << ' ' << config.hitGroups[hit].name << '=';
            if (hitStageIndices[hit].closestHit != VK_SHADER_UNUSED_KHR) {
                line << bytes(group, VK_SHADER_GROUP_SHADER_CLOSEST_HIT_KHR);
            }
            line << '/';
            if (hitStageIndices[hit].anyHit != VK_SHADER_UNUSED_KHR) {
                line << bytes(group, VK_SHADER_GROUP_SHADER_ANY_HIT_KHR);
            }
        }
        mcvr::log::info("PathTracing") << line.str() << std::endl;
    }

    const uint32_t missCount = static_cast<uint32_t>(config.missShaders.size());
    const uint32_t hitCount = static_cast<uint32_t>(config.hitGroups.size());
    const auto layout = mcvr::hitgroups::ResolvedLayout::shared(
        result.hitGroupNameToIndex, result.fallbackHitGroupIndex, result.shadowHitGroupIndex);
    result.hitGroupLayouts.assign(config.frameCount, layout);
    // Each slot owns its region and accepted layout snapshot; the immutable
    // physical versions and packed blocks belong to the shared pipeline cache.
    const auto sbt = vk::SBT::create(framework->physicalDevice(), device, framework->vma(), result.pipeline, missCount,
                                     hitCount, config.frameCount);
    for (uint32_t f = 0; f < config.frameCount; ++f) result.sbts.push_back(f == 0 ? sbt : sbt->recordingView());
    return result;
}

void uploadStaticSbtBatch(const std::shared_ptr<Framework> &framework,
                          const std::vector<std::shared_ptr<vk::SBT>> &sbts) {
    bool any = false;
    for (const auto &sbt : sbts) {
        if (sbt != nullptr) {
            any = true;
            break;
        }
    }
    if (!any) { return; }

    auto device = framework->device();
    auto commandPool = vk::CommandPool::create(framework->physicalDevice(), device);
    auto commandBuffer = vk::CommandBuffer::create(device, commandPool);
    commandBuffer->begin(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
    for (const auto &sbt : sbts) {
        if (sbt) sbt->uploadStaticSBT(commandBuffer);
    }
    const VkResult result = commandBuffer->end()->submitMainQueueIndividual(device);
    if (result != VK_SUCCESS) {
        framework->recordFailure(result, "vkQueueSubmit(SBT upload)");
        return;
    }
    framework->waitRenderQueueIdle();
}

void WorldResources::init(const std::shared_ptr<Framework> &framework,
                          const std::shared_ptr<WorldPipeline> &worldPipeline) {
    framework_ = framework;
    worldPipeline_ = worldPipeline;
    frameCount_ = framework->recordingContextCount();
    viewCount_ = SceneRecordingScope::active() ? SceneRecordingScope::active()->viewCount : 1;
    framesPerView_ = frameCount_ / std::max(1u, viewCount_);

    outputPlaceholders_.resize(frameCount_);
    for (auto &vec : outputs_) { vec.resize(frameCount_); }
    coverageNoise_ = std::make_shared<BlueNoise>(framework->device(), framework->vma());
    coverageNoisePending_ = true;
    executionFlags_ = {};
}

bool WorldResources::setOrCreateOutputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                             std::vector<VkFormat> &formats,
                                             uint32_t frameIndex,
                                             BuiltInWorldOptions &options) {
    if (images.size() != kOutputImageCount || formats.size() != kOutputImageCount) { return false; }

    // Lobe colours (8..11) and optical guides (15..20) can be elided via placeholders when downstream consumers opt
    // out.
    constexpr uint32_t lobeColours = 0xfu << 8;
    constexpr uint32_t opticalGuides = 0x3fu << 15;
    uint32_t optional = lobeColours;
    if (options.volumetricCloudTemporalActive()) { optional &= ~(1u << 11); }

    uint32_t width = 0;
    uint32_t height = 0;
    bool foundSize = false;
    for (uint32_t i = 0; i < images.size(); ++i) {
        if (images[i] && ((optional & unusedOutputMask_) & (1u << i)) == 0) {
            width = images[i]->width();
            height = images[i]->height();
            foundSize = true;
            break;
        }
    }
    if (!foundSize) { return false; }

    auto framework = framework_.lock();
    // Inline layered coverage uses the optical images as scratch. Choose the
    // dispatch path before considering those images optional.
    configureStagedGuides(*framework, options, width, height);
    if (!options.layeredCoverageActive() || options.stagedOpticalGuidesActive()) { optional |= opticalGuides; }
    if (mcvr::audit::enabled(MCVR_AUDIT_CAPTURE)) { optional = 0; }
    outputWriteMask_ = ((1u << kOutputImageCount) - 1u) & ~(optional & unusedOutputMask_);
    for (uint32_t i = 0; i < images.size(); ++i) {
        if ((outputWriteMask_ & (1u << i)) != 0 && images[i] &&
            (images[i]->width() != width || images[i]->height() != height)) {
            return false;
        }
    }
    for (uint32_t i = 0; i < images.size(); ++i) {
        if ((outputWriteMask_ & (1u << i)) == 0) {
            auto &placeholder = outputPlaceholders_.at(frameIndex)[formats[i]];
            if (!placeholder) {
                placeholder = vk::DeviceLocalImage::create(framework->device(), framework->vma(), false, 1, 1, 1,
                                                           formats[i], VK_IMAGE_USAGE_STORAGE_BIT);
            }
            images[i] = placeholder;
            outputs_[i][frameIndex] = images[i];
            continue;
        }
        if (images[i] == nullptr) {
            images[i] =
                vk::DeviceLocalImage::create(framework->device(), framework->vma(), false, width, height, 1, formats[i],
                                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        }
        outputs_[i][frameIndex] = images[i];
    }

    renderWidth_ = width;
    renderHeight_ = height;
    return true;
}

void WorldResources::buildDescriptorTables() {
    auto framework = framework_.lock();
    const auto device = framework->device();
    const auto vma = framework->vma();
    const auto textureBinding = WorldPipeline::sceneTextureBinding();
    const auto stageFlags = textureBinding.stageFlags;

    descriptorTables_.resize(frameCount_);
    executionBuffers_.resize(frameCount_);

    for (uint32_t frameIndex = 0; frameIndex < frameCount_; ++frameIndex) {
        executionBuffers_[frameIndex] = vk::DeviceLocalBuffer::create(
            vma, device, false, 3 * sizeof(float), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0, VMA_MEMORY_USAGE_GPU_ONLY);

        vk::DescriptorTableBuilder builder;

        // Set 0: scene textures
        builder.beginDescriptorLayoutSet()
            .beginDescriptorLayoutSetBinding()
            .defineDescriptorLayoutSetBinding(textureBinding)
            .endDescriptorLayoutSetBinding()
            .endDescriptorLayoutSet();

        // Set 1: acceleration structure + scene geometry/appearance/lights/noise buffers
        auto &set1 = builder.beginDescriptorLayoutSet();
        auto &set1Bindings = set1.beginDescriptorLayoutSetBinding();
        set1Bindings
            .defineDescriptorLayoutSetBinding({
                .binding = 0,
                .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                .descriptorCount = 1,
                .stageFlags =
                    VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 2,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                              VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                              VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 3,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                              VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                              VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 4,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
                              VK_SHADER_STAGE_ANY_HIT_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 5,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
                              VK_SHADER_STAGE_ANY_HIT_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 6,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags =
                    VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 7,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 8,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                              VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                              VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 9,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 10,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
                              VK_SHADER_STAGE_ANY_HIT_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 11,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags =
                    VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 12,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            });
        for (uint32_t binding : {13u, 14u, 15u, 16u}) {
            set1Bindings.defineDescriptorLayoutSetBinding({
                .binding = binding,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            });
        }
        set1Bindings.endDescriptorLayoutSetBinding();
        set1.endDescriptorLayoutSet();

        // Set 2: world / previous-world / sky uniforms
        auto &set2 = builder.beginDescriptorLayoutSet();
        auto &set2Bindings = set2.beginDescriptorLayoutSetBinding();
        set2Bindings
            .defineDescriptorLayoutSetBinding({
                .binding = 0,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                              VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                              VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 2,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            });
        set2Bindings.endDescriptorLayoutSetBinding();
        set2.endDescriptorLayoutSet();

        // Set 3: 21 output storage images
        auto &set3 = builder.beginDescriptorLayoutSet();
        auto &set3Bindings = set3.beginDescriptorLayoutSetBinding();
        for (uint32_t binding = 0; binding < kOutputImageCount; ++binding) {
            set3Bindings.defineDescriptorLayoutSetBinding({
                .binding = binding,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                              VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                              VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
            });
        }
        set3Bindings.endDescriptorLayoutSetBinding();
        set3.endDescriptorLayoutSet();

        // Set 4: SHaRC storage buffers
        const VkShaderStageFlags auditStages =
            mcvr::diagnostics::SharcAudit::enabled() ? VK_SHADER_STAGE_ANY_HIT_BIT_KHR : 0;
        auto &set4 = builder.beginDescriptorLayoutSet();
        auto &set4Bindings = set4.beginDescriptorLayoutSetBinding();
        set4Bindings.defineDescriptorLayoutSetBinding({
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
                          VK_SHADER_STAGE_COMPUTE_BIT | auditStages,
        });
        for (uint32_t binding : {1u, 2u, 3u, 4u}) {
            set4Bindings.defineDescriptorLayoutSetBinding({
                .binding = binding,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags =
                    VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT,
            });
        }
        set4Bindings.endDescriptorLayoutSetBinding();
        set4.endDescriptorLayoutSet();

        // Set 5: built-in world path tracing runtime resources ONLY (no legacy post-render targets)
        auto &set5 = builder.beginDescriptorLayoutSet();
        auto &set5Bindings = set5.beginDescriptorLayoutSetBinding();
        for (uint32_t b : {0u, 2u, 22u, 23u, 24u, 25u, 26u, 31u}) {
            set5Bindings.defineDescriptorLayoutSetBinding({
                .binding = b,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            });
        }
        for (uint32_t b : {1u, kMaterialStateBinding, 32u, 34u, 35u, 38u, 39u}) {
            set5Bindings.defineDescriptorLayoutSetBinding({
                .binding = b,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            });
        }
        for (uint32_t b : {36u, 40u, 41u, 42u}) {
            set5Bindings.defineDescriptorLayoutSetBinding({
                .binding = b,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = stageFlags,
            });
        }
        set5Bindings.endDescriptorLayoutSetBinding();
        set5.endDescriptorLayoutSet();

        // Set 6: execution flags buffer
        builder.beginDescriptorLayoutSet()
            .beginDescriptorLayoutSetBinding()
            .defineDescriptorLayoutSetBinding({
                .binding = kExecutionBinding,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = stageFlags | VK_SHADER_STAGE_COMPUTE_BIT,
            })
            .endDescriptorLayoutSetBinding()
            .endDescriptorLayoutSet();

        builder.definePushConstant({VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, sizeof(outputWriteMask_)});

        auto table = builder.build(device);
        for (uint32_t i = 0; i < kOutputImageCount; ++i) {
            table->bindImage(outputs_[i][frameIndex], VK_IMAGE_LAYOUT_GENERAL, 3, i);
        }
        table->bindBuffer(coverageNoise_->sobolBuffer(), 1, 13);
        table->bindBuffer(coverageNoise_->scramblingBuffer(), 1, 14);
        table->bindBuffer(executionBuffers_[frameIndex], kExecutionSet, kExecutionBinding);
        descriptorTables_[frameIndex] = std::move(table);
    }
}

void WorldResources::initRuntimeResources(const BuiltInWorldOptions &options) {
    auto framework = framework_.lock();
    auto device = framework->device();
    auto vma = framework->vma();

    fullScreenVertexShader_ =
        vk::Shader::create(device, (Renderer::folderPath / "shaders/full_screen_vert.spv").string());
    linearRepeatSampler_ =
        vk::Sampler::create(device, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT);
    linearClampSampler_ = vk::Sampler::create(device, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR,
                                              VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    nearestClampSampler_ = vk::Sampler::create(device, VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_LINEAR,
                                               VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

    const uint32_t sharedFrames = std::max(1u, viewCount_);
    const VkImageUsageFlags rwStorageSampledColor =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    const VkImageUsageFlags colorSampled = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

    transLutImages_.resize(sharedFrames);
    volumetricCloudHistoryImages_.resize(sharedFrames);
    for (uint32_t v = 0; v < sharedFrames; ++v) {
        transLutImages_[v] = vk::DeviceLocalImage::create(device, vma, false, 256, 64, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                                                          rwStorageSampledColor);
        volumetricCloudHistoryImages_[v] = vk::DeviceLocalImage::create(
            device, vma, false, renderWidth_, renderHeight_, 2, VK_FORMAT_R16G16B16A16_SFLOAT, rwStorageSampledColor);
        for (uint32_t layer = 0; layer < 2; ++layer) {
            volumetricCloudHistoryImages_[v]->addImageView(VkImageViewCreateInfo{
                .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image = volumetricCloudHistoryImages_[v]->vkImage(),
                .viewType = VK_IMAGE_VIEW_TYPE_2D,
                .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                .components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                               VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1},
            });
        }
    }

    skyCubeImages_.resize(frameCount_);
    materialStateImages_.resize(frameCount_);
    postStarCloudTransmittanceImages_.resize(frameCount_);
    volumetricCloudTemporalImages_.resize(frameCount_);
    priorityGeometryImages_.resize(frameCount_);
    priorityBackgroundImages_.resize(frameCount_);

    for (uint32_t f = 0; f < frameCount_; ++f) {
        skyCubeImages_[f] =
            vk::DeviceLocalImage::create(device, vma, false, 128, 128, 6, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled,
                                         0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT);
        for (uint32_t face = 0; face < 6; ++face) {
            skyCubeImages_[f]->addImageView(VkImageViewCreateInfo{
                .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image = skyCubeImages_[f]->vkImage(),
                .viewType = VK_IMAGE_VIEW_TYPE_2D,
                .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                .components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                               VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, face, 1},
            });
        }
        skyCubeImages_[f]->addImageView(VkImageViewCreateInfo{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = skyCubeImages_[f]->vkImage(),
            .viewType = VK_IMAGE_VIEW_TYPE_CUBE,
            .format = VK_FORMAT_R16G16B16A16_SFLOAT,
            .components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                           VK_COMPONENT_SWIZZLE_IDENTITY},
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6},
        });

        materialStateImages_[f] = vk::DeviceLocalImage::create(device, vma, false, renderWidth_, renderHeight_, 4,
                                                               VK_FORMAT_R16G16B16A16_SFLOAT, rwStorageSampledColor);
        for (uint32_t layer = 0; layer < 4; ++layer) {
            materialStateImages_[f]->addImageView(VkImageViewCreateInfo{
                .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image = materialStateImages_[f]->vkImage(),
                .viewType = VK_IMAGE_VIEW_TYPE_2D,
                .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                .components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                               VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1},
            });
        }

        postStarCloudTransmittanceImages_[f] = vk::DeviceLocalImage::create(
            device, vma, false, renderWidth_, renderHeight_, 1, VK_FORMAT_R16_SFLOAT, rwStorageSampledColor);
        volumetricCloudTemporalImages_[f] = vk::DeviceLocalImage::create(
            device, vma, false, renderWidth_, renderHeight_, 1, VK_FORMAT_R16G16B16A16_SFLOAT, rwStorageSampledColor);
        priorityGeometryImages_[f] = vk::DeviceLocalImage::create(device, vma, false, renderWidth_, renderHeight_, 1,
                                                                  VK_FORMAT_R16G16B16A16_SFLOAT, rwStorageSampledColor);
        priorityBackgroundImages_[f] = vk::DeviceLocalImage::create(
            device, vma, false, renderWidth_, renderHeight_, 1, VK_FORMAT_R16G16B16A16_SFLOAT, rwStorageSampledColor);
    }

    const size_t guideInputBytes =
        16 + (options.stagedOpticalGuidesActive() ? kOpticalGuideEntryBytes * renderWidth_ * renderHeight_ : 0);
    guideInputBuffer_ = vk::DeviceLocalBuffer::create(vma, device, false, guideInputBytes,
                                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0, VMA_MEMORY_USAGE_GPU_ONLY);
    if (options.stagedOpticalGuidesActive()) {
        guideCommandBuffer_ = vk::DeviceLocalBuffer::create(
            vma, device, false, 2 * (sizeof(uint32_t) + sizeof(VkTraceRaysIndirectCommandKHR)),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            0, VMA_MEMORY_USAGE_GPU_ONLY);
        guidePixelsBuffer_ = vk::DeviceLocalBuffer::create(
            vma, device, false, 2 * sizeof(uint32_t) + size_t{renderWidth_} * renderHeight_ * kSurfaceQueueEntryBytes,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, VMA_MEMORY_USAGE_GPU_ONLY);
    }
    if (options.splitSecondaryPaths) {
        secondaryWorkBuffer_ = vk::DeviceLocalBuffer::create(
            vma, device, false,
            kSecondaryCommandBytes + size_t{renderWidth_} * renderHeight_ * kSecondaryQueueEntryBytes,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            0, VMA_MEMORY_USAGE_GPU_ONLY);
    }

    // Imported cloud textures
    const auto texRoot = options.packRoot / "textures";
    auto rawBasic = readBinaryAsset(texRoot / "volumetric_cloud_basic_noise.raw", size_t{128} * 128 * 128);
    cloudBasicNoiseImage_ = vk::DeviceLocalImage::create(device, vma, true, 128, 128, 128, 1, VK_FORMAT_R8_UNORM,
                                                         VK_IMAGE_USAGE_SAMPLED_BIT);
    cloudBasicNoiseImage_->uploadToStagingBuffer(rawBasic.data());

    auto rawDetail = readBinaryAsset(texRoot / "volumetric_cloud_detail_noise.raw", size_t{64} * 64 * 64);
    cloudDetailNoiseImage_ =
        vk::DeviceLocalImage::create(device, vma, true, 64, 64, 64, 1, VK_FORMAT_R8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT);
    cloudDetailNoiseImage_->uploadToStagingBuffer(rawDetail.data());

    auto loadPng = [&](const char *filename) {
        auto loader = vk::ImageLoader::create(std::vector<std::string>{(texRoot / filename).string()}, 4, false);
        auto img = vk::DeviceLocalImage::create(device, vma, true, loader->width(), loader->height(), 1,
                                                VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT);
        img->uploadToStagingBuffer(loader->data());
        return img;
    };
    cloudWeatherImage_ = loadPng("cloudweather.png");
    cloudCurlImage_ = loadPng("T_CurlNoise.png");
    cloudCoverageNoiseImage_ = loadPng("cloudnoise.png");
    cloudAssetsUploaded_ = false;
}

void WorldResources::uploadStaticResources() {
    if (cloudAssetsUploaded_) { return; }
    auto framework = framework_.lock();
    auto device = framework->device();
    auto physicalDevice = framework->physicalDevice();
    auto queueIndex = physicalDevice->mainQueueIndex();

    auto pool = vk::CommandPool::create(physicalDevice, device);
    auto cmd = vk::CommandBuffer::create(device, pool);
    cmd->begin(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);

    for (const auto &img : {cloudBasicNoiseImage_, cloudDetailNoiseImage_, cloudWeatherImage_, cloudCurlImage_,
                            cloudCoverageNoiseImage_}) {
        cmd->barriersBufferImage({}, {{
                                         .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                                         .srcAccessMask = 0,
                                         .dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                         .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                         .oldLayout = img->imageLayout(),
                                         .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                         .srcQueueFamilyIndex = queueIndex,
                                         .dstQueueFamilyIndex = queueIndex,
                                         .image = img,
                                         .subresourceRange = img->fullSubresourceRange(),
                                     }});
        img->imageLayout() = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        img->uploadToImage(cmd);
        cmd->barriersBufferImage({}, {{
                                         .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                         .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                         .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                                         VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                         .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
                                         .oldLayout = img->imageLayout(),
                                         .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                         .srcQueueFamilyIndex = queueIndex,
                                         .dstQueueFamilyIndex = queueIndex,
                                         .image = img,
                                         .subresourceRange = img->fullSubresourceRange(),
                                     }});
        img->imageLayout() = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    const VkResult res = cmd->end()->submitMainQueueIndividual(device);
    if (res != VK_SUCCESS) {
        framework->recordFailure(res, "vkQueueSubmit(static cloud upload)");
        return;
    }
    if (framework->waitRenderQueueIdle() == VK_SUCCESS) { cloudAssetsUploaded_ = true; }
}

void WorldResources::bindRuntimeDescriptorsForAllFrames() {
    for (uint32_t f = 0; f < frameCount_; ++f) {
        auto &table = descriptorTables_[f];
        const auto &transLut = transLutImages_[textureSlot(true, f)];
        const auto &cloudHist = volumetricCloudHistoryImages_[textureSlot(true, f)];

        table->bindSamplerImage(linearRepeatSampler_, transLut, VK_IMAGE_LAYOUT_GENERAL, 5, 0, 0, 0);
        table->bindImage(transLut, VK_IMAGE_LAYOUT_GENERAL, 5, 1);
        table->bindSamplerImage(linearRepeatSampler_, skyCubeImages_[f], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 5, 2,
                                0, 7);
        table->bindImage(materialStateImages_[f], VK_IMAGE_LAYOUT_GENERAL, 5, kMaterialStateBinding);

        table->bindSamplerImage(linearRepeatSampler_, cloudBasicNoiseImage_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                5, 22, 0, 0);
        table->bindSamplerImage(linearRepeatSampler_, cloudDetailNoiseImage_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                5, 23, 0, 0);
        table->bindSamplerImage(linearRepeatSampler_, cloudWeatherImage_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 5,
                                24, 0, 0);
        table->bindSamplerImage(linearRepeatSampler_, cloudCurlImage_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 5, 25,
                                0, 0);
        table->bindSamplerImage(linearRepeatSampler_, cloudCoverageNoiseImage_,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 5, 26, 0, 0);

        table->bindSamplerImage(linearClampSampler_, postStarCloudTransmittanceImages_[f], VK_IMAGE_LAYOUT_GENERAL, 5,
                                31, 0, 0);
        table->bindImage(postStarCloudTransmittanceImages_[f], VK_IMAGE_LAYOUT_GENERAL, 5, 32);
        table->bindImage(volumetricCloudTemporalImages_[f], VK_IMAGE_LAYOUT_GENERAL, 5, 34);
        table->bindImage(cloudHist, VK_IMAGE_LAYOUT_GENERAL, 5, 35);
        table->bindBuffer(guideInputBuffer_, 5, 36);
        if (guideCommandBuffer_) {
            table->bindBuffer(guideCommandBuffer_, 5, 40);
            table->bindBuffer(guidePixelsBuffer_, 5, 41);
        }
        if (secondaryWorkBuffer_) table->bindBuffer(secondaryWorkBuffer_, 5, 42);
        table->bindImage(priorityGeometryImages_[f], VK_IMAGE_LAYOUT_GENERAL, 5, 38);
        table->bindImage(priorityBackgroundImages_[f], VK_IMAGE_LAYOUT_GENERAL, 5, 39);
    }
}

void WorldResources::resetSceneDescriptorsAfterGpuIdle() {
    if (mcvr::configuredSceneReleasePolicy().descriptors) {
        for (const auto &table : descriptorTables_) {
            if (table != nullptr) { table->resetSetAfterGpuIdle(1); }
        }
    }
    executionFlags_.transLutReady = false;
    executionFlags_.cloudHistoryReady = false;
}

void WorldResources::onResourceReload() {
    executionFlags_.transLutReady = false;
    executionFlags_.cloudHistoryReady = false;
}

std::shared_ptr<vk::DeviceLocalImage> WorldResources::imageFor(WorldResourceId id, uint32_t frameIndex) const {
    const auto idx = static_cast<uint32_t>(id);
    if (idx < kOutputImageCount) { return outputs_[idx][frameIndex]; }
    switch (id) {
        case WorldResourceId::TransLut: return transLutImages_[textureSlot(true, frameIndex)];
        case WorldResourceId::SkyCube: return skyCubeImages_[frameIndex];
        case WorldResourceId::MaterialState: return materialStateImages_[frameIndex];
        case WorldResourceId::PostStarCloudTransmittance: return postStarCloudTransmittanceImages_[frameIndex];
        case WorldResourceId::VolumetricCloudTemporal: return volumetricCloudTemporalImages_[frameIndex];
        case WorldResourceId::VolumetricCloudHistory:
            return volumetricCloudHistoryImages_[textureSlot(true, frameIndex)];
        case WorldResourceId::PriorityGeometry: return priorityGeometryImages_[frameIndex];
        case WorldResourceId::PriorityBackground: return priorityBackgroundImages_[frameIndex];
        case WorldResourceId::CloudBasicNoise: return cloudBasicNoiseImage_;
        case WorldResourceId::CloudDetailNoise: return cloudDetailNoiseImage_;
        case WorldResourceId::CloudWeather: return cloudWeatherImage_;
        case WorldResourceId::CloudCurl: return cloudCurlImage_;
        case WorldResourceId::CloudCoverageNoise: return cloudCoverageNoiseImage_;
        case WorldResourceId::GuideInputBuffer: return nullptr;
        default: return nullptr;
    }
}

bool WorldResources::isPlaceholderImage(uint32_t frameIndex, const std::shared_ptr<vk::DeviceLocalImage> &image) const {
    if (image == nullptr || frameIndex >= outputPlaceholders_.size()) { return false; }
    const auto &placeholders = outputPlaceholders_[frameIndex];
    const auto iter = placeholders.find(image->vkFormat());
    return iter != placeholders.end() && iter->second == image;
}

void WorldResources::bindFrameInputs(StageFrameContext &frame,
                                     const BuiltInWorldOptions &options,
                                     bool resetExecutionFlags) {
    (void)resetExecutionFlags;
    auto framework = frame.framework;
    auto cmd = frame.commandBuffer;
    const uint32_t frameIndex = frame.frameIndex;
    const uint32_t queueIndex = frame.mainQueueIndex;
    auto table = descriptorTables_[frameIndex];
    const auto &snapshot = frame.snapshot;
    auto buffers = Renderer::instance().buffers();
    const auto pipeline = worldPipeline_.lock();
    if (!pipeline) { mcvr::failure::invariant("bindFrameInputs", "Missing owning world pipeline"); }

    const auto worldUniform = snapshot->worldUniform;
    auto *ubo = static_cast<vk::Data::WorldUBO *>(worldUniform->mappedPtr());
    ubo->chunkStorageSectionPos.w = 0;

    static const bool sparseReadback = [] {
        const auto *value = std::getenv("RADIANCE_NRD_SPARSE_OPTICS_READBACK");
        return value != nullptr && std::string_view(value) == "1";
    }();
    const bool captureOutputs = mcvr::audit::enabled(MCVR_AUDIT_CAPTURE);
    ubo->cameraEffectTextureIDs.w = 0;
    if (!SceneRecordingScope::active() && (!captureOutputs || sparseReadback) && options.sharcDebugMode == 0) {
        if (const auto nrd = sparseOpticalConsumer_.lock()) {
            const uint32_t view = pipeline->viewForSlot(frameIndex);
            ubo->cameraEffectTextureIDs.w = nrd->specularSamplePhase(view, glm::dvec3(ubo->cameraPos));
        }
    }
    worldUniform->flush();

    table->useExternalSet(0, snapshot->textures, 0);
    framework->frameResourceRetainer().retain(snapshot->textures);

    table->bindBuffer(worldUniform, 2, 0);
    table->bindBuffer(snapshot->previousWorldUniform, 2, 1);
    table->bindBuffer(snapshot->skyUniform, 2, 2);

    // Transition 1x1 output placeholders if newly created.
    {
        std::vector<vk::CommandBuffer::ImageMemoryBarrier> barriers;
        for (const auto &[format, image] : outputPlaceholders_.at(frameIndex)) {
            (void)format;
            if (image->imageLayout() != VK_IMAGE_LAYOUT_UNDEFINED) { continue; }
            barriers.push_back({
                .srcStageMask = VK_PIPELINE_STAGE_2_NONE,
                .srcAccessMask = VK_ACCESS_2_NONE,
                .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = image,
                .subresourceRange = vk::wholeColorSubresourceRange,
            });
            image->imageLayout() = VK_IMAGE_LAYOUT_GENERAL;
        }
        if (!barriers.empty()) { cmd->barriersBufferImage({}, barriers); }
    }

    vkCmdPushConstants(cmd->vkCommandBuffer(), table->vkPipelineLayout(), VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0,
                       sizeof(outputWriteMask_), &outputWriteMask_);

    if (coverageNoisePending_) {
        coverageNoise_->uploadToBuffer(cmd);
        std::vector<vk::CommandBuffer::BufferMemoryBarrier> barriers;
        for (const auto &buf : {coverageNoise_->sobolBuffer(), coverageNoise_->scramblingBuffer()}) {
            barriers.push_back({
                .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
                .srcQueueFamilyIndex = queueIndex,
                .dstQueueFamilyIndex = queueIndex,
                .buffer = buf,
            });
        }
        cmd->barriersBufferImage(barriers, {});
        coverageNoisePending_ = false;
    }

    if (Renderer::options.collectChunkEmission) {
        if (snapshot->sectionLights) {
            table->bindBuffer(snapshot->sectionLights, 1, 9);
            framework->frameResourceRetainer().retain(snapshot->sectionLights);
        }
    }
    if (snapshot->pathTracing && snapshot->pathTracing->tlas) {
        snapshot->pathTracing->bind(table);
        table->bindBuffer(snapshot->textureMapping ? snapshot->textureMapping : buffers->textureMappingBuffer(), 1, 7);
    }

    // Clear active optional guide images to zero before any producer writes them.
    {
        std::vector<vk::CommandBuffer::ImageMemoryBarrier> postClearBarriers;
        for (uint32_t i = 0; i < kGuideImageCount; ++i) {
            if ((outputWriteMask_ & (1u << (15u + i))) == 0) { continue; }
            auto &image = outputs_[15u + i][frameIndex];
            cmd->barriersBufferImage({},
                                     {{
                                         .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                         .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                         .dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                         .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                         .oldLayout = image->imageLayout(),
                                         .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                         .srcQueueFamilyIndex = queueIndex,
                                         .dstQueueFamilyIndex = queueIndex,
                                         .image = image,
                                         .subresourceRange = vk::wholeColorSubresourceRange,
                                     }});
            image->imageLayout() = VK_IMAGE_LAYOUT_GENERAL;
            VkClearColorValue zero{};
            vkCmdClearColorImage(cmd->vkCommandBuffer(), image->vkImage(), VK_IMAGE_LAYOUT_GENERAL, &zero, 1,
                                 &vk::wholeColorSubresourceRange);
            postClearBarriers.push_back({
                .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
                .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                .srcQueueFamilyIndex = queueIndex,
                .dstQueueFamilyIndex = queueIndex,
                .image = image,
                .subresourceRange = vk::wholeColorSubresourceRange,
            });
        }
        if (!postClearBarriers.empty()) { cmd->barriersBufferImage({}, postClearBarriers); }
    }

    // Inline-upload execution flags for this frame (no pack expression evaluation).
    const std::array<float, 3> floatValues = {
        executionFlags_.transLutReady ? 1.0f : 0.0f,
        executionFlags_.cloudHistoryPingInput ? 1.0f : 0.0f,
        executionFlags_.cloudHistoryReady ? 1.0f : 0.0f,
    };
    std::vector<uint32_t> words(3);
    std::memcpy(words.data(), floatValues.data(), sizeof(floatValues));
    vk::recordInlineUpdate(cmd->vkCommandBuffer(), executionBuffers_[frameIndex]->vkBuffer(), words);
    cmd->barriersBufferImage(
        {{
            .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
            .srcQueueFamilyIndex = queueIndex,
            .dstQueueFamilyIndex = queueIndex,
            .buffer = executionBuffers_[frameIndex],
        }},
        {});

    frame.descriptorTable = table;
    frame.executionFlags = &executionFlags_;
}

void WorldResources::captureReplayOutputsIfNeeded(const StageFrameContext &frame) const {
#ifdef MCVR_BUILD_SCENE_REPLAY
    if (!mcvr::replay::wantsPtInputs()) { return; }
    using mcvr::replay::PtInput;
    const uint32_t f = frame.frameIndex;
    const PtInput captured[] = {
        {"radiance", outputs_[0][f]},        {"normal_roughness", outputs_[3][f]},
        {"motion", outputs_[4][f]},          {"linear_depth", outputs_[5][f]},
        {"first_hit_depth", outputs_[7][f]}, {"specular_hit_depth", outputs_[6][f]},
        {"diffuse_albedo", outputs_[1][f]},  {"specular_albedo", outputs_[2][f]},
    };
    mcvr::replay::capturePtInputs(frame.commandBuffer, captured);
#else
    (void)frame;
#endif
}

void WorldResources::resetGuideWork(const StageFrameContext &frame) const {
    if (!guideCommandBuffer_) return;
    const auto &command = frame.commandBuffer;
    const auto shaderStages = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    // Every use of this scratch range is recorded on the main queue, including multiple views.
    command->barriersMemory({{
        .srcStageMask = shaderStages | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                         VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
    }});
    const std::array extent{renderWidth_, renderHeight_};
    vkCmdFillBuffer(command->vkCommandBuffer(), guideCommandBuffer_->vkBuffer(), 0, VK_WHOLE_SIZE, 0);
    if (secondaryWorkBuffer_)
        vkCmdFillBuffer(command->vkCommandBuffer(), secondaryWorkBuffer_->vkBuffer(), 0, kSecondaryCommandBytes, 0);
    vkCmdUpdateBuffer(command->vkCommandBuffer(), guidePixelsBuffer_->vkBuffer(), 0, sizeof(extent), extent.data());
    command->barriersMemory({{
        .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = shaderStages,
        .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
    }});
}

void WorldResources::transition(const StageFrameContext &frame,
                                const std::vector<WorldResourceId> &reads,
                                const std::vector<WorldResourceId> &writes,
                                std::optional<WorldResourceId> fullscreenTarget) const {
    const uint32_t frameIndex = frame.frameIndex;
    const uint32_t queueIndex = frame.mainQueueIndex;

    std::unordered_map<WorldResourceId, VkImageLayout> desiredImageLayouts;
    bool readGuideBuffer = false;
    bool writeGuideBuffer = false;

    auto isImportedOrSampledOnly = [](WorldResourceId id) {
        return id == WorldResourceId::SkyCube || id == WorldResourceId::CloudBasicNoise ||
               id == WorldResourceId::CloudDetailNoise || id == WorldResourceId::CloudWeather ||
               id == WorldResourceId::CloudCurl || id == WorldResourceId::CloudCoverageNoise;
    };

    for (const auto id : reads) {
        if (id == WorldResourceId::GuideInputBuffer) {
            readGuideBuffer = true;
            continue;
        }
        desiredImageLayouts[id] =
            isImportedOrSampledOnly(id) ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
    }
    for (const auto id : writes) {
        if (id == WorldResourceId::GuideInputBuffer) {
            writeGuideBuffer = true;
            continue;
        }
        desiredImageLayouts[id] = VK_IMAGE_LAYOUT_GENERAL;
    }
    if (fullscreenTarget.has_value()) {
        desiredImageLayouts[*fullscreenTarget] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    std::vector<vk::CommandBuffer::ImageMemoryBarrier> imageBarriers;
    std::vector<vk::CommandBuffer::BufferMemoryBarrier> bufferBarriers;

    for (const auto &[id, newLayout] : desiredImageLayouts) {
        auto image = imageFor(id, frameIndex);
        if (image == nullptr || isPlaceholderImage(frameIndex, image)) { continue; }

        VkPipelineStageFlags2 dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                             VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        VkAccessFlags2 dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
        if (newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
            dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        } else if (newLayout == VK_IMAGE_LAYOUT_GENERAL) {
            dstStageMask |= VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        }

        imageBarriers.push_back({
            .srcStageMask = image->imageLayout() == VK_IMAGE_LAYOUT_UNDEFINED ?
                                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT :
                                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                                    VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask = image->imageLayout() == VK_IMAGE_LAYOUT_UNDEFINED ?
                                 0 :
                                 VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            .dstStageMask = dstStageMask,
            .dstAccessMask = dstAccessMask,
            .oldLayout = image->imageLayout(),
            .newLayout = newLayout,
            .srcQueueFamilyIndex = queueIndex,
            .dstQueueFamilyIndex = queueIndex,
            .image = image,
            .subresourceRange = image->fullSubresourceRange(),
        });
        image->imageLayout() = newLayout;
    }

    if ((readGuideBuffer || writeGuideBuffer) && guideInputBuffer_ != nullptr) {
        bufferBarriers.push_back({
            .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                            VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .dstAccessMask = writeGuideBuffer ? (VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT) :
                                                VK_ACCESS_2_SHADER_READ_BIT,
            .srcQueueFamilyIndex = queueIndex,
            .dstQueueFamilyIndex = queueIndex,
            .buffer = guideInputBuffer_,
        });
    }

    if (!bufferBarriers.empty() || !imageBarriers.empty()) {
        frame.commandBuffer->barriersBufferImage(bufferBarriers, imageBarriers);
    }
}

std::string
WorldResources::computeShaderBuildKey(const BuiltInWorldOptions &options,
                                      const std::unordered_map<std::string, std::string> &globalExtraDefines) {
    std::ostringstream key;
    key << options.packRoot.generic_string() << "|sharc=" << (options.useSharc ? 1 : 0);
    std::vector<std::pair<std::string, std::string>> defs(options.shaderDefinitions.begin(),
                                                          options.shaderDefinitions.end());
    for (const auto &[k, v] : globalExtraDefines) { defs.emplace_back(k, v); }
    std::sort(defs.begin(), defs.end());
    for (const auto &[k, v] : defs) { key << '|' << k << '=' << v; }
    return key.str();
}

std::vector<std::shared_ptr<vk::Shader>>
WorldResources::compileShaders(const std::shared_ptr<vk::Device> &device,
                               const BuiltInWorldOptions &options,
                               const std::vector<CompiledShaderRequest> &requests,
                               const std::unordered_map<std::string, std::string> &globalExtraDefines,
                               std::shared_ptr<BuiltInShaderCache> &sharedCache) {
    if (requests.empty()) { return {}; }

    const std::string buildKey = computeShaderBuildKey(options, globalExtraDefines);
    if (!sharedCache || sharedCache->buildKey != buildKey) {
        sharedCache = std::make_shared<BuiltInShaderCache>();
        sharedCache->buildKey = buildKey;
    }

    const std::string execSource = builtInExecutionSource();
    const std::vector<std::filesystem::path> includeDirs = {options.packRoot};
    const std::vector<std::string> includeDirStrings = {options.packRoot.string()};
    const std::filesystem::path cacheDir = Renderer::folderPath / "cache/shaders";

    std::vector<std::shared_ptr<vk::Shader>> result(requests.size());
    std::vector<std::string> requestKeys(requests.size());
    std::vector<std::unordered_map<std::string, std::string>> filteredDefines(requests.size());
    std::vector<size_t> missIndices;
    std::unordered_map<std::string, size_t> uniqueKeyToIndex;
    std::vector<size_t> uniqueMissIndices;
    std::vector<size_t> missToUnique(requests.size());

    for (size_t i = 0; i < requests.size(); ++i) {
        const auto &req = requests[i];
        auto merged = options.shaderDefinitions;
        for (const auto &[k, v] : globalExtraDefines) { merged[k] = v; }
        for (const auto &[k, v] : req.localDefines) { merged[k] = v; }

        filteredDefines[i] = ShaderPackLoader::filterShaderDefinitions(merged, req.absolutePath, includeDirs,
                                                                       req.injectExecutionSource ? execSource : "");
        requestKeys[i] = requestCacheKey(req, filteredDefines[i], execSource);

        if (const auto found = sharedCache->shaders.find(requestKeys[i]); found != sharedCache->shaders.end()) {
            result[i] = found->second;
            continue;
        }
        auto [iter, inserted] = uniqueKeyToIndex.emplace(requestKeys[i], uniqueMissIndices.size());
        if (inserted) { uniqueMissIndices.push_back(i); }
        missToUnique[i] = iter->second;
        missIndices.push_back(i);
    }

    if (missIndices.empty()) { return result; }

    std::vector<vk::Shader::CompileResult> compileResults(uniqueMissIndices.size());
    mcvr::parallelFor(
        uniqueMissIndices.size(),
        [&](size_t ui) {
            const size_t reqIdx = uniqueMissIndices[ui];
            const auto &req = requests[reqIdx];
            compileResults[ui] =
                vk::Shader::compileGlslToSpv(req.absolutePath.string(), req.stage, filteredDefines[reqIdx],
                                             includeDirStrings, req.injectExecutionSource ? execSource : "", cacheDir);
        },
        "MCVR_SHADER_PACK_BUILD_THREADS", "Compiling shaders");

    // Deduplicate byte-identical SPIR-V modules cleanly.
    std::unordered_map<size_t, std::vector<size_t>> spirvBuckets;
    std::vector<size_t> moduleRepresentative;
    std::vector<size_t> compiledToModule(compileResults.size());
    for (size_t i = 0; i < compileResults.size(); ++i) {
        const auto &compiled = compileResults[i];
        const std::string_view bytes(reinterpret_cast<const char *>(compiled.spirv.data()),
                                     compiled.spirv.size() * sizeof(uint32_t));
        auto &bucket = spirvBuckets[std::hash<std::string_view>{}(bytes)];
        auto match = std::find_if(bucket.begin(), bucket.end(), [&](size_t modIdx) {
            const auto &other = compileResults[moduleRepresentative[modIdx]];
            return compiled.stage == other.stage && compiled.spirv == other.spirv;
        });
        if (match == bucket.end()) {
            compiledToModule[i] = moduleRepresentative.size();
            bucket.push_back(moduleRepresentative.size());
            moduleRepresentative.push_back(i);
        } else {
            compiledToModule[i] = *match;
        }
    }

    std::vector<std::shared_ptr<vk::Shader>> uniqueShaders(moduleRepresentative.size());
    mcvr::parallelFor(
        moduleRepresentative.size(),
        [&](size_t ui) {
            uniqueShaders[ui] = vk::Shader::create(device, compileResults[moduleRepresentative[ui]].clone());
        },
        "MCVR_SHADER_PACK_BUILD_THREADS", "Creating shader modules");

    for (size_t i : missIndices) {
        result[i] = uniqueShaders[compiledToModule[missToUnique[i]]];
        sharedCache->shaders[requestKeys[i]] = result[i];
    }
    return result;
}

void WorldResources::preClose() {
    transLutImages_.clear();
    skyCubeImages_.clear();
    materialStateImages_.clear();
    postStarCloudTransmittanceImages_.clear();
    volumetricCloudTemporalImages_.clear();
    volumetricCloudHistoryImages_.clear();
    priorityGeometryImages_.clear();
    priorityBackgroundImages_.clear();
    cloudBasicNoiseImage_.reset();
    cloudDetailNoiseImage_.reset();
    cloudWeatherImage_.reset();
    cloudCurlImage_.reset();
    cloudCoverageNoiseImage_.reset();
    cloudAssetsUploaded_ = false;
    guideInputBuffer_.reset();
    guideCommandBuffer_.reset();
    secondaryWorkBuffer_.reset();
    guidePixelsBuffer_.reset();
    executionBuffers_.clear();
    descriptorTables_.clear();
    outputPlaceholders_.clear();
    for (auto &vec : outputs_) { vec.clear(); }
    coverageNoise_.reset();
    fullScreenVertexShader_.reset();
    linearRepeatSampler_.reset();
    linearClampSampler_.reset();
    nearestClampSampler_.reset();
}

} // namespace mcvr::world
