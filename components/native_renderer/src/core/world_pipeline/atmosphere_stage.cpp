#include "core/world_pipeline/atmosphere_stage.hpp"

#include "core/diagnostics/frame_profile.hpp"
#include "core/render/render_framework.hpp"

#include <array>

namespace mcvr::world {
namespace {

    std::shared_ptr<vk::RenderPass> createColorRenderPass(const std::shared_ptr<vk::Device> &device, VkFormat format) {
        return vk::RenderPassBuilder{}
            .beginAttachmentDescription()
            .defineAttachmentDescription({
                .format = format,
                .samples = VK_SAMPLE_COUNT_1_BIT,
                .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            })
            .endAttachmentDescription()
            .beginAttachmentReference()
            .defineAttachmentReference({
                .attachment = 0,
                .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            })
            .endAttachmentReference()
            .beginSubpassDescription()
            .defineSubpassDescription({
                .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
                .colorAttachmentIndices = {0},
            })
            .endSubpassDescription()
            .build(device);
    }

    std::vector<std::shared_ptr<vk::Framebuffer>>
    createLayerFramebuffers(const std::shared_ptr<vk::Device> &device,
                            const std::shared_ptr<vk::DeviceLocalImage> &image,
                            const std::shared_ptr<vk::RenderPass> &renderPass) {
        std::vector<std::shared_ptr<vk::Framebuffer>> fbs;
        if (image->layer() == 1) {
            fbs.push_back(vk::FramebufferBuilder{}.beginAttachment().defineAttachment(image).endAttachment().build(
                device, renderPass));
            return fbs;
        }
        fbs.resize(image->layer());
        for (uint32_t layer = 0; layer < image->layer(); ++layer) {
            fbs[layer] = vk::FramebufferBuilder{}
                             .beginAttachment()
                             .defineAttachment(image, layer + 1)
                             .endAttachment()
                             .build(device, renderPass);
        }
        return fbs;
    }

