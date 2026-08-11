#include "core/logging.hpp"
#include "core/render/scene_scope.hpp"
#include "core/render/post_color_sync.hpp"
#include "core/render/modules/world/post_render/post_render_module.hpp"
#include "core/render/scene_release_policy.hpp"

#include "core/render/buffers.hpp"
#include "core/render/entities.hpp"
#include "core/render/modules/world/shader_pack/shader_pack.hpp"
#include "core/render/pipeline.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/util/parallel.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

using json = nlohmann::json;

namespace {

const RenderPass::ShaderVariant *findShaderVariant(const RenderPass &pass, std::string_view contentName) {
    auto variantIter = pass.shaderVariants.find(std::string(contentName));
    if (variantIter != pass.shaderVariants.end()) { return &variantIter->second; }

    variantIter = pass.shaderVariants.find("default");
    if (variantIter != pass.shaderVariants.end()) { return &variantIter->second; }

    return nullptr;
}


// void logShaderVariantSelectionOnce(const std::string &passName,
//                                    std::string_view contentName,
//                                    std::string_view variantName) {
//     static std::mutex mutex;
//     static std::set<std::string> loggedKeys;

//     const std::string key = passName + "|" + std::string(contentName) + "|" + std::string(variantName);

//     std::lock_guard<std::mutex> lock(mutex);
//     if (!loggedKeys.insert(key).second) { return; }

//     mcvr::log::error("PostRenderModule") << "[PostVariant] pass=" << passName << " content=" << contentName << "
//     variant=" << variantName
//               << std::endl;
// }

} // namespace

PostRenderModule::PostRenderModule() {}

void PostRenderModule::init(std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
    WorldModule::init(framework, worldPipeline);

    uint32_t size = framework->recordingContextCount();

    ldrImages_.resize(size);
    firstHitDepthImages_.resize(size);
    hdrImages_.resize(size);
    motionVectorImages_.resize(size);
    normalRoughnessImages_.resize(size);
    postRenderedImages_.resize(size);
    postRenderedInitialized_.assign(size, 0);
}

