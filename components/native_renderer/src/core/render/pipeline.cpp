#include "core/logging.hpp"
#include "core/failure_state.hpp"
#include "core/render/scene_scope.hpp"
#include "core/render/pipeline.hpp"
#include "core/render/pipeline_settings.hpp"
#include "core/diagnostics/scene_replay.hpp"
#ifdef MCVR_BUILD_SCENE_REPLAY
#    include <nlohmann/json.hpp>
std::string WorldPipelineBlueprint::replayDescription() const {
    return nlohmann::json{{"modules", moduleNames_},
                          {"inputs", modulesInputIndices_},
                          {"outputs", modulesOutputIndices_},
                          {"formats", imageFormats_},
                          {"attributes", attributeKVs_}}
        .dump();
}
#endif

#include "core/render/render_framework.hpp"
#include "core/render/frame_execution.hpp"
#include "core/render/renderer.hpp"
#include "core/world_pipeline/path_tracing_module.hpp"
#include "core/world_pipeline/world_options.hpp"
#include "core/world_pipeline/scene_service.hpp"

#include "core/render/modules/ui_module.hpp"
#include "core/render/modules/world/dlss/dlss_module.hpp"
#include "core/render/modules/world/fsr_upscaler/fsr_upscaler_module.hpp"
#include "core/render/modules/world/nrd/nrd_module.hpp"
#include "core/render/modules/world/post_render/post_render_module.hpp"
#include "core/render/modules/world/shader_pack/shader_pack.hpp"
#include "core/render/modules/world/svgf/svgf_module.hpp"
#include "core/render/modules/world/temporal_accumulation/temporal_accumulation_module.hpp"
#include "core/render/modules/world/tone_mapping/tone_mapping_module.hpp"
#include "core/render/modules/world/xess_upscaler/xess_sr_module.hpp"

#include <algorithm>
#include <cstdlib>
#include <set>

WorldPipelineBlueprint::WorldPipelineBlueprint(WorldPipelineBuildParams *params) {
    std::set<uint32_t> imageIndices;
    auto framework = Renderer::instance().framework();

    auto pipeline = framework->pipeline();

    for (int i = 0; i < params->moduleCount; i++) {
        std::string moduleName = params->moduleNames[i];
        moduleNames_.emplace_back(moduleName);
        auto &moduleInputIndices = modulesInputIndices_.emplace_back();
        auto &moduleOutputIndices = modulesOutputIndices_.emplace_back();

        attributeCounts_.emplace_back(params->attributeCounts[i]);
        auto &attributeKV = attributeKVs_.emplace_back();
        for (int j = 0; j < params->attributeCounts[i]; j++) {
            attributeKV.push_back(std::string{params->attributeKVs[i][2 * j + 0]});
            attributeKV.push_back(std::string{params->attributeKVs[i][2 * j + 1]});
        }

        auto [inputImageNum, outputImageNum] = Pipeline::worldModuleInOutImageNums[moduleName];
        for (int j = 0; j < inputImageNum; j++) {
            moduleInputIndices.emplace_back(params->inputIndices[i][j]);
            imageIndices.insert(params->inputIndices[i][j]);
        }
        for (int j = 0; j < outputImageNum; j++) {
            moduleOutputIndices.emplace_back(params->outputIndices[i][j]);
            imageIndices.insert(params->outputIndices[i][j]);
        }
    }

    int cnt = 0;
    for (auto i : imageIndices) {
        if (i != cnt) { throw std::runtime_error("Indices are not continous!"); }
        cnt++;
        imageFormats_.push_back(static_cast<VkFormat>(params->imageFormats[i]));
    }
}

WorldPipeline::WorldPipeline() {}

size_t WorldPipeline::uniqueDispatchImageCount() const {
    std::set<const vk::DeviceLocalImage *> unique;
    for (const auto &slot : sharedImages_)
        for (const auto &image : slot)
            if (image) unique.insert(image.get());
    return unique.size();
}

void WorldPipeline::dumpSharedImages(const char *label) const {
    mcvr::log::error("Pipeline") << label << std::endl;
    for (size_t frameIndex = 0; frameIndex < sharedImages_.size(); frameIndex++) {
        for (size_t idx = 0; idx < sharedImages_[frameIndex].size(); idx++) {
            auto &img = sharedImages_[frameIndex][idx];
            if (!img) continue;
            mcvr::log::error("Pipeline") << "  frame=" << frameIndex << " idx=" << idx << " size=" << img->width()
                                         << "x" << img->height() << " fmt=" << img->vkFormat() << " image=0x"
                                         << std::hex << (uint64_t)img->vkImage() << std::dec << std::endl;
        }
    }
}