    std::shared_ptr<vk::GraphicsPipeline>
    createFullScreenGraphicsPipeline(const std::shared_ptr<vk::Device> &device,
                                     const std::shared_ptr<vk::RenderPass> &renderPass,
                                     const std::shared_ptr<vk::Shader> &vertexShader,
                                     const std::shared_ptr<vk::Shader> &fragmentShader,
                                     const std::shared_ptr<vk::DescriptorTable> &layoutTable,
                                     uint32_t width,
                                     uint32_t height) {
        return vk::GraphicsPipelineBuilder{}
            .defineRenderPass(renderPass, 0)
            .beginShaderStage()
            .defineShaderStage(vertexShader, VK_SHADER_STAGE_VERTEX_BIT)
            .defineShaderStage(fragmentShader, VK_SHADER_STAGE_FRAGMENT_BIT)
            .endShaderStage()
            .defineVertexInputState<void>()
            .defineViewportScissorState({
                .viewport = {.x = 0.0f,
                             .y = 0.0f,
                             .width = static_cast<float>(width),
                             .height = static_cast<float>(height),
                             .minDepth = 0.0f,
                             .maxDepth = 1.0f},
                .scissor = {.offset = {.x = 0, .y = 0}, .extent = {.width = width, .height = height}},
            })
            .beginColorBlendAttachmentState()
            .defineDefaultColorBlendAttachmentState()
            .endColorBlendAttachmentState()
            .definePipelineLayout(layoutTable)
            .build(device);
    }

} // namespace

StageIOContract AtmosphereStage::skyContract() {
    return {
        .name = "atmosphere_sky",
        .reads = {"trans_lut"},
        .writes = {"trans_lut", "sky_cube"},
        .gpuSpanLabel = "pt-pass/trans_lut, pt-pass/sky_cube",
    };
}

StageIOContract AtmosphereStage::cloudContract() {
    return {
        .name = "atmosphere_volumetric_cloud",
        .reads = {"out:motion_vector", "out:first_hit_clear", "post_star_cloud_transmittance",
                  "volumetric_cloud_history"},
        .writes = {"volumetric_cloud_temporal", "volumetric_cloud_history", "out:radiance", "out:first_hit_clear",
                   "post_star_cloud_transmittance"},
        .gpuSpanLabel = "pt-pass/volumetric_cloud_temporal, pt-pass/volumetric_cloud_apply",
    };
}

void AtmosphereStage::appendShaderRequests(const BuiltInWorldOptions &options,
                                           const std::unordered_map<std::string, std::string> &worldExtraDefines,
                                           std::vector<CompiledShaderRequest> &outRequests) const {
    outRequests.push_back({
        .absolutePath = options.packRoot / "trans_lut/trans_lut.frag",
        .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
        .localDefines = worldExtraDefines,
    });
    for (uint32_t face = 0; face < 6; ++face) {
        auto faceDefs = worldExtraDefines;
        faceDefs["FACE"] = std::to_string(face);
        outRequests.push_back({
            .absolutePath = options.packRoot / "sky_cube/sky_cube.frag",
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .localDefines = std::move(faceDefs),
        });
    }
    outRequests.push_back({
        .absolutePath = options.packRoot / "volumetric_cloud/temporal.comp",
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
        .localDefines = worldExtraDefines,
    });
    outRequests.push_back({
        .absolutePath = options.packRoot / "volumetric_cloud/apply.comp",
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
        .localDefines = worldExtraDefines,
    });
}

void AtmosphereStage::buildPipelines(const std::shared_ptr<Framework> &framework,
                                     const WorldResources &resources,
                                     const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                                     size_t &shaderOffset) {
    const auto device = framework->device();
    const auto layoutTable = resources.descriptorTable(0);
    const auto vs = resources.fullScreenVertexShader();
    const uint32_t frameCount = resources.frameCount();

    const auto transImage0 = resources.imageFor(WorldResourceId::TransLut, 0);
    transLutPass_.renderPass = createColorRenderPass(device, transImage0->vkFormat());
    transLutPass_.framebuffers.resize(frameCount);
    for (uint32_t f = 0; f < frameCount; ++f) {
        transLutPass_.framebuffers[f] =
            createLayerFramebuffers(device, resources.imageFor(WorldResourceId::TransLut, f), transLutPass_.renderPass);
    }
    transLutPass_.pipelines = {createFullScreenGraphicsPipeline(device, transLutPass_.renderPass, vs,
                                                                compiledShaders[shaderOffset++], layoutTable,
                                                                transImage0->width(), transImage0->height())};

    const auto skyImage0 = resources.imageFor(WorldResourceId::SkyCube, 0);
    skyCubePass_.renderPass = createColorRenderPass(device, skyImage0->vkFormat());
    skyCubePass_.framebuffers.resize(frameCount);
    for (uint32_t f = 0; f < frameCount; ++f) {
        skyCubePass_.framebuffers[f] =
            createLayerFramebuffers(device, resources.imageFor(WorldResourceId::SkyCube, f), skyCubePass_.renderPass);
    }
    skyCubePass_.pipelines.resize(6);
    for (uint32_t face = 0; face < 6; ++face) {
        skyCubePass_.pipelines[face] =
            createFullScreenGraphicsPipeline(device, skyCubePass_.renderPass, vs, compiledShaders[shaderOffset++],
                                             layoutTable, skyImage0->width(), skyImage0->height());
    }

    cloudTemporalPipeline_ = vk::ComputePipelineBuilder{}
                                 .defineShader(compiledShaders[shaderOffset++])
                                 .definePipelineLayout(layoutTable)
                                 .build(device);
    cloudApplyPipeline_ = vk::ComputePipelineBuilder{}
                              .defineShader(compiledShaders[shaderOffset++])
                              .definePipelineLayout(layoutTable)
                              .build(device);
}

void AtmosphereStage::recordSky(StageFrameContext &frame, const WorldResources &resources) {
    auto cmd = frame.commandBuffer;
    const uint32_t f = frame.frameIndex;

    if (!frame.executionFlags->transLutReady) {
        GpuStageScope gpuScope(frame, "trans_lut");
        mcvr::profile::Scope profile("pt.pass-fullscreen");
        resources.transition(frame, {}, {}, WorldResourceId::TransLut);
        const auto target = resources.imageFor(WorldResourceId::TransLut, f);
        cmd->beginRenderPass({
            .renderPass = transLutPass_.renderPass,
            .framebuffer = transLutPass_.framebuffers[f][0],
            .renderAreaExtent = {target->width(), target->height()},
            .clearValues = {},
        });
        cmd->bindGraphicsPipeline(transLutPass_.pipelines[0])
            ->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_GRAPHICS)
            ->draw(3, 1)
            ->endRenderPass();
        frame.executionFlags->transLutReady = true;
    }

