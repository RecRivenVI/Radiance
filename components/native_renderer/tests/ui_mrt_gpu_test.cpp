#define VMA_IMPLEMENTATION
#include "core/vulkan/shader.hpp"
#include "core/vulkan/staging_ring.hpp"
#include "core/vulkan/queue_signal_batch.hpp"
#include "core/render/ui_coverage.hpp"
#include "core/render/ui_mrt_source.hpp"
#include <glm/gtc/packing.hpp>
#include <array>
#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
namespace {
void check(VkResult result) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(result == VK_ERROR_DEVICE_LOST ? "VK_ERROR_DEVICE_LOST" :
                                                                  "MRT Vulkan error " + std::to_string(result));
}
#include "scene_gpu_environment.hpp"
#include "gpu_image_fixture.hpp"
struct Raster {
    VkDevice device;
    VkRenderPass pass{};
    VkFramebuffer framebuffer{};
    VkPipelineLayout layout{};
    VkShaderModule vertex{}, fragment{};
    std::array<VkPipeline, 3> pipelines{};
    ~Raster() {
        for (auto p : pipelines)
            if (p) vkDestroyPipeline(device, p, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (vertex) vkDestroyShaderModule(device, vertex, nullptr);
        if (fragment) vkDestroyShaderModule(device, fragment, nullptr);
        if (framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
        if (pass) vkDestroyRenderPass(device, pass, nullptr);
    }
};
struct Draw {
    glm::vec4 color, clip;
    uint32_t pipeline;
};
void exercise(Environment &e, const char *vertexPath, const char *fragmentPath) {
    using namespace mcvr::ui;
    std::ifstream file(fragmentPath);
    if (!file) throw std::runtime_error("Missing MRT fragment fixture");
    const std::string source{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const auto vertex = vk::Shader::compileGlslToSpv(vertexPath, VK_SHADER_STAGE_VERTEX_BIT);
    const auto fragment = vk::Shader::compileGlslToSpv(fragmentPath, VK_SHADER_STAGE_FRAGMENT_BIT, {}, {}, "", {},
                                                       mrtFragmentSource(source));
    GuideImage overlay(e, VK_FORMAT_R16G16B16A16_SFLOAT, 4, 1, VK_IMAGE_ASPECT_COLOR_BIT,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    GuideImage hudless(e, VK_FORMAT_R16G16B16A16_SFLOAT, 4, 1, VK_IMAGE_ASPECT_COLOR_BIT,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    GuideImage depth(e, VK_FORMAT_D32_SFLOAT, 4, 1, VK_IMAGE_ASPECT_DEPTH_BIT,
                     VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    Raster r{e.device};
    const auto module = [&](const auto &words, VkShaderModule &result) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = words.size() * 4;
        info.pCode = words.data();
        check(vkCreateShaderModule(e.device, &info, nullptr, &result));
    };
    module(vertex.spirv, r.vertex);
    module(fragment.spirv, r.fragment);
    std::array<VkAttachmentDescription, 3> attachments{};
    for (size_t i = 0; i < 3; ++i) {
        auto &a = attachments[i];
        a.format = i == 2 ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        a.finalLayout =
            i == 2 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    const std::array<VkAttachmentReference, 2> colors{
        {{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}}};
    const VkAttachmentReference z{2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 2;
    subpass.pColorAttachments = colors.data();
    subpass.pDepthStencilAttachment = &z;
    VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    pass.attachmentCount = 3;
    pass.pAttachments = attachments.data();
    pass.subpassCount = 1;
    pass.pSubpasses = &subpass;
    check(vkCreateRenderPass(e.device, &pass, nullptr, &r.pass));
    const std::array views{overlay.view, hudless.view, depth.view};
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = r.pass;
    fb.attachmentCount = 3;
    fb.pAttachments = views.data();
    fb.width = 4;
    fb.height = fb.layers = 1;
    check(vkCreateFramebuffer(e.device, &fb, nullptr, &r.framebuffer));
    const VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(e.device, &layout, nullptr, &r.layout));
    const VkColorBlendEquationEXT sourceOver{
        VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
        VK_BLEND_FACTOR_ONE,       VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD};
    const VkColorBlendEquationEXT modulation{VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_OP_ADD,
                                             VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE,       VK_BLEND_OP_ADD};
    for (uint32_t kind = 0; kind < 3; ++kind) {
        auto equation = kind == 1 ? modulation : sourceOver;
        const auto role = kind == 2 ? GuiRole::BackgroundEffect : GuiRole::Foreground;
        const auto secondary = hudlessBlend(
            role, kind == 1 ? DrawComposition::BackgroundModulation : DrawComposition::SourceOver, equation, 15u);
        coverageEquation(equation, false, role == GuiRole::BackgroundEffect);
        const auto blend = [](const VkColorBlendEquationEXT &eq, VkColorComponentFlags mask) {
            return VkPipelineColorBlendAttachmentState{VK_TRUE,
                                                       eq.srcColorBlendFactor,
                                                       eq.dstColorBlendFactor,
                                                       eq.colorBlendOp,
                                                       eq.srcAlphaBlendFactor,
                                                       eq.dstAlphaBlendFactor,
                                                       eq.alphaBlendOp,
                                                       mask};
        };
        const std::array blendAttachments{blend(equation, 15u), blend(secondary.equation, secondary.writeMask)};
        VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blending.attachmentCount = 2;
        blending.pAttachments = blendAttachments.data();
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = r.vertex;
        stages[0].pName = "main";
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = r.fragment;
        stages[1].pName = "main";
        VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        const VkViewport viewport{0, 0, 4, 1, 0, 1};
        const VkRect2D scissor{{0, 0}, {4, 1}};
        VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        view.viewportCount = view.scissorCount = 1;
        view.pViewports = &viewport;
        view.pScissors = &scissor;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipeline.stageCount = 2;
        pipeline.pStages = stages.data();
        pipeline.pVertexInputState = &input;
        pipeline.pInputAssemblyState = &assembly;
        pipeline.pViewportState = &view;
        pipeline.pRasterizationState = &raster;
        pipeline.pMultisampleState = &samples;
        pipeline.pDepthStencilState = &ds;
        pipeline.pColorBlendState = &blending;
        pipeline.layout = r.layout;
        pipeline.renderPass = r.pass;
        check(vkCreateGraphicsPipelines(e.device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &r.pipelines[kind]));
    }
    const glm::vec4 background(.25f, .5f, .75f, 0);
    const std::array<Draw, 4> draws{{{{1, 0, 0, .5f}, {0, 2, .3f, 0}, 0},
                                     {{.5f, .25f, .75f, 1}, {0, 4, .5f, 0}, 1},
                                     {{.2f, .3f, .4f, .4f}, {1, 4, .1f, 0}, 2},
                                     {{0, 0, 1, .25f}, {3, 4, .05f, 0}, 0}}};
    auto command = e.begin();
    std::array<VkClearValue, 3> clear{};
    std::memcpy(clear[0].color.float32, &background, 16);
    clear[1] = clear[0];
    clear[2].depthStencil.depth = 1;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = r.pass;
    begin.framebuffer = r.framebuffer;
    begin.renderArea = {{0, 0}, {4, 1}};
    begin.clearValueCount = 3;
    begin.pClearValues = clear.data();
    vkCmdBeginRenderPass(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
    for (const auto &draw : draws) {
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, r.pipelines[draw.pipeline]);
        vkCmdPushConstants(command, r.layout, range.stageFlags, 0, 32, &draw);
        vkCmdDraw(command, 3, 1, 0, 0);
    }
    vkCmdEndRenderPass(command);
    const std::array<VkImage, 2> outputImages{overlay.image, hudless.image};
    std::array<Buffer, 2> outputs;
    for (size_t i = 0; i < 2; ++i) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = outputImages[i];
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &barrier);
        outputs[i] = e.buffer(32, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {4, 1, 1};
        vkCmdCopyImageToBuffer(command, outputImages[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, outputs[i].handle, 1,
                               &copy);
    }
    e.submit(command, 1);
    for (const auto &output : outputs) check(vmaInvalidateAllocation(e.allocator, output.allocation, 0, VK_WHOLE_SIZE));
    const auto round = [](glm::vec4 value) {
        for (int i = 0; i < 4; ++i) value[i] = glm::unpackHalf1x16(glm::packHalf1x16(value[i]));
        return value;
    };
    for (uint32_t pixel = 0; pixel < 4; ++pixel) {
        glm::vec4 main = background, world = background;
        float depthValue = 1;
        for (const auto &draw : draws) {
            if (float(pixel) + .5f < draw.clip.x || float(pixel) + .5f >= draw.clip.y || draw.clip.z > depthValue)
                continue;
            depthValue = draw.clip.z;
            if (draw.pipeline == 1) {
                for (int c = 0; c < 3; ++c) {
                    main[c] *= draw.color[c];
                    world[c] *= draw.color[c];
                }
            } else {
                for (int c = 0; c < 3; ++c) main[c] = draw.color[c] * draw.color.a + main[c] * (1 - draw.color.a);
                if (draw.pipeline == 2)
                    for (int c = 0; c < 3; ++c) world[c] = draw.color[c] * draw.color.a + world[c] * (1 - draw.color.a);
                else
                    main.a = draw.color.a + main.a * (1 - draw.color.a);
            }
            main = round(main);
            world = round(world);
        }
        for (size_t image = 0; image < 2; ++image)
            for (uint32_t c = 0; c < 4; ++c) {
                const auto got =
                    glm::unpackHalf1x16(static_cast<const uint16_t *>(outputs[image].mapped)[pixel * 4 + c]);
                const auto expected = image ? world[c] : main[c];
                assert(std::isfinite(got) && std::abs(got - expected) < .002f);
            }
    }
    std::cout
        << "UI MRT: one render pass, two attachments, foreground isolation, background source-over/modulation, shared depth/discard and original early returns passed; no FG runtime enabled\n";
}
} // namespace
int main(int argc, char **argv) {
    try {
        if (argc != 3) throw std::runtime_error("Expected MRT vertex/fragment source paths");
        Environment e;
        if (!e.initialize(false, true)) return 77;
        exercise(e, argv[1], argv[2]);
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
