#include "core/vulkan/image_sync.hpp"
#include "core/render/view_frame.hpp"
#include "core/diagnostics/ponder_capture.hpp"
#include "core/logging.hpp"
#include "core/failure_state.hpp"
#include "dlss_frame_generation.hpp"
#include "dlss_module.hpp"
#include "fg_present_policy.hpp"
#include "core/diagnostics/fg_timing.hpp"
#include "core/diagnostics/device_loss_trace.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/render/buffers.hpp"
#include "core/render/modules/ui_module.hpp"
#include "core/render/ui_blur.hpp"
#include "core/world_pipeline/world_resources.hpp"
#include "core/render/streamline_runtime.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace {
template <class Image>
void transition(const std::shared_ptr<vk::CommandBuffer> &cmd,
                const std::shared_ptr<Image> &image,
                VkImageLayout layout) {
    cmd->barriersBufferImage({}, {vk::imageBarrierFrom(image, image->imageLayout(), layout, VK_PIPELINE_STAGE_2_NONE,
                                                       VK_ACCESS_2_NONE, vk::wholeColorSubresourceRange)});
    image->imageLayout() = layout;
}
} // namespace

DlssFrameGeneration::~DlssFrameGeneration() {
    mcvr::StreamlineRuntime::get().disableFG();
}