bool PostRenderModule::setOrCreateInputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                              std::vector<VkFormat> &formats,
                                              uint32_t frameIndex) {
    if (images.size() != inputImageNum) return false;

    auto framework = framework_.lock();
    if (images[0] == nullptr) {
        ldrImages_[frameIndex] = images[0] = vk::DeviceLocalImage::create(
            framework->device(), framework->vma(), false, width_, height_, 1, formats[0],
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    } else {
        if (images[0]->width() != width_ || images[0]->height() != height_) return false;
        ldrImages_[frameIndex] = images[0];
    }

    if (images[1] == nullptr) {
        firstHitDepthImages_[frameIndex] = images[1] = vk::DeviceLocalImage::create(
            framework->device(), framework->vma(), false, width_, height_, 1, formats[1],
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    } else {
        if (images[1]->width() != width_ || images[1]->height() != height_) return false;
        firstHitDepthImages_[frameIndex] = images[1];
    }

    if (images[2] == nullptr) {
        hdrImages_[frameIndex] = images[2] =
            vk::DeviceLocalImage::create(framework->device(), framework->vma(), false, width_, height_, 1, formats[2],
                                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    } else {
        if (images[2]->width() != width_ || images[2]->height() != height_) return false;
        hdrImages_[frameIndex] = images[2];
    }

    if (images[3] == nullptr) {
        motionVectorImages_[frameIndex] = images[3] =
            vk::DeviceLocalImage::create(framework->device(), framework->vma(), false, width_, height_, 1, formats[3],
                                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    } else {
        if (images[3]->width() != width_ || images[3]->height() != height_) return false;
        motionVectorImages_[frameIndex] = images[3];
    }

    if (images[4] == nullptr) {
        normalRoughnessImages_[frameIndex] = images[4] =
            vk::DeviceLocalImage::create(framework->device(), framework->vma(), false, width_, height_, 1, formats[4],
                                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    } else {
        if (images[4]->width() != width_ || images[4]->height() != height_) return false;
        normalRoughnessImages_[frameIndex] = images[4];
    }

    return true;
}

bool PostRenderModule::setOrCreateOutputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                               std::vector<VkFormat> &formats,
                                               uint32_t frameIndex) {
    if (images.size() != outputImageNum || images[0] == nullptr) return false;

    width_ = images[0]->width();
    height_ = images[0]->height();

    postRenderedImages_[frameIndex] = images[0];

    return true;
}

void PostRenderModule::setAttributes(int attributeCount, std::vector<std::string> &attributeKVs) {
    (void)attributeCount;
    (void)attributeKVs;
}


void PostRenderModule::build() {
#ifdef DEBUG
    using clock = std::chrono::steady_clock;
    using ms = std::chrono::duration<double, std::milli>;
    auto t0 = clock::now();
    auto printStep = [&t0](const char *label) {
        auto now = clock::now();
        mcvr::log::debug("PostRenderModule") << "Build " << label << ": " << ms(now - t0).count() << " ms" << std::endl;
        t0 = now;
    };

    mcvr::log::debug("PostRenderModule") << "Build started" << std::endl;
#endif

    auto framework = framework_.lock();
    auto worldPipeline = worldPipeline_.lock();
    uint32_t size = framework->recordingContextCount();
#ifdef DEBUG
    printStep("lock framework");
#endif

    initDescriptorTables();
#ifdef DEBUG
    printStep("initDescriptorTables");
#endif

    initImages();
#ifdef DEBUG
    printStep("initImages");
#endif

    initBuffers();
#ifdef DEBUG
    printStep("initBuffers");
#endif

    initRenderPass();
#ifdef DEBUG
    printStep("initRenderPass");
#endif

    initFrameBuffers();
#ifdef DEBUG
    printStep("initFrameBuffers");
#endif

    initPipeline(WorldPipeline::builtInShader({}));
#ifdef DEBUG
    printStep("initPipeline");
#endif

    contexts_.resize(size);

    for (int i = 0; i < size; i++) {
        contexts_[i] =
            PostRenderModuleContext::create(framework->contexts()[i], worldPipeline->contexts()[i], shared_from_this());
    }
#ifdef DEBUG
    printStep("initContexts");
#endif

#ifdef DEBUG
    printStep("ensureDynamicPipelines");

    mcvr::log::debug("PostRenderModule") << "Build completed" << std::endl;
#endif
}

std::vector<std::shared_ptr<WorldModuleContext>> &PostRenderModule::contexts() {
    return contexts_;
}

void PostRenderModule::bindTexture(std::shared_ptr<vk::Sampler> sampler,
                                   std::shared_ptr<vk::DeviceLocalImage> image,
                                   int index) {
    auto framework = framework_.lock();

    uint32_t size = framework->recordingContextCount();
    for (int i = 0; i < size; i++) {
        if (SceneRecordingScope::active() && i != framework->safeAcquireCurrentContext()->frameIndex) continue;
        if (descriptorTables_[i] != nullptr)
            descriptorTables_[i]->bindSamplerImage(sampler, image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 0,
                                                   index);
    }
}

void PostRenderModule::initDescriptorTables() {
    auto framework = framework_.lock();
    uint32_t size = framework->recordingContextCount();
    descriptorTables_.resize(size);
    samplers_.resize(size);
    postPassColorSamplers_.resize(size);
    postPassDepthSamplers_.resize(size);

    for (int i = 0; i < size; i++) {
        vk::DescriptorTableBuilder builder;
        builder
            .beginDescriptorLayoutSet() // set 0
            .beginDescriptorLayoutSetBinding()
            .defineDescriptorLayoutSetBinding({
                .binding = 0,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = 4096,
                .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 2,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .endDescriptorLayoutSetBinding()
            .endDescriptorLayoutSet()
            .beginDescriptorLayoutSet() // set 1
            .beginDescriptorLayoutSetBinding()
            .defineDescriptorLayoutSetBinding({
                .binding = 0,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .endDescriptorLayoutSetBinding()
            .endDescriptorLayoutSet()
            .beginDescriptorLayoutSet() // set 2
            .beginDescriptorLayoutSetBinding()
            .defineDescriptorLayoutSetBinding({
                .binding = 0,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .endDescriptorLayoutSetBinding()
            .endDescriptorLayoutSet()
            .beginDescriptorLayoutSet() // set 3
            .beginDescriptorLayoutSetBinding()
            .defineDescriptorLayoutSetBinding({
                .binding = 0,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 2,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 3,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .defineDescriptorLayoutSetBinding({
                .binding = 4,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            })
            .endDescriptorLayoutSetBinding()
            .endDescriptorLayoutSet();


        descriptorTables_[i] = builder.build(framework->device());

        samplers_[i] = vk::Sampler::create(framework->device(), VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR,
                                           VK_SAMPLER_ADDRESS_MODE_REPEAT);
        postPassColorSamplers_[i] =
            vk::Sampler::create(framework->device(), VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR,
                                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        postPassDepthSamplers_[i] =
            vk::Sampler::create(framework->device(), VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    }
}

void PostRenderModule::initImages() {
    auto framework = framework_.lock();
    auto device = framework->device();
    auto vma = framework->vma();
    uint32_t size = framework->recordingContextCount();

    worldPostDepthImages_.resize(size);

    for (int i = 0; i < size; i++) {
        descriptorTables_[i]->bindImage(firstHitDepthImages_[i], VK_IMAGE_LAYOUT_GENERAL, 0, 2);
        descriptorTables_[i]->bindSamplerImage(postPassColorSamplers_[i], postRenderedImages_[i],
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 3, 0, 0);
        descriptorTables_[i]->bindSamplerImage(postPassDepthSamplers_[i], firstHitDepthImages_[i],
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 3, 1, 0);
        descriptorTables_[i]->bindSamplerImage(postPassColorSamplers_[i], hdrImages_[i],
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 3, 2, 0);
        descriptorTables_[i]->bindSamplerImage(postPassColorSamplers_[i], motionVectorImages_[i],
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 3, 3, 0);
        descriptorTables_[i]->bindSamplerImage(postPassColorSamplers_[i], normalRoughnessImages_[i],
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 3, 4, 0);

        worldPostDepthImages_[i] = vk::DeviceLocalImage::create(
            device, vma, false, width_, height_, 1, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    }
}

void PostRenderModule::initBuffers() {}

void PostRenderModule::initRenderPass() {
    auto device = framework_.lock()->device();
    worldPostColorToDepthRenderPass_ = vk::RenderPassBuilder{}
                                           .beginAttachmentDescription()
                                           .defineAttachmentDescription({
                                               // depth
                                               .format = worldPostDepthImages_[0]->vkFormat(),
                                               .samples = VK_SAMPLE_COUNT_1_BIT,
                                               .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                               .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                               .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                               .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                               .initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                               .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                           })
                                           .endAttachmentDescription()
                                           .beginAttachmentReference()
                                           .defineAttachmentReference({
                                               .attachment = 0,
                                               .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                           })
                                           .endAttachmentReference()
                                           .beginSubpassDescription()
                                           .defineSubpassDescription({
                                               .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
                                               .colorAttachmentIndices = {},
                                               .depthStencilAttachmentIndex = 0,
                                           })
                                           .endSubpassDescription()
                                           .build(device);
}

void PostRenderModule::initFrameBuffers() {
    auto framework = framework_.lock();
    auto device = framework->device();
    uint32_t size = framework->recordingContextCount();

    worldPostColorToDepthFramebuffers_.resize(size);

    for (int i = 0; i < size; i++) {
        worldPostColorToDepthFramebuffers_[i] = vk::FramebufferBuilder{}
                                                    .beginAttachment()
                                                    .defineAttachment(worldPostDepthImages_[i])
                                                    .endAttachment()
                                                    .build(device, worldPostColorToDepthRenderPass_);
    }
}

void PostRenderModule::initPipeline(const std::filesystem::path &builtInShaders) {
    auto framework = framework_.lock();
    auto device = framework->device();

    worldPostColorToDepthVertShader_ =
        vk::Shader::create(device, (builtInShaders / "world/post_render/color_to_depth_vert.spv").string());
    worldPostColorToDepthFragShader_ =
        vk::Shader::create(device, (builtInShaders / "world/post_render/color_to_depth_frag.spv").string());

    worldPostColorToDepthPipeline_ =
        vk::GraphicsPipelineBuilder{}
            .defineRenderPass(worldPostColorToDepthRenderPass_, 0)
            .beginShaderStage()
            .defineShaderStage(worldPostColorToDepthVertShader_, VK_SHADER_STAGE_VERTEX_BIT)
            .defineShaderStage(worldPostColorToDepthFragShader_, VK_SHADER_STAGE_FRAGMENT_BIT)
            .endShaderStage()
            .defineVertexInputState<void>()
            .defineViewportScissorState({
                .viewport =
                    {
                        .x = 0,
                        .y = 0,
                        .width = static_cast<float>(worldPostDepthImages_[0]->width()),
                        .height = static_cast<float>(worldPostDepthImages_[0]->height()),
                        .minDepth = 0.0,
                        .maxDepth = 1.0,
                    },
                .scissor =
                    {
                        .offset = {.x = 0, .y = 0},
                        .extent =
                            {
                                .width = worldPostDepthImages_[0]->width(),
                                .height = worldPostDepthImages_[0]->height(),
                            },
                    },
            })
            .defineDepthStencilState({
                .depthTestEnable = VK_TRUE,
                .depthWriteEnable = VK_TRUE,
                .depthCompareOp = VK_COMPARE_OP_LESS,
                .depthBoundsTestEnable = VK_FALSE,
                .stencilTestEnable = VK_FALSE,
                .minDepthBounds = 0.0,
                .maxDepthBounds = 1.0,
            })
            .beginColorBlendAttachmentState()
            .endColorBlendAttachmentState()
            .definePipelineLayout(descriptorTables_[0])
            .build(device);
}

PostRenderModuleContext::PostRenderModuleContext(std::shared_ptr<FrameworkContext> frameworkContext,
                                                 std::shared_ptr<WorldPipelineContext> worldPipelineContext,
                                                 std::shared_ptr<PostRenderModule> postRenderModule)
    : WorldModuleContext(frameworkContext, worldPipelineContext),
      postRenderModule(postRenderModule),
      ldrImage(postRenderModule->ldrImages_[frameworkContext->frameIndex]),
      firstHitDepthImage(postRenderModule->firstHitDepthImages_[frameworkContext->frameIndex]),
      hdrImage(postRenderModule->hdrImages_[frameworkContext->frameIndex]),
      motionVectorImage(postRenderModule->motionVectorImages_[frameworkContext->frameIndex]),
      normalRoughnessImage(postRenderModule->normalRoughnessImages_[frameworkContext->frameIndex]),
      worldPostDepthImage(postRenderModule->worldPostDepthImages_[frameworkContext->frameIndex]),
      descriptorTable(postRenderModule->descriptorTables_[frameworkContext->frameIndex]),
      worldPostColorToDepthFramebuffer(
          postRenderModule->worldPostColorToDepthFramebuffers_[frameworkContext->frameIndex]),
      postRenderedImage(postRenderModule->postRenderedImages_[frameworkContext->frameIndex]) {}

void PostRenderModuleContext::render() {
    auto context = frameworkContext.lock();
    auto framework = context->framework.lock();
    auto worldCommandBuffer = context->worldCommandBuffer;
    auto mainQueueIndex = framework->physicalDevice()->mainQueueIndex();

    auto module = postRenderModule.lock();

    auto buffers = Renderer::instance().buffers();
    auto chooseSrc = [](VkImageLayout oldLayout, VkPipelineStageFlags2 fallbackStage, VkAccessFlags2 fallbackAccess,
                        VkPipelineStageFlags2 &outStage, VkAccessFlags2 &outAccess) {
        if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) {
            outStage = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
            outAccess = 0;
        } else {
            outStage = fallbackStage;
            outAccess = fallbackAccess;
        }
        if (SceneRecordingScope::active() && oldLayout != VK_IMAGE_LAYOUT_UNDEFINED)
            outStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    };

    if (module && module->postRenderedInitialized_.size() > context->frameIndex &&
        module->postRenderedInitialized_[context->frameIndex] == 0) {
        VkImageLayout targetLayout =
#ifdef USE_AMD
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
#else
            (SceneRecordingScope::active() ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL :
                                             VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
#endif
        VkPipelineStageFlags2 dstStage =
#ifdef USE_AMD
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
#else
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
#endif
        VkAccessFlags2 dstAccess =
#ifdef USE_AMD
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
#else
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
#endif
        worldCommandBuffer->barriersBufferImage({}, {{.srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                                                      .srcAccessMask = 0,
                                                      .dstStageMask = dstStage,
                                                      .dstAccessMask = dstAccess,
                                                      .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                                      .newLayout = targetLayout,
                                                      .srcQueueFamilyIndex = mainQueueIndex,
                                                      .dstQueueFamilyIndex = mainQueueIndex,
                                                      .image = postRenderedImage,
                                                      .subresourceRange = vk::wholeColorSubresourceRange}});
        postRenderedImage->imageLayout() = targetLayout;
        module->postRenderedInitialized_[context->frameIndex] = 1;
    }

    auto ensureLayout = [&](const std::shared_ptr<vk::DeviceLocalImage> &img, VkImageLayout targetLayout,
                            VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
        if (!img || img->imageLayout() == targetLayout) return;
        VkPipelineStageFlags2 srcStage = 0;
        VkAccessFlags2 srcAccess = 0;
        chooseSrc(img->imageLayout(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                  VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, srcStage, srcAccess);
        worldCommandBuffer->barriersBufferImage({}, {{.srcStageMask = srcStage,
                                                      .srcAccessMask = srcAccess,
                                                      .dstStageMask = dstStage,
                                                      .dstAccessMask = dstAccess,
                                                      .oldLayout = img->imageLayout(),
                                                      .newLayout = targetLayout,
                                                      .srcQueueFamilyIndex = mainQueueIndex,
                                                      .dstQueueFamilyIndex = mainQueueIndex,
                                                      .image = img,
                                                      .subresourceRange = vk::wholeColorSubresourceRange}});
        img->imageLayout() = targetLayout;
    };

    ensureLayout(postRenderedImage,
#ifdef USE_AMD
                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
#else
                 (SceneRecordingScope::active() ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL :
                                                  VK_IMAGE_LAYOUT_PRESENT_SRC_KHR),
#endif
                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    ensureLayout(firstHitDepthImage, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    if (worldPostDepthImage && worldPostDepthImage->imageLayout() != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        VkPipelineStageFlags2 srcStage = 0;
        VkAccessFlags2 srcAccess = 0;
        chooseSrc(worldPostDepthImage->imageLayout(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                  VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, srcStage, srcAccess);
        worldCommandBuffer->barriersBufferImage({}, {{.srcStageMask = srcStage,
                                                      .srcAccessMask = srcAccess,
                                                      .dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                                                      .dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                                                       VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                                      .oldLayout = worldPostDepthImage->imageLayout(),
                                                      .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                                      .srcQueueFamilyIndex = mainQueueIndex,
                                                      .dstQueueFamilyIndex = mainQueueIndex,
                                                      .image = worldPostDepthImage,
                                                      .subresourceRange = vk::wholeDepthSubresourceRange}});
        worldPostDepthImage->imageLayout() = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }

    descriptorTable->bindBuffer(buffers->worldUniformBuffer(), 1, 0);
    descriptorTable->bindBuffer(buffers->skyUniformBuffer(), 1, 1);
    descriptorTable->bindBuffer(Renderer::instance().buffers()->textureMappingBuffer(), 2, 0);

    {
        VkPipelineStageFlags2 srcStageDepth = 0;
        VkAccessFlags2 srcAccessDepth = 0;
        chooseSrc(worldPostDepthImage->imageLayout(),
                  VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                  VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, srcStageDepth, srcAccessDepth);

        VkPipelineStageFlags2 srcStageFirstHit = 0;
        VkAccessFlags2 srcAccessFirstHit = 0;
        chooseSrc(firstHitDepthImage->imageLayout(),
                  VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                  VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, srcStageFirstHit, srcAccessFirstHit);

        worldCommandBuffer->barriersBufferImage(
            {}, {{
                     .srcStageMask = srcStageDepth,
                     .srcAccessMask = srcAccessDepth,
                     .dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                     .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                     .oldLayout = worldPostDepthImage->imageLayout(),
                     .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                     .srcQueueFamilyIndex = mainQueueIndex,
                     .dstQueueFamilyIndex = mainQueueIndex,
                     .image = worldPostDepthImage,
                     .subresourceRange = vk::wholeDepthSubresourceRange,
                 },
                 {
                     .srcStageMask = srcStageFirstHit,
                     .srcAccessMask = srcAccessFirstHit,
                     .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                     .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                     .oldLayout = firstHitDepthImage->imageLayout(),
                     .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                     .srcQueueFamilyIndex = mainQueueIndex,
                     .dstQueueFamilyIndex = mainQueueIndex,
                     .image = firstHitDepthImage,
                     .subresourceRange = vk::wholeColorSubresourceRange,
                 }});
    }
    worldPostDepthImage->imageLayout() = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    firstHitDepthImage->imageLayout() = VK_IMAGE_LAYOUT_GENERAL;

    worldCommandBuffer->beginRenderPass({
        .renderPass = module->worldPostColorToDepthRenderPass_,
        .framebuffer = worldPostColorToDepthFramebuffer,
        .renderAreaExtent = {worldPostDepthImage->width(), worldPostDepthImage->height()},
        .clearValues = {{.depthStencil = {.depth = 1.0f}}},
    });
    worldPostDepthImage->imageLayout() = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    worldCommandBuffer->bindDescriptorTable(descriptorTable, VK_PIPELINE_BIND_POINT_GRAPHICS)
        ->bindGraphicsPipeline(module->worldPostColorToDepthPipeline_)
        ->draw(3, 1)
        ->endRenderPass();
    worldPostDepthImage->imageLayout() = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    {
        VkPipelineStageFlags2 srcStageLdr = 0;
        VkAccessFlags2 srcAccessLdr = 0;
        chooseSrc(ldrImage->imageLayout(),
                  mcvr::postColorSourceStages(VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                              VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                              VK_PIPELINE_STAGE_2_TRANSFER_BIT),
                  VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, srcStageLdr, srcAccessLdr);

        VkPipelineStageFlags2 srcStagePost = 0;
        VkAccessFlags2 srcAccessPost = 0;
        chooseSrc(postRenderedImage->imageLayout(),
                  mcvr::postColorSourceStages(VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                              VK_PIPELINE_STAGE_2_TRANSFER_BIT),
                  VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, srcStagePost, srcAccessPost);

        worldCommandBuffer->barriersBufferImage(
            {}, {{
                     .srcStageMask = srcStageLdr,
                     .srcAccessMask = srcAccessLdr,
                     .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                     VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                     .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                     .oldLayout = ldrImage->imageLayout(),
                     .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     .srcQueueFamilyIndex = mainQueueIndex,
                     .dstQueueFamilyIndex = mainQueueIndex,
                     .image = ldrImage,
                     .subresourceRange = vk::wholeColorSubresourceRange,
                 },
                 {
                     .srcStageMask = srcStagePost,
                     .srcAccessMask = srcAccessPost,
                     .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                     .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                     .oldLayout = postRenderedImage->imageLayout(),
                     .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     .srcQueueFamilyIndex = mainQueueIndex,
                     .dstQueueFamilyIndex = mainQueueIndex,
                     .image = postRenderedImage,
                     .subresourceRange = vk::wholeColorSubresourceRange,
                 }});
    }
    ldrImage->imageLayout() = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    postRenderedImage->imageLayout() = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

    // TODO: add to command buffer
    VkImageBlit imageBlit{};
    imageBlit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    imageBlit.srcSubresource.mipLevel = 0;
    imageBlit.srcSubresource.baseArrayLayer = 0;
    imageBlit.srcSubresource.layerCount = 1;
    imageBlit.srcOffsets[0] = {0, 0, 0};
    imageBlit.srcOffsets[1] = {static_cast<int>(ldrImage->width()), static_cast<int>(ldrImage->height()), 1};
    imageBlit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    imageBlit.dstSubresource.mipLevel = 0;
    imageBlit.dstSubresource.baseArrayLayer = 0;
    imageBlit.dstSubresource.layerCount = 1;
    imageBlit.dstOffsets[0] = {0, 0, 0};
    imageBlit.dstOffsets[1] = {static_cast<int>(postRenderedImage->width()),
                               static_cast<int>(postRenderedImage->height()), 1};

    vkCmdBlitImage(worldCommandBuffer->vkCommandBuffer(), ldrImage->vkImage(), ldrImage->imageLayout(),
                   postRenderedImage->vkImage(), postRenderedImage->imageLayout(), 1, &imageBlit, VK_FILTER_LINEAR);

    auto finalizePostRenderTarget = [&]() {
        VkPipelineStageFlags2 srcStagePost = 0;
        VkAccessFlags2 srcAccessPost = 0;
        chooseSrc(
            postRenderedImage->imageLayout(),
            mcvr::postColorSourceStages(VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT),
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, srcStagePost, srcAccessPost);

        worldCommandBuffer->barriersBufferImage(
            {}, {{
                    .srcStageMask = srcStagePost,
                    .srcAccessMask = srcAccessPost,
                    .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .oldLayout = postRenderedImage->imageLayout(),
#ifdef USE_AMD
                    .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
#else
                    .newLayout = (SceneRecordingScope::active() ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL :
                                                                  VK_IMAGE_LAYOUT_PRESENT_SRC_KHR),
#endif
                    .srcQueueFamilyIndex = mainQueueIndex,
                    .dstQueueFamilyIndex = mainQueueIndex,
                    .image = postRenderedImage,
                    .subresourceRange = vk::wholeColorSubresourceRange,
                }});
#ifdef USE_AMD
        postRenderedImage->imageLayout() = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
#else
        postRenderedImage->imageLayout() = (SceneRecordingScope::active() ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL :
                                                                            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
#endif
    };
    finalizePostRenderTarget();
    // Stable producer/consumer boundary for MainTarget depth conversion. Overlay
    // recording precedes world recording, while queue submission has world first.
    ensureLayout(firstHitDepthImage, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                 VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}