void WorldPipeline::init(std::shared_ptr<Framework> framework,
                         std::shared_ptr<Pipeline> pipeline,
                         std::vector<std::shared_ptr<WorldModuleRebuildState>> rebuildStates,
                         VkExtent2D renderExtent,
                         std::shared_ptr<mcvr::world::SceneService> reusableScene) {
    auto blueprint = pipeline->worldPipelineBlueprint();
    auditModuleNames_ = blueprint->moduleNames_;
    const auto isPathTracing = [](const auto &name) { return name == mcvr::world::PathTracingModule::NAME; };
    if (std::ranges::any_of(auditModuleNames_, isPathTracing)) {
        sceneService_ =
            reusableScene ? std::move(reusableScene) : std::make_shared<mcvr::world::SceneService>(framework);
    }
    auto imageFormats = blueprint->imageFormats_;
    imageFormats[0] = VK_FORMAT_R16G16B16A16_SFLOAT;
    for (size_t i = 0; i < blueprint->moduleNames_.size(); ++i) {
        if (blueprint->moduleNames_[i] == ToneMappingModule::NAME) {
            imageFormats[blueprint->modulesOutputIndices_[i][0]] = VK_FORMAT_R16G16B16A16_SFLOAT;
        } else if (blueprint->moduleNames_[i] == PostRenderModule::NAME) {
            imageFormats[blueprint->modulesInputIndices_[i][0]] = VK_FORMAT_R16G16B16A16_SFLOAT;
            imageFormats[blueprint->modulesOutputIndices_[i][0]] = VK_FORMAT_R16G16B16A16_SFLOAT;
        }
    }
    uint32_t frameNum = framework->recordingContextCount();
    viewCount_ = SceneRecordingScope::active() ? SceneRecordingScope::active()->viewCount : 1;

    worldModules_.resize(blueprint->moduleNames_.size());
    const bool singleRayTracing = std::ranges::count_if(blueprint->moduleNames_, isPathTracing) == 1;
    constexpr auto firstHitDepthPort = static_cast<size_t>(mcvr::world::WorldResourceId::OutFirstHitDepth);
    std::optional<uint32_t> auxiliaryDepth;
    sharedImages_.resize(frameNum,
                         std::vector<std::shared_ptr<vk::DeviceLocalImage>>(blueprint->imageFormats_.size(), nullptr));
    contexts_.resize(frameNum);
    VkExtent2D extent =
        renderExtent.width > 0 && renderExtent.height > 0 ? renderExtent : framework->swapchain()->vkExtent();
    renderExtent_ = extent;

    for (int frameIndex = 0; frameIndex < frameNum; frameIndex++) {
        if (frameIndex >= framesPerView()) {
            sharedImages_[frameIndex][0] = sharedImages_[frameIndex % framesPerView()][0];
            continue;
        }
        sharedImages_[frameIndex][0] = vk::DeviceLocalImage::create(
            framework->device(), framework->vma(), false, extent.width, extent.height, 1, imageFormats[0],
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    }
    for (int i = blueprint->moduleNames_.size() - 1; i >= 0; i--) {
#ifdef DEBUG
        mcvr::log::info("Pipeline") << "Is " << blueprint->moduleNames_[i] << " exist? "
                                    << (Pipeline::worldModuleConstructors.find(blueprint->moduleNames_[i]) !=
                                        Pipeline::worldModuleConstructors.end())
                                    << std::endl;
#endif
        worldModules_[i] = Pipeline::worldModuleConstructors[blueprint->moduleNames_[i]](framework, shared_from_this());

        auto &moduleInputIndices = blueprint->modulesInputIndices_[i];
        auto &moduleOutputIndices = blueprint->modulesOutputIndices_[i];
        if (isPathTracing(blueprint->moduleNames_[i])) worldOutputs_ = moduleOutputIndices;
        if (viewCount_ > 1 && isPathTracing(blueprint->moduleNames_[i])) {
            auxiliaryDepth = moduleOutputIndices.at(firstHitDepthPort);
        }

        auto attrCount = blueprint->attributeCounts_[i];
        auto attrKVs = blueprint->attributeKVs_[i];
        if (isPathTracing(blueprint->moduleNames_[i]) &&
            !mcvr::world::BuiltInWorldOptions::isBuiltInDefaultSelected(attrKVs)) {
            const auto buildConfig = ShaderPack::buildConfigFromRayTracingAttributes(attrKVs);
            std::string error;
            if (!mcvr::world::PathTracingModule::preflightExternalPack(framework, buildConfig, error)) {
                mcvr::log::error("Pipeline")
                    << "External algorithm pack failed preflight (" << buildConfig.shaderPackPath << "): " << error
                    << "; falling back to built-in Default" << std::endl;
                for (size_t k = 0; k + 1 < attrKVs.size(); k += 2) {
                    if (attrKVs[k] == "render_pipeline.module.ray_tracing.attribute.shader_pack_path") {
                        attrKVs[k + 1].clear();
                    }
                }
            }
        }
        worldModules_[i]->setAttributes(attrCount, attrKVs);

        auto computeUnusedMask = [&]() -> uint32_t {
            uint32_t unused = 0;
            for (size_t output = 0; output < moduleOutputIndices.size(); ++output) {
                const auto image = moduleOutputIndices[output];
                bool consumed = image == 0 || image == auxiliaryDepth;
                for (const auto &inputs : blueprint->modulesInputIndices_)
                    consumed |= std::find(inputs.begin(), inputs.end(), image) != inputs.end();
                if (!consumed) unused |= 1u << output;
            }
            return singleRayTracing ? unused : 0u;
        };

        if (auto pathTracing = std::dynamic_pointer_cast<mcvr::world::PathTracingModule>(worldModules_[i])) {
            pathTracing->setUnusedOutputMask(computeUnusedMask());
        }

        if (static_cast<size_t>(i) < rebuildStates.size() && rebuildStates[i] != nullptr) {
            worldModules_[i]->restoreRebuildState(rebuildStates[i]);
        }
        for (int frameIndex = 0; frameIndex < frameNum; frameIndex++) {
            // Views execute sequentially on the same command stream. Only dispatch images
            // alias across views; descriptors, SDK histories and final composites do not.
            if (frameIndex >= framesPerView()) sharedImages_[frameIndex] = sharedImages_[frameIndex % framesPerView()];
            { // output
                std::vector<std::shared_ptr<vk::DeviceLocalImage>> outputImages;
                std::vector<VkFormat> outputFormats;
                for (int j = 0; j < moduleOutputIndices.size(); j++) {
                    outputImages.push_back(sharedImages_[frameIndex][moduleOutputIndices[j]]);
                    outputFormats.push_back(imageFormats[moduleOutputIndices[j]]);
                }
                bool result = worldModules_[i]->setOrCreateOutputImages(outputImages, outputFormats, frameIndex);
                if (!result) {
                    mcvr::log::info("Pipeline") << blueprint->moduleNames_[i] << std::endl;
                    throw std::runtime_error("Output image not set properly");
                }
                for (int j = 0; j < moduleOutputIndices.size(); j++) {
                    sharedImages_[frameIndex][moduleOutputIndices[j]] = outputImages[j];
                }
            }

            { // input
                std::vector<std::shared_ptr<vk::DeviceLocalImage>> inputImages;
                std::vector<VkFormat> inputFormats;
                for (int j = 0; j < moduleInputIndices.size(); j++) {
                    inputImages.push_back(sharedImages_[frameIndex][moduleInputIndices[j]]);
                    inputFormats.push_back(imageFormats[moduleInputIndices[j]]);
                }
                bool result = worldModules_[i]->setOrCreateInputImages(inputImages, inputFormats, frameIndex);
                if (!result) throw std::runtime_error(blueprint->moduleNames_[i] + ": input image contract mismatch");
                for (int j = 0; j < moduleInputIndices.size(); j++) {
                    sharedImages_[frameIndex][moduleInputIndices[j]] = inputImages[j];
                }
            }
        }

        worldModules_[i]->build();
    }

    for (uint32_t i = 0; i < frameNum; i++) {
        contexts_[i] = WorldPipelineContext::create(framework->contexts()[i], shared_from_this());
        if (auxiliaryDepth) contexts_[i]->auxiliaryDepthImage = sharedImages_[i][*auxiliaryDepth];
        for (const auto &moduleContext : contexts_[i]->worldModuleContexts)
            moduleContext->worldPipelineContext = contexts_[i];
    }
}

std::vector<std::shared_ptr<WorldModule>> &WorldPipeline::worldModules() {
    return worldModules_;
}

std::vector<std::shared_ptr<WorldPipelineContext>> &WorldPipeline::contexts() {
    return contexts_;
}


std::filesystem::path WorldPipeline::builtInShader(const std::filesystem::path &path) {
    return Renderer::folderPath / "shaders" / path;
}

VkDescriptorSetLayoutBinding WorldPipeline::sceneTextureBinding() {
    constexpr VkShaderStageFlags stages = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                                          VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                                          VK_SHADER_STAGE_INTERSECTION_BIT_KHR | VK_SHADER_STAGE_VERTEX_BIT |
                                          VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    return {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4096, stages};
}

std::shared_ptr<vk::DescriptorTable> WorldPipeline::textureSnapshot(const std::shared_ptr<vk::Device> &device) {
    return textureBindings_.acquire([&](const auto &bindings) {
        auto table = vk::DescriptorTableBuilder{}
                         .beginDescriptorLayoutSet()
                         .beginDescriptorLayoutSetBinding()
                         .defineDescriptorLayoutSetBinding(sceneTextureBinding())
                         .endDescriptorLayoutSetBinding()
                         .endDescriptorLayoutSet()
                         .build(device);
        for (const auto &[slot, binding] : bindings) {
            const auto layout = (vk::formatAspects(binding.second->vkFormat()) & VK_IMAGE_ASPECT_DEPTH_BIT) != 0 ?
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL :
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            table->bindSamplerImage(binding.first, binding.second, layout, 0, 0, slot);
        }
        return table;
    });
}

void WorldPipeline::bindTexture(std::shared_ptr<vk::Sampler> sampler,
                                std::shared_ptr<vk::DeviceLocalImage> image,
                                int index) {
    textureBindings_.bind(index, {sampler, image});
    for (int i = 0; i < worldModules_.size(); i++) { worldModules_[i]->bindTexture(sampler, image, index); }
}

void WorldPipeline::onResourceReload() {
    if (sceneService_) sceneService_->invalidateSnapshots();
    for (const auto &module : worldModules_) {
        if (module != nullptr) { module->onResourceReload(); }
    }
}

void WorldPipeline::releaseWorldScene() {
    for (const auto &module : worldModules_) {
        if (module != nullptr) { module->releaseWorldScene(); }
    }
    for (const auto &context : contexts_) {
        if (context) context->publishedScene_.reset();
    }
    if (sceneService_) sceneService_->releaseWorld();
}

WorldPipelineContext::WorldPipelineContext(std::shared_ptr<FrameworkContext> frameworkContext,
                                           std::shared_ptr<WorldPipeline> worldPipeline)
    : frameworkContext(frameworkContext),
      worldPipeline(worldPipeline),
      outputImage(worldPipeline->sharedImages_[frameworkContext->frameIndex][0]) {
    auto &worldModules = worldPipeline->worldModules();
    for (int i = 0; i < worldModules.size(); i++) {
        worldModuleContexts.push_back(worldModules[i]->contexts()[frameworkContext->frameIndex]);
    }
}

std::shared_ptr<const mcvr::world::PublishedSceneSnapshot>
WorldPipelineContext::sceneForRecording(const FrameworkContext &context) const {
    if (!publishedScene_) return {};
    const auto pipeline = worldPipeline.lock();
    if (!pipeline || !pipeline->sceneService_) {
        mcvr::failure::invariant("Acquire scene snapshot", "The recording has no scene service");
    }
    return pipeline->sceneService_->acquireForRecording(publishedScene_, context);
}

std::shared_ptr<vk::DeviceLocalImage> WorldPipelineContext::pathTracingOutput(size_t port) const {
    const auto owner = worldPipeline.lock();
    const auto recording = frameworkContext.lock();
    if (!owner || !recording || port >= owner->worldOutputs_.size()) return nullptr;
    return owner->sharedImages_.at(recording->frameIndex).at(owner->worldOutputs_[port]);
}

void WorldPipelineContext::render() {
    auto context = frameworkContext.lock();
    auto framework = context->framework.lock();
    auto worldCommandBuffer = context->worldCommandBuffer;
    auto mainQueueIndex = framework->physicalDevice()->mainQueueIndex();

    // Offscreen attachments never use a presentation layout.
    if (outputImage && outputImage->imageLayout() == VK_IMAGE_LAYOUT_UNDEFINED) {
        VkImageLayout targetLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkPipelineStageFlags2 dstStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkAccessFlags2 dstAccess = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        worldCommandBuffer->barriersBufferImage({}, {{
                                                        .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                                                        .srcAccessMask = 0,
                                                        .dstStageMask = dstStage,
                                                        .dstAccessMask = dstAccess,
                                                        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                                        .newLayout = targetLayout,
                                                        .srcQueueFamilyIndex = mainQueueIndex,
                                                        .dstQueueFamilyIndex = mainQueueIndex,
                                                        .image = outputImage,
                                                        .subresourceRange = vk::wholeColorSubresourceRange,
                                                    }});
        outputImage->imageLayout() = targetLayout;
    }

    const auto pipeline = worldPipeline.lock();
    if (pipeline->sceneService_)
        publishedScene_ = pipeline->sceneService_->prepareFrame(context, pipeline->textureSnapshot(framework->device()),
                                                                pipeline->needsNamedTraversal);
    struct CloseSceneRecording {
        std::shared_ptr<const mcvr::world::PublishedSceneSnapshot> &snapshot;
        ~CloseSceneRecording() {
            snapshot.reset();
        }
    } closeSceneRecording{publishedScene_};
    for (int i = 0; i < worldModuleContexts.size(); i++) {
        auto name = pipeline->auditModuleNames_[i].c_str();
        mcvr::profile::Scope auditRecord(name);
        const int stamp = SceneRecordingScope::active() ?
                              -1 :
                              context->auditGpu.begin(worldCommandBuffer->vkCommandBuffer(), name, 3);
        mcvr::failure::runCheckedStage([&] { worldModuleContexts[i]->render(); });
        context->auditGpu.end(worldCommandBuffer->vkCommandBuffer(), stamp);
    }
    mcvr::replay::captureOutput(worldCommandBuffer, outputImage);

    worldCommandBuffer->barriersBufferImage(
        {}, {{
                .srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                                VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                .oldLayout = outputImage->imageLayout(),
                .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .srcQueueFamilyIndex = mainQueueIndex,
                .dstQueueFamilyIndex = mainQueueIndex,
                .image = outputImage,
                .subresourceRange = vk::wholeColorSubresourceRange,
            }});

    outputImage->imageLayout() = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}

std::map<std::string,
         std::function<std::shared_ptr<WorldModule>(std::shared_ptr<Framework>, std::shared_ptr<WorldPipeline>)>>
    Pipeline::worldModuleConstructors{};
std::map<std::string, std::pair<uint32_t, uint32_t>> Pipeline::worldModuleInOutImageNums{};
std::map<std::string, std::function<void()>> Pipeline::worldModuleStaticPreCloser{};
std::atomic<bool> Pipeline::nativeRebuildActive_{false};

void Pipeline::beginNativeRebuild() {
    nativeRebuildActive_.store(true, std::memory_order_release);
}

void Pipeline::endNativeRebuild() {
    nativeRebuildActive_.store(false, std::memory_order_release);
}

bool Pipeline::nativeRebuildActive() {
    return nativeRebuildActive_.load(std::memory_order_acquire);
}

void Pipeline::collectWorldModules() {
    worldModuleConstructors.clear();
    worldModuleInOutImageNums.clear();
    worldModuleStaticPreCloser.clear();

    auto framework = Renderer::instance().framework();

    using mcvr::world::PathTracingModule;
    worldModuleConstructors.emplace(PathTracingModule::NAME, [](auto framework, auto pipeline) {
        return PathTracingModule::create(framework, pipeline);
    });
    worldModuleInOutImageNums.emplace(
        PathTracingModule::NAME, std::make_pair(PathTracingModule::inputImageNum, PathTracingModule::outputImageNum));

    worldModuleConstructors.insert(std::make_pair(
        NrdModule::NAME, [](std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
            return NrdModule::create(framework, worldPipeline);
        }));

    worldModuleInOutImageNums.insert(
        std::make_pair(NrdModule::NAME, std::make_pair(NrdModule::inputImageNum, NrdModule::outputImageNum)));

    // Not working well, just leave it here
    // worldModuleConstructors.insert(std::make_pair(
    //     SvgfModule::NAME, [](std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
    //         return SvgfModule::create(framework, worldPipeline);
    //     }));

    // worldModuleInOutImageNums.insert(
    //     std::make_pair(SvgfModule::NAME, std::make_pair(SvgfModule::inputImageNum, SvgfModule::outputImageNum)));

    worldModuleConstructors.insert(
        std::make_pair(TemporalAccumulationModule::NAME,
                       [](std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
                           return TemporalAccumulationModule::create(framework, worldPipeline);
                       }));
    worldModuleInOutImageNums.insert(
        std::make_pair(TemporalAccumulationModule::NAME, std::make_pair(TemporalAccumulationModule::inputImageNum,
                                                                        TemporalAccumulationModule::outputImageNum)));

    worldModuleConstructors.insert(
        std::make_pair(FSRUpscalerModule::NAME,
                       [](std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
                           return FSRUpscalerModule::create(framework, worldPipeline);
                       }));
    worldModuleInOutImageNums.insert(std::make_pair(
        FSRUpscalerModule::NAME, std::make_pair(FSRUpscalerModule::inputImageNum, FSRUpscalerModule::outputImageNum)));

#ifdef MCVR_ENABLE_XESS
    if (framework != nullptr && framework->device() != nullptr &&
        framework->device()->isXessDeviceExtensionsCompatible()) {
        worldModuleConstructors.insert(std::make_pair(
            XessSrModule::NAME, [](std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
                return XessSrModule::create(framework, worldPipeline);
            }));
        worldModuleInOutImageNums.insert(std::make_pair(
            XessSrModule::NAME, std::make_pair(XessSrModule::inputImageNum, XessSrModule::outputImageNum)));
    } else {
        mcvr::log::error("Pipeline")
            << "[Pipeline] xess module skipped: incompatible instance/device extension requirements." << std::endl;
    }
#endif

    worldModuleConstructors.insert(
        std::make_pair(ToneMappingModule::NAME,
                       [](std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
                           return ToneMappingModule::create(framework, worldPipeline);
                       }));
    worldModuleInOutImageNums.insert(std::make_pair(
        ToneMappingModule::NAME, std::make_pair(ToneMappingModule::inputImageNum, ToneMappingModule::outputImageNum)));

    if (framework != nullptr && framework->device() != nullptr &&
        (framework->device()->isDlssDeviceExtensionsCompatible() ||
         framework->device()->isDlssSRDeviceExtensionsCompatible() ||
         framework->device()->isDlssFGDeviceExtensionsCompatible())) {
        bool result = DLSSModule::initNGXContext();
        if (result) worldModuleStaticPreCloser.emplace("dlss.ngx", DLSSModule::deinitNGXContext);
        if (result && DLSSModule::rrAvailable) {
            worldModuleConstructors.insert(
                std::make_pair(DLSSModule::NAME,
                               [](std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
                                   return DLSSModule::create(framework, worldPipeline);
                               }));
            worldModuleInOutImageNums.insert(std::make_pair(
                DLSSModule::NAME, std::make_pair(DLSSModule::inputImageNum, DLSSModule::outputImageNum)));
        } else {
            mcvr::log::error("Pipeline") << "[Pipeline] dlss module skipped: NGX initialization/query failed."
                                         << std::endl;
        }
        if (result && DLSSModule::srAvailable) {
            worldModuleConstructors.emplace(DLSSModule::SR_NAME,
                                            [](std::shared_ptr<Framework> f, std::shared_ptr<WorldPipeline> p) {
                                                return DLSSModule::create(f, p, false);
                                            });
            worldModuleInOutImageNums.emplace(DLSSModule::SR_NAME,
                                              std::make_pair(DLSSModule::srInputImageNum, DLSSModule::outputImageNum));
        }
    } else {
        mcvr::log::error("Pipeline")
            << "[Pipeline] dlss module skipped: incompatible instance/device extension requirements." << std::endl;
    }

    worldModuleConstructors.insert(
        std::make_pair(TemporalAccumulationModule::NAME,
                       [](std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
                           return TemporalAccumulationModule::create(framework, worldPipeline);
                       }));
    worldModuleInOutImageNums.insert(
        std::make_pair(TemporalAccumulationModule::NAME, std::make_pair(TemporalAccumulationModule::inputImageNum,
                                                                        TemporalAccumulationModule::outputImageNum)));

    worldModuleConstructors.insert(std::make_pair(
        PostRenderModule::NAME, [](std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
            return PostRenderModule::create(framework, worldPipeline);
        }));
    worldModuleInOutImageNums.insert(std::make_pair(
        PostRenderModule::NAME, std::make_pair(PostRenderModule::inputImageNum, PostRenderModule::outputImageNum)));

    // TODO: invoke extension's collection
}

Pipeline::Pipeline() {
#ifdef DEBUG
    mcvr::log::info("Pipeline") << "Pipeline init" << std::endl;
#endif
}

Pipeline::~Pipeline() {
#ifdef DEBUG
    mcvr::log::info("Pipeline") << "Pipeline deconstruct" << std::endl;
#endif
}

void Pipeline::init(std::shared_ptr<Framework> framework) {
    framework_ = framework;
    uiModule_ = UIModule::create(framework);
    contexts_ = std::make_shared<std::vector<std::shared_ptr<PipelineContext>>>();

    uint32_t size = framework->mainFrameSlotCount();
    contexts_->resize(size);

    for (int i = 0; i < size; i++) {
        contexts_->at(i) = PipelineContext::create(framework->contexts()[i], shared_from_this());
    }
}

bool Pipeline::buildWorldPipelineBlueprint(WorldPipelineBuildParams *params, bool runtimeOnly) {
    auto framework = framework_.lock();
    std::lock_guard lock(framework->recreateMtx());
    auto next = WorldPipelineBlueprint::create(params);
    if (!runtimeOnly) {
        beginNativeRebuild();
        worldPipelineBlueprint_ = std::move(next);
        isRecreationNeeded = true;
        return true;
    }

    // Render-thread JNI owns the producer gate until return. Already recorded frames
    // contain their own constants. Validate the entire graph before touching a module.
    const auto &live = lastGoodBlueprint_;
    if (!worldPipeline_ || !live || isRecreationNeeded || nativeRebuildActive() || live != worldPipelineBlueprint_ ||
        live->moduleNames_ != next->moduleNames_ || live->modulesInputIndices_ != next->modulesInputIndices_ ||
        live->modulesOutputIndices_ != next->modulesOutputIndices_ || live->imageFormats_ != next->imageFormats_ ||
        worldPipeline_->worldModules_.size() != next->moduleNames_.size())
        return false;
    auto edits = mcvr::world::runtimeEdits(next->moduleNames_, live->attributeKVs_, next->attributeKVs_);
    if (!edits) return false;
    for (auto &entry : *edits) {
        worldPipeline_->worldModules_[entry.index]->setAttributes(static_cast<int>(entry.pairs.size() / 2),
                                                                  entry.pairs);
    }
    worldPipelineBlueprint_ = std::move(next);
    lastGoodBlueprint_ = worldPipelineBlueprint_;
    mcvr::log::info("Pipeline") << "Applied runtime attributes to " << edits->size() << " modules" << std::endl;
    return true;
}

void Pipeline::recreate(std::shared_ptr<Framework> framework, bool resizeTargets, bool rebuildWorld, bool deferWorld) {
    // Framework has drained both queues. Drop old frame references before reallocating
    // large targets instead of retaining several entire worlds across successive resizes.
    contexts_->clear();
    if (resizeTargets) { uiModule_->resize(framework); }

    if (!deferWorld && (resizeTargets || rebuildWorld)) {
        using mcvr::world::PathTracingModule;
        const auto hasPathTracing = [](const auto &names) {
            return std::ranges::find(names, PathTracingModule::NAME) != names.end();
        };

        bool skipWorldRebuild = false;
        if (rebuildWorld && worldPipelineBlueprint_ != nullptr &&
            hasPathTracing(worldPipelineBlueprint_->moduleNames_)) {
            for (size_t i = 0; i < worldPipelineBlueprint_->moduleNames_.size(); ++i) {
                if (worldPipelineBlueprint_->moduleNames_[i] != PathTracingModule::NAME) { continue; }
                const auto &attrs = worldPipelineBlueprint_->attributeKVs_[i];
                if (mcvr::world::BuiltInWorldOptions::isBuiltInDefaultSelected(attrs)) { break; }

                const auto cfg = ShaderPack::buildConfigFromRayTracingAttributes(attrs);
                std::string error;
                if (!mcvr::world::PathTracingModule::preflightExternalPack(framework, cfg, error)) {
                    mcvr::log::error("Pipeline") << "External algorithm pack preflight rejected (" << cfg.shaderPackPath
                                                 << "): " << error << std::endl;
                    if (worldPipeline_ != nullptr && lastGoodBlueprint_ != nullptr) {
                        worldPipelineBlueprint_ = lastGoodBlueprint_;
                        skipWorldRebuild = !resizeTargets;
                        mcvr::log::info("Pipeline")
                            << "Preserved active world pipeline after external pack rejection" << std::endl;
                    }
                }
                break;
            }
        }

        if (!skipWorldRebuild) {
            std::shared_ptr<mcvr::world::SceneService> reusableScene;
            const bool sceneCompatible =
                worldPipeline_ && worldPipelineBlueprint_ && hasPathTracing(worldPipeline_->auditModuleNames_) &&
                hasPathTracing(worldPipelineBlueprint_->moduleNames_) &&
                worldPipeline_->contexts_.size() == framework->contexts().size() &&
                std::ranges::equal(worldPipeline_->contexts_, framework->contexts(), std::ranges::equal_to{},
                                   [](const auto &context) { return context->frameworkContext.lock(); });
            if (sceneCompatible) reusableScene = worldPipeline_->sceneService_;
            std::vector<std::shared_ptr<WorldModuleRebuildState>> rebuildStates;
            if (worldPipeline_ != nullptr && !mcvr::replay::active()) {
                rebuildStates.reserve(worldPipeline_->worldModules().size());
                for (const auto &module : worldPipeline_->worldModules()) {
                    rebuildStates.push_back(module == nullptr ? nullptr : module->captureRebuildState());
                }
            }
            if (worldPipeline_ != nullptr) {
                for (auto &module : worldPipeline_->worldModules()) { module->preClose(); }
            }
            worldPipeline_.reset();
            worldPipeline_ = worldPipelineBlueprint_ == nullptr ?
                                 nullptr :
                                 WorldPipeline::create(framework, shared_from_this(), std::move(rebuildStates),
                                                       VkExtent2D{}, std::move(reusableScene));
            if (worldPipeline_ != nullptr && worldPipelineBlueprint_ != nullptr) {
                lastGoodBlueprint_ = worldPipelineBlueprint_;
            }
        }
    }

    contexts_ = std::make_shared<std::vector<std::shared_ptr<PipelineContext>>>();

    uint32_t size = framework->mainFrameSlotCount();
    contexts_->resize(size);

    for (int i = 0; i < size; i++) {
        contexts_->at(i) = PipelineContext::create(framework->contexts()[i], shared_from_this());
    }
}

void Pipeline::activatePreparedWorld(std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> prepared) {
    if (worldPipeline_) throw std::logic_error("Initial preparation cannot replace an active world");
    worldPipeline_ = std::move(prepared);
    lastGoodBlueprint_ = worldPipelineBlueprint_;
    contexts_->clear();
    for (const auto &context : framework->contexts()) {
        contexts_->push_back(PipelineContext::create(context, shared_from_this()));
    }
}

void Pipeline::close() {
    if (worldPipeline_ != nullptr) {
        for (auto &module : worldPipeline_->worldModules()) {
            if (module != nullptr) { module->preClose(); }
        }
    }

    for (auto &destructor : worldModuleStaticPreCloser) { destructor.second(); }
    worldModuleStaticPreCloser.clear();
}

std::shared_ptr<PipelineContext> Pipeline::acquirePipelineContext(std::shared_ptr<FrameworkContext> context) {
    mcvr::FrameExecution::checkAccess("pipeline context", context.get());
    return contexts_->at(context->frameIndex);
}

std::vector<std::shared_ptr<PipelineContext>> &Pipeline::contexts() {
    return *contexts_;
}

void Pipeline::bindTexture(std::shared_ptr<vk::Sampler> sampler,
                           std::shared_ptr<vk::DeviceLocalImage> image,
                           int index) {
    if (worldPipeline_ != nullptr) worldPipeline_->bindTexture(sampler, image, index);
    uiModule_->bindTexture(sampler, image, index);
}

void Pipeline::onResourceReload() {
    if (worldPipeline_ != nullptr) { worldPipeline_->onResourceReload(); }
}

void Pipeline::releaseWorldScene() {
    if (worldPipeline_ != nullptr) { worldPipeline_->releaseWorldScene(); }
}

std::shared_ptr<UIModule> Pipeline::uiModule() {
    return uiModule_;
}

std::shared_ptr<WorldPipeline> Pipeline::worldPipeline() {
    return worldPipeline_;
}

std::shared_ptr<WorldPipelineBlueprint> Pipeline::worldPipelineBlueprint() {
    return worldPipelineBlueprint_;
}

PipelineContext::PipelineContext(std::shared_ptr<FrameworkContext> frameworkContext, std::shared_ptr<Pipeline> pipeline)
    : frameworkContext(frameworkContext),
      uiModuleContext(pipeline->uiModule()->contexts()[frameworkContext->frameIndex]),
      worldPipelineContext(pipeline->worldPipeline() == nullptr ?
                               nullptr :
                               pipeline->worldPipeline()->contexts()[frameworkContext->frameIndex]) {}

void PipelineContext::fuseWorld() {
    auto context = frameworkContext.lock();
    auto framework = context->framework.lock();
    if (!framework->isRunning()) return;
    context->worldRenderRequired = true;

    uiModuleContext->end();

    context->finishWorldInputs();
    context->recordingOverlayCommands()->bindDescriptorTable(uiModuleContext->overlayDescriptorTable,
                                                             VK_PIPELINE_BIND_POINT_GRAPHICS);
    uiModuleContext->syncToCommandBuffer();

    auto mainQueueIndex = framework->physicalDevice()->mainQueueIndex();
    auto overlayCommandBuffer = context->recordingOverlayCommands();

    overlayCommandBuffer->barriersBufferImage(
        {}, {
                {
                    .srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                                    VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                    .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    .srcQueueFamilyIndex = mainQueueIndex,
                    .dstQueueFamilyIndex = mainQueueIndex,
                    .image = worldPipelineContext->outputImage,
                    .subresourceRange = vk::wholeColorSubresourceRange,
                },
                {
                    .srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .oldLayout = uiModuleContext->overlayDrawColorImage->imageLayout(),
                    .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    .srcQueueFamilyIndex = mainQueueIndex,
                    .dstQueueFamilyIndex = mainQueueIndex,
                    .image = uiModuleContext->overlayDrawColorImage,
                    .subresourceRange = vk::wholeColorSubresourceRange,
                },
            });

    uiModuleContext->overlayDrawColorImage->imageLayout() = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

    // TODO: add to command buffer
    VkImageBlit imageBlit{};
    imageBlit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    imageBlit.srcSubresource.mipLevel = 0;
    imageBlit.srcSubresource.baseArrayLayer = 0;
    imageBlit.srcSubresource.layerCount = 1;
    imageBlit.srcOffsets[0] = {0, 0, 0};
    imageBlit.srcOffsets[1] = {static_cast<int>(worldPipelineContext->outputImage->width()),
                               static_cast<int>(worldPipelineContext->outputImage->height()), 1};
    imageBlit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    imageBlit.dstSubresource.mipLevel = 0;
    imageBlit.dstSubresource.baseArrayLayer = 0;
    imageBlit.dstSubresource.layerCount = 1;
    imageBlit.dstOffsets[0] = {0, 0, 0};
    imageBlit.dstOffsets[1] = {static_cast<int>(uiModuleContext->overlayDrawColorImage->width()),
                               static_cast<int>(uiModuleContext->overlayDrawColorImage->height()), 1};

    vkCmdBlitImage(overlayCommandBuffer->vkCommandBuffer(), worldPipelineContext->outputImage->vkImage(),
                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, uiModuleContext->overlayDrawColorImage->vkImage(),
                   uiModuleContext->overlayDrawColorImage->imageLayout(), 1, &imageBlit, VK_FILTER_LINEAR);

    overlayCommandBuffer->barriersBufferImage(
        {}, {
                {
                    .srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    .srcQueueFamilyIndex = mainQueueIndex,
                    .dstQueueFamilyIndex = mainQueueIndex,
                    .image = worldPipelineContext->outputImage,
                    .subresourceRange = vk::wholeColorSubresourceRange,
                },
                {
                    .srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .oldLayout = uiModuleContext->overlayDrawColorImage->imageLayout(),
                    .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    .srcQueueFamilyIndex = mainQueueIndex,
                    .dstQueueFamilyIndex = mainQueueIndex,
                    .image = uiModuleContext->overlayDrawColorImage,
                    .subresourceRange = vk::wholeColorSubresourceRange,
                },
            });

    uiModuleContext->overlayDrawColorImage->imageLayout() = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    worldPipelineContext->outputImage->imageLayout() = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    uiModuleContext->ensureHudlessTarget();
    framework->captureFrameGenerationHudless(*context, uiModuleContext->overlayDrawColorImage,
                                             uiModuleContext->hudlessColorImage);
    uiModuleContext->writeMainDepth(worldPipelineContext);
    uiModuleContext->captureMainAliases();
}