void DlssFrameGeneration::captureHudless(Framework &f,
                                         FrameworkContext &frame,
                                         const std::shared_ptr<vk::DeviceLocalImage> &color,
                                         const std::shared_ptr<vk::DeviceLocalImage> &target) {
    if (!DLSSModule::fgAvailable || failed_ || !target) return;
    if (hudless_.empty()) hudless_.resize(f.mainFrameSlotCount());
    auto &image = hudless_[frame.frameIndex];
    if (target->width() != color->width() || target->height() != color->height() ||
        target->vkFormat() != color->vkFormat())
        throw std::logic_error("HUD-less target differs from the owning UI attachment");
    image = target;
    auto cmd = frame.recordingOverlayCommands();
    const auto savedLayout = color->imageLayout();
    // World post-processing owns RGB, not GUI coverage. Establish alpha only at
    // the world/GUI boundary; arbitrary shader packs may leave world alpha at 1.
    if (coverageResetTables_.empty()) coverageResetTables_.resize(f.mainFrameSlotCount());
    auto &resetTable = coverageResetTables_[frame.frameIndex];
    if (!resetTable) {
        resetTable =
            vk::DescriptorTableBuilder{}
                .beginDescriptorLayoutSet()
                .beginDescriptorLayoutSetBinding()
                .defineDescriptorLayoutSetBinding({0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT})
                .endDescriptorLayoutSetBinding()
                .endDescriptorLayoutSet()
                .build(f.device());
        resetTable->bindImage(color, VK_IMAGE_LAYOUT_GENERAL, 0, 0);
        if (!coverageResetPipeline_) {
            auto shader = vk::Shader::create(
                f.device(), (Renderer::folderPath / "shaders/world/upscaler/dlss_ui_reset_comp.spv").string());
            coverageResetPipeline_ =
                vk::ComputePipelineBuilder{}.defineShader(shader).definePipelineLayout(resetTable).build(f.device());
        }
    }
    transition(cmd, color, VK_IMAGE_LAYOUT_GENERAL);
    cmd->bindDescriptorTable(resetTable, VK_PIPELINE_BIND_POINT_COMPUTE)->bindComputePipeline(coverageResetPipeline_);
    vkCmdDispatch(cmd->vkCommandBuffer(), (color->width() + 15) / 16, (color->height() + 15) / 16, 1);
    transition(cmd, color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    transition(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy copy{};
    copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.dstSubresource = copy.srcSubresource;
    copy.extent = {color->width(), color->height(), 1};
    vkCmdCopyImage(cmd->vkCommandBuffer(), color->vkImage(), color->imageLayout(), image->vkImage(),
                   image->imageLayout(), 1, &copy);
    transition(cmd, color, savedLayout);
    transition(cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    frame.fgHudlessCaptured = true;
}

bool DlssFrameGeneration::initialize(Framework &f,
                                     const std::shared_ptr<vk::DeviceLocalImage> &color,
                                     const std::shared_ptr<vk::DeviceLocalImage> &linearDepth) {
    attempted_ = true;
    device_ = f.device();
    auto &sl = mcvr::StreamlineRuntime::get();
    sl::DLSSGState limits{};
    if (!sl.slDLSSGGetState || !sl.check(sl.slDLSSGGetState(sl::ViewportHandle(0), limits, nullptr), "FG limits") ||
        limits.numFramesToGenerateMax < 1 || color->width() < limits.minWidthOrHeight ||
        color->height() < limits.minWidthOrHeight || f.swapchain()->presentMode() != VK_PRESENT_MODE_IMMEDIATE_KHR) {
        mcvr::log::error("DlssFrameGeneration")
            << "[Streamline] FG disabled: capability, output size or immediate presentation requirement not met"
            << std::endl;
        return false;
    }
    depth_.resize(f.mainFrameSlotCount());
    auto shader = vk::Shader::create(
        device_, (Renderer::folderPath / "shaders/world/upscaler/dlss_device_depth_comp.spv").string());
    for (uint32_t i = 0; i < f.mainFrameSlotCount(); ++i) {
        depth_[i] = vk::DeviceLocalImage::create(
            device_, f.vma(), false, linearDepth->width(), linearDepth->height(), 1, VK_FORMAT_R32_SFLOAT,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        auto table =
            vk::DescriptorTableBuilder{}
                .beginDescriptorLayoutSet()
                .beginDescriptorLayoutSetBinding()
                .defineDescriptorLayoutSetBinding({.binding = 0,
                                                   .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                                   .descriptorCount = 1,
                                                   .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT})
                .defineDescriptorLayoutSetBinding({.binding = 1,
                                                   .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                                   .descriptorCount = 1,
                                                   .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT})
                .endDescriptorLayoutSetBinding()
                .endDescriptorLayoutSet()
                .definePushConstant({.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = sizeof(glm::vec4)})
                .build(device_);
        table->bindImage(depth_[i], VK_IMAGE_LAYOUT_GENERAL, 0, 1);
        depthTables_.push_back(table);
    }
    depthPipeline_ =
        vk::ComputePipelineBuilder{}.defineShader(shader).definePipelineLayout(depthTables_[0]).build(device_);
    uiAlpha_.resize(f.mainFrameSlotCount());
    auto uiShader = vk::Shader::create(
        device_, (Renderer::folderPath / "shaders/world/upscaler/dlss_ui_coverage_comp.spv").string());
    for (uint32_t i = 0; i < f.mainFrameSlotCount(); ++i) {
        uiAlpha_[i] = vk::DeviceLocalImage::create(
            device_, f.vma(), false, color->width(), color->height(), 1, VK_FORMAT_R32_SFLOAT,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        auto table = vk::DescriptorTableBuilder{}
                         .beginDescriptorLayoutSet()
                         .beginDescriptorLayoutSetBinding()
                         .defineDescriptorLayoutSetBinding({.binding = 0,
                                                            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                                            .descriptorCount = 1,
                                                            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT})
                         .defineDescriptorLayoutSetBinding({.binding = 2,
                                                            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                                            .descriptorCount = 1,
                                                            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT})
                         .endDescriptorLayoutSetBinding()
                         .endDescriptorLayoutSet()
                         .build(device_);
        table->bindImage(uiAlpha_[i], VK_IMAGE_LAYOUT_GENERAL, 0, 2);
        uiTables_.push_back(table);
    }
    uiPipeline_ = vk::ComputePipelineBuilder{}.defineShader(uiShader).definePipelineLayout(uiTables_[0]).build(device_);
    return true;
}

std::shared_ptr<vk::DeviceLocalImage>
DlssFrameGeneration::record(Framework &f, FrameworkContext &frame, const std::shared_ptr<PipelineContext> &pipeline) {
    mcvr::fgdiag::Scope recordTiming(mcvr::fgdiag::Record);
    generated_ = false;
    if (const auto result = static_cast<VkResult>(asyncError_.exchange(0)); result != VK_SUCCESS) {
        mcvr::dlss::applyAsyncPresentResult(result, failed_, reset_, Renderer::options.presentationChanged);
        mcvr::log::warn("DlssFrameGeneration")
            << "[Streamline] asynchronous FG VkResult=" << result << " failed=" << failed_
            << " surfaceCheck=" << Renderer::options.presentationChanged << std::endl;
    }
    auto canvas = pipeline->uiModuleContext->overlayDrawColorImage;
    auto color = f.encodeDisplay(frame, canvas);
    if (!Renderer::options.dlssFrameGeneration && frame.worldRendered) {
        // The same explicit capture request works for the FG-off reference.
        // No SDK resources or HUD-less allocation are required for this probe.
        if (auto capture =
                mcvr::diagnostics::PonderCapture::begin(f.shared_from_this(), Renderer::instance().buffers(), "FG")) {
            capture->copy(f.shared_from_this(), frame.fuseCommandBuffer, "final-color", color);
            if (frame.fgHudlessCaptured)
                capture->copy(f.shared_from_this(), frame.fuseCommandBuffer, "hudless", hudless_[frame.frameIndex]);
            std::ofstream(capture->directory / "contract.txt")
                << "fgRequested=0\nscope=normal RGB reference; no FG inputs are tagged\n"
                << "affineBackgroundDraws=" << frame.fgAffineBackgroundDraws << "\n"
                << "weightedBlurPasses=" << frame.fgWeightedBlurPasses << "\n";
            capture->sealCommands(frame.fuseCommandBuffer);
        }
    }
    const auto guiDecision =
        frame.fgGui.decide(Renderer::options.dlssFrameGeneration, DLSSModule::fgAvailable, frame.worldRendered,
                           frame.fgGameFrame && frame.fgHudlessCaptured && bool(pipeline->worldPipelineContext));
    if (mcvr::audit::enabled(MCVR_AUDIT_CAPTURE))
        mcvr::log::info("DlssFrameGeneration")
            << "FG_INPUT frame=" << frame.frameIndex << " world=" << frame.worldRendered
            << " game=" << frame.fgGameFrame << " requested=" << Renderer::options.dlssFrameGeneration
            << " hudless=" << frame.fgHudlessCaptured << " reason=" << mcvr::dlss::reasonName(guiDecision)
            << " fullScreenBlur=" << frame.fgGui.fullScreenBlur
            << " backgroundReplaced=" << frame.fgGui.backgroundReplaced << std::endl;
    if (guiDecision != mcvr::dlss::GuiOffReason::None ||
        f.swapchain()->displayProfile().encoding == mcvr::display::Encoding::ScRgb) {
        reset_ = true;
        mcvr::StreamlineRuntime::get().disableFG(Renderer::options.dlssFrameGeneration && frame.worldRendered);
        return color;
    }
    const auto &world = *pipeline->worldPipelineContext;
    const auto linearDepth = world.pathTracingOutput(static_cast<size_t>(mcvr::world::WorldResourceId::OutLinearDepth));
    const auto motionVectors =
        world.pathTracingOutput(static_cast<size_t>(mcvr::world::WorldResourceId::OutMotionVector));
    if (!linearDepth || !motionVectors) {
        reset_ = true;
        mcvr::StreamlineRuntime::get().disableFG();
        return color;
    }
    if (!attempted_) failed_ = !initialize(f, color, linearDepth);
    if (failed_) {
        mcvr::StreamlineRuntime::get().disableFG();
        return color;
    }
    const auto &depth = depth_.at(frame.frameIndex);
    const auto &uiAlpha = uiAlpha_.at(frame.frameIndex);
    if (depth->width() != linearDepth->width() || depth->height() != linearDepth->height() ||
        uiAlpha->width() != color->width() || uiAlpha->height() != color->height()) {
        reset_ = true;
        mcvr::StreamlineRuntime::get().disableFG();
        return color;
    }
    auto cmd = frame.fuseCommandBuffer;
    const auto &ubo =
        *static_cast<vk::Data::WorldUBO *>(Renderer::instance().buffers()->worldUniformBuffer()->mappedPtr());
    auto table = depthTables_[frame.frameIndex];
    table->bindImage(linearDepth, VK_IMAGE_LAYOUT_GENERAL, 0, 0);
    transition(cmd, linearDepth, VK_IMAGE_LAYOUT_GENERAL);
    transition(cmd, depth, VK_IMAGE_LAYOUT_GENERAL);
    cmd->bindDescriptorTable(table, VK_PIPELINE_BIND_POINT_COMPUTE)->bindComputePipeline(depthPipeline_);
    const mcvr::view::Frame viewFrame{
        frame.frameIndex, 0, {depth->width(), depth->height()}, {uiAlpha->width(), uiAlpha->height()}, ubo, nullptr};
    viewFrame.validate();
    const auto &p = viewFrame.current.cameraProjMat;
    const glm::vec4 coefficients(p[2][2], p[3][2], p[2][3], p[3][3]);
    vkCmdPushConstants(cmd->vkCommandBuffer(), table->vkPipelineLayout(), VK_SHADER_STAGE_COMPUTE_BIT, 0,
                       sizeof(coefficients), &coefficients);
    vkCmdDispatch(cmd->vkCommandBuffer(), (depth->width() + 15) / 16, (depth->height() + 15) / 16, 1);
    auto hudless = f.encodeDisplay(frame, hudless_[frame.frameIndex], 1);
    transition(cmd, hudless, VK_IMAGE_LAYOUT_GENERAL);
    transition(cmd, uiAlpha, VK_IMAGE_LAYOUT_GENERAL);
    auto uiTable = uiTables_[frame.frameIndex];
    uiTable->bindImage(canvas, VK_IMAGE_LAYOUT_GENERAL, 0, 0);
    transition(cmd, canvas, VK_IMAGE_LAYOUT_GENERAL);
    cmd->bindDescriptorTable(uiTable, VK_PIPELINE_BIND_POINT_COMPUTE)->bindComputePipeline(uiPipeline_);
    vkCmdDispatch(cmd->vkCommandBuffer(), (uiAlpha->width() + 15) / 16, (uiAlpha->height() + 15) / 16, 1);
    transition(cmd, hudless, VK_IMAGE_LAYOUT_GENERAL);
    transition(cmd, uiAlpha, VK_IMAGE_LAYOUT_GENERAL);
    transition(cmd, depth, VK_IMAGE_LAYOUT_GENERAL);
    transition(cmd, motionVectors, VK_IMAGE_LAYOUT_GENERAL);
    auto &sl = mcvr::StreamlineRuntime::get();
    auto token = sl.frame();
    if (!token || !sl.slDLSSGSetOptions) return color;
    sl::DLSSGOptions options{};
    options.mode = sl::DLSSGMode::eOn;
    options.numFramesToGenerate = 1;
    // UIAlpha is the preferred input. Menu gating is explicit; the SDK's
    // optional automatic detector requires UIColorAndAlpha instead.
    options.flags = sl::DLSSGFlags::eRetainResourcesWhenOff;
    options.mvecDepthWidth = depth->width();
    options.mvecDepthHeight = depth->height();
    options.enableUserInterfaceRecomposition = sl::eTrue;
    options.onErrorCallback = [](const sl::APIError &error) {
        const auto result = static_cast<VkResult>(error.vkRes);
        asyncError_.store(static_cast<int>(result), std::memory_order_release);
        if (result == VK_ERROR_DEVICE_LOST) {
            mcvr::failure::record(mcvr::failure::Kind::deviceLost, result, "Streamline DLSS-G asynchronous callback");
            mcvr::diagnostics::device_loss::dump("Streamline DLSS-G asynchronous callback", result);
        }
    };
    const sl::ViewportHandle viewport(0);
    if (!sl.check(sl.slDLSSGSetOptions(viewport, options), "FG options")) {
        failed_ = true;
        sl.disableFG();
        return color;
    }
    const glm::dvec3 position(ubo.cameraPos);
    const bool restart = reset_ || glm::length(position - previousPosition_) > 64.0 ||
                         glm::length(position - reconstructionOrigin_) > mcvr::view::reconstructionOriginRange;
    if (restart) reconstructionOrigin_ = position;
    // Depth and motion describe the effected camera, including view bobbing.
    // Keep both matrices in one stable local space, as in RR and SR.
    const auto view = mcvr::view::reconstructionView(ubo.cameraEffectedViewMat, position, reconstructionOrigin_);
    const auto previous =
        restart ? glm::mat4(1) : previousProjection_ * previousView_ * glm::inverse(view) * ubo.cameraProjMatInv;
    auto constants = mcvr::slConstants(viewFrame.inputSize, viewFrame.current.cameraJitter, view, p, previous, restart);
    if (!sl.check(sl.slSetConstants(constants, *token, viewport), "FG constants")) {
        failed_ = true;
        sl.disableFG();
        return color;
    }
    const std::shared_ptr<vk::DeviceLocalImage> images[]{depth, motionVectors, hudless, uiAlpha};
    const sl::BufferType types[]{sl::kBufferTypeDepth, sl::kBufferTypeMotionVectors, sl::kBufferTypeHUDLessColor,
                                 sl::kBufferTypeUIAlpha};
    std::array<sl::Resource, 4> resources{};
    std::vector<sl::ResourceTag> tags;
    for (unsigned i = 0; i < 4; ++i) {
        auto &image = *images[i];
        auto &r = resources[i];
        r = sl::Resource(sl::ResourceType::eTex2d, (void *)image.vkImage(), nullptr, (void *)image.vkImageView(),
                         VK_IMAGE_LAYOUT_GENERAL);
        r.width = image.width();
        r.height = image.height();
        r.nativeFormat = image.vkFormat();
        r.mipLevels = 1;
        r.arrayLayers = 1;
        r.flags = 0;
        r.usage = i == 2 ? VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT :
                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        sl::Extent extent{0, 0, r.width, r.height};
        tags.emplace_back(&r, types[i], sl::ResourceLifecycle::eValidUntilPresent, &extent);
    }
    if (auto capture =
            mcvr::diagnostics::PonderCapture::begin(f.shared_from_this(), Renderer::instance().buffers(), "FG")) {
        capture->copy(f.shared_from_this(), cmd, "final-color", color);
        capture->copy(f.shared_from_this(), cmd, "hudless", hudless);
        capture->copy(f.shared_from_this(), cmd, "ui-alpha", uiAlpha);
        std::ofstream(capture->directory / "contract.txt")
            << "standard=Final=PremultipliedUI+(1-alpha)*Hudless\n"
            << "fgRequested=1\n"
            << "nonSourceOverDraws=" << frame.fgBackgroundDependentDraws << "\n"
            << "affineBackgroundDraws=" << frame.fgAffineBackgroundDraws << "\n"
            << "weightedBlurPasses=" << frame.fgWeightedBlurPasses << "\n"
            << "scope=real-frame inputs; generated pixels and visual quality are not validated by this capture\n";
        capture->sealCommands(cmd);
    }
    if (frame.fgBackgroundDependentDraws && !backgroundLimitReported_) {
        mcvr::log::warn("DlssFrameGeneration")
            << "UI blend outside source-over and supported affine background replay observed; FG composition requires inspection."
            << std::endl;
        backgroundLimitReported_ = true;
    }
    const sl::Extent backbufferExtent{0, 0, color->width(), color->height()};
    tags.emplace_back(nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle::eValidUntilPresent, &backbufferExtent);
    if (!sl.check(sl.slSetTagForFrame(*token, viewport, tags.data(), uint32_t(tags.size()),
                                      (sl::CommandBuffer *)cmd->vkCommandBuffer()),
                  "FG tags")) {
        failed_ = true;
        sl.disableFG();
        return color;
    }
    previousProjection_ = p;
    previousView_ = view;
    previousPosition_ = position;
    generated_ = true;
    reset_ = false;
    return color; // Exactly one real present; Streamline owns generated presents.
}