    {
        GpuStageScope gpuScope(frame, "sky_cube");
        mcvr::profile::Scope profile("pt.pass-fullscreen");
        resources.transition(frame, {WorldResourceId::TransLut}, {}, WorldResourceId::SkyCube);
        const auto target = resources.imageFor(WorldResourceId::SkyCube, f);
        for (uint32_t face = 0; face < 6; ++face) {
            cmd->beginRenderPass({
                .renderPass = skyCubePass_.renderPass,
                .framebuffer = skyCubePass_.framebuffers[f][face],
                .renderAreaExtent = {target->width(), target->height()},
                .clearValues = {},
            });
            cmd->bindGraphicsPipeline(skyCubePass_.pipelines[face])
                ->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_GRAPHICS)
                ->draw(3, 1)
                ->endRenderPass();
        }
    }
}

void AtmosphereStage::recordClouds(StageFrameContext &frame,
                                   const WorldResources &resources,
                                   const BuiltInWorldOptions &options) {
    if (!options.volumetricCloudTemporalActive()) {
        frame.executionFlags->cloudHistoryReady = false;
        return;
    }

    const uint32_t gx = (frame.renderWidth + 7u) / 8u;
    const uint32_t gy = (frame.renderHeight + 7u) / 8u;
    auto cmd = frame.commandBuffer;

    {
        GpuStageScope gpuScope(frame, "volumetric_cloud_temporal");
        mcvr::profile::Scope profile("pt.pass-compute");
        resources.transition(frame,
                             {WorldResourceId::OutMotionVector, WorldResourceId::OutFirstHitClear,
                              WorldResourceId::PostStarCloudTransmittance, WorldResourceId::VolumetricCloudHistory},
                             {WorldResourceId::VolumetricCloudTemporal, WorldResourceId::VolumetricCloudHistory},
                             std::nullopt, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
        cmd->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_COMPUTE)
            ->bindComputePipeline(cloudTemporalPipeline_);
        vkCmdDispatch(cmd->vkCommandBuffer(), gx, gy, 1);
    }

    {
        GpuStageScope gpuScope(frame, "volumetric_cloud_apply");
        mcvr::profile::Scope profile("pt.pass-compute");
        resources.transition(frame, {WorldResourceId::VolumetricCloudTemporal},
                             {WorldResourceId::OutRadiance, WorldResourceId::OutFirstHitClear,
                              WorldResourceId::PostStarCloudTransmittance},
                             std::nullopt, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
        cmd->bindDescriptorTable(frame.descriptorTable, VK_PIPELINE_BIND_POINT_COMPUTE)
            ->bindComputePipeline(cloudApplyPipeline_);
        vkCmdDispatch(cmd->vkCommandBuffer(), gx, gy, 1);
    }

    frame.executionFlags->cloudHistoryPingInput = !frame.executionFlags->cloudHistoryPingInput;
    frame.executionFlags->cloudHistoryReady = true;
}

void AtmosphereStage::preClose() {
    transLutPass_ = {};
    skyCubePass_ = {};
    cloudTemporalPipeline_.reset();
    cloudApplyPipeline_.reset();
}

} // namespace mcvr::world
