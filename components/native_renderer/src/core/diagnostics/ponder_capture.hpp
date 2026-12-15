#pragma once
#include "core/vulkan/image_sync.hpp"
#include "audit_sink.hpp"
#include "canvas_series.hpp"
#include "core/logging.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/buffers.hpp"
#include "core/render/scene_scope.hpp"
#include "core/vulkan/image_format.hpp"
#include <filesystem>
#include <fstream>
#include <chrono>
#include <algorithm>
#include <cstdlib>

namespace mcvr::diagnostics {
// Temporary, opt-in capture. Retained until the recorded frame's fence retires.
// A GPU event also guards against writing unsubmitted/aborted capture buffers.
struct PonderCapture {
    struct Image {
        std::string name;
        std::shared_ptr<vk::HostVisibleBuffer> buffer;
        std::shared_ptr<vk::DeviceLocalImage> source;
        std::shared_ptr<vk::DeviceLocalBuffer> sourceBuffer;
    };
    std::shared_ptr<vk::Device> device;
    std::filesystem::path directory;
    std::vector<Image> images;
    CanvasSeries canvas;
    VkEvent completed = VK_NULL_HANDLE;
    bool sealed = false;

    ~PonderCapture() noexcept {
        try {
            std::ofstream status(directory / "status.txt");
            if (!sealed || vkGetEventStatus(device->vkDevice(), completed) != VK_EVENT_SET) {
                status << "INCOMPLETE: GPU completion marker not reached\n";
            } else {
                for (auto &image : images) {
                    image.buffer->downloadFromBuffer();
                    std::ofstream file(directory / (image.name + ".bin"), std::ios::binary);
                    file.write(static_cast<const char *>(image.buffer->mappedPtr()), image.buffer->size());
                    file.close();
                    if (!file) throw std::runtime_error("Capture write failed");
                }
                status << "COMPLETE\n";
            }
        } catch (const std::exception &e) {
            mcvr::log::error("PonderCapture") << "[PonderCapture] " << e.what() << std::endl;
        }
        if (completed) vkDestroyEvent(device->vkDevice(), completed, nullptr);
    }

    void copy(const std::shared_ptr<Framework> &framework,
              const std::shared_ptr<vk::CommandBuffer> &commands,
              const char *name,
              const std::shared_ptr<vk::DeviceLocalImage> &source) {
        uint32_t width = source->width(), height = source->height(), x = 0, y = 0;
        if (canvas.frames) {
            x = canvas.x;
            y = canvas.y;
            width = canvas.width;
            height = canvas.height;
        } else if (const auto text = std::getenv("RADIANCE_CAPTURE_CENTER_FRACTION")) {
            const float fraction = std::strtof(text, nullptr);
            if (fraction > 0.0f && fraction < 1.0f) {
                width = std::max(1u, uint32_t(width * fraction));
                height = std::max(1u, uint32_t(height * fraction));
                x = (source->width() - width) / 2;
                y = (source->height() - height) / 2;
            }
        }
        const size_t bytes = static_cast<size_t>(width) * height * vk::formatToByte(source->vkFormat());
        auto buffer = vk::HostVisibleBuffer::create(framework->vma(), device, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        const auto original = source->imageLayout();
        auto transition = [&](VkImageLayout before, VkImageLayout after) {
            commands->barriersBufferImage({}, {vk::imageBarrierFrom(source, before, after, VK_PIPELINE_STAGE_2_NONE,
                                                                    VK_ACCESS_2_NONE, vk::wholeColorSubresourceRange)});
        };
        transition(original, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageOffset = {int32_t(x), int32_t(y), 0};
        region.imageExtent = {width, height, 1};
        vkCmdCopyImageToBuffer(commands->vkCommandBuffer(), source->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               buffer->vkBuffer(), 1, &region);
        transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, original);
        std::ofstream manifest(directory / "images.tsv", std::ios::app);
        manifest << name << '\t' << width << '\t' << height << '\t' << static_cast<int>(source->vkFormat()) << '\t'
                 << bytes << '\n';
        std::ofstream(directory / "image-regions.tsv", std::ios::app)
            << name << '\t' << source->width() << '\t' << source->height() << '\t' << x << '\t' << y << '\n';
        images.push_back({name, buffer, source});
    }

    void copyBuffer(const std::shared_ptr<Framework> &framework,
                    const std::shared_ptr<vk::CommandBuffer> &commands,
                    const char *name,
                    const std::shared_ptr<vk::DeviceLocalBuffer> &source) {
        auto target =
            vk::HostVisibleBuffer::create(framework->vma(), device, source->size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        commands->barriersBufferImage(
            {{.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                              VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                              VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
              .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
              .dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
              .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
              .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
              .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
              .buffer = source}},
            {});
        VkBufferCopy region{0, 0, source->size()};
        vkCmdCopyBuffer(commands->vkCommandBuffer(), source->vkBuffer(), target->vkBuffer(), 1, &region);
        images.push_back({name, target, {}, source});
    }

    void seal(const std::shared_ptr<vk::CommandBuffer> &commands, NVSDK_NGX_Result result) {
        std::ofstream(directory / "rr-result.txt") << static_cast<unsigned int>(result) << '\n';
        sealCommands(commands);
    }

    void sealFsr(const std::shared_ptr<vk::CommandBuffer> &commands, bool accepted) {
        std::ofstream(directory / "dispatch.txt")
            << "FSR sdk-success=" << (accepted ? "true" : "false") << "; GPU completion is separate.\n";
        sealCommands(commands);
    }

    void sealCommands(const std::shared_ptr<vk::CommandBuffer> &commands) {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(commands->vkCommandBuffer(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                             1, &barrier, 0, nullptr, 0, nullptr);
        vkCmdSetEvent(commands->vkCommandBuffer(), completed, VK_PIPELINE_STAGE_TRANSFER_BIT);
        sealed = true;
    }

    static std::shared_ptr<PonderCapture> begin(const std::shared_ptr<Framework> &framework,
                                                const std::shared_ptr<Buffers> &buffers,
                                                const char *backend = "DLSS-RR") {
        if (!mcvr::audit::enabled(MCVR_AUDIT_CAPTURE)) return {};
        // Render-thread only. Explicit request files keep world, UI and FG captures independent.
        const bool fg = std::string_view(backend) == "FG";
        const bool display = std::string_view(backend) == "DISPLAY";
        const bool nrd = std::string_view(backend) == "NRD";
        const bool ui = SceneRecordingScope::active() != nullptr;
        struct Request {
            unsigned remaining = 0;
            CanvasSeries series;
            unsigned frame = 0;
            std::weak_ptr<Buffers> selected;
            std::filesystem::path root;
        };
        static Request requests[5];
        auto &[remaining, series, frame, selected, root] = requests[nrd ? 4 : display ? 3 : fg ? 1 : (ui ? 0 : 2)];
        const char *request = nrd     ? "radiance-nrd-capture.request" :
                              display ? "radiance-display-capture.request" :
                              fg      ? "radiance-fg-capture.request" :
                                        (ui ? "radiance-ponder-capture.request" : "radiance-world-capture.request");
        // A completed burst (or a destroyed scene) can accept a new request.
        // Request files are moved on acceptance, so this never auto-retriggers.
        if (!remaining || selected.expired()) {
            std::error_code ec;
            if (!std::filesystem::exists(request, ec)) return {};
            const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
            root = std::filesystem::path(nrd     ? "radiance-nrd-captures" :
                                         display ? "radiance-display-captures" :
                                         fg      ? "radiance-fg-captures" :
                                                   (ui ? "radiance-ponder-captures" : "radiance-world-captures")) /
                   std::to_string(stamp);
            std::filesystem::create_directories(root);
            std::filesystem::rename(request, root / "request.accepted");
            selected = buffers;
            frame = 0;
            const char *singleFrame = std::getenv("RADIANCE_CAPTURE_SINGLE_FRAME");
            remaining = display || fg || (singleFrame && std::string_view(singleFrame) == "1") ? 1u : 8u;
            if (display) {
                std::ifstream input(root / "request.accepted");
                series = CanvasSeries::read(input);
                if (series.frames) remaining = series.frames;
            }
            mcvr::log::info("PonderCapture") << "[PonderCapture] Accepted: " << root << std::endl;
        }
        --remaining;
        auto capture = std::make_shared<PonderCapture>();
        capture->canvas = series;
        capture->device = framework->device();
        capture->directory = root / ("frame-" + std::to_string(++frame));
        std::filesystem::create_directories(capture->directory);
        std::ofstream(capture->directory / "backend.txt") << backend << '\n';
        VkEventCreateInfo info{VK_STRUCTURE_TYPE_EVENT_CREATE_INFO};
        if (vkCreateEvent(capture->device->vkDevice(), &info, nullptr, &capture->completed) != VK_SUCCESS)
            throw std::runtime_error("Could not create capture completion event");
        auto writeUbo = [&](const char *name, const auto &buffer) {
            auto *ubo = static_cast<const vk::Data::WorldUBO *>(buffer->mappedPtr());
            std::ofstream file(capture->directory / name);
            file.precision(9);
            file << "jitter " << ubo->cameraJitter.x << ' ' << ubo->cameraJitter.y << '\n';
            file << "seed " << ubo->seed << '\n';
            file << "gameTime " << ubo->gameTime << '\n';
            file << "position " << ubo->cameraPos.x << ' ' << ubo->cameraPos.y << ' ' << ubo->cameraPos.z << '\n';
            file << "uiOwner " << ubo->uiPrimaryOwner << '\n';
            for (const auto &matrix : {ubo->cameraViewMat, ubo->cameraEffectedViewMat, ubo->cameraProjMat}) {
                for (int r = 0; r < 4; ++r) {
                    for (int c = 0; c < 4; ++c) file << matrix[c][r] << ' ';
                    file << '\n';
                }
            }
        };
        writeUbo("current-camera.txt", buffers->worldUniformBuffer());
        writeUbo("previous-camera.txt", buffers->lastWorldUniformBuffer());
        const auto *sampling = static_cast<const vk::Data::WorldUBO *>(buffers->worldUniformBuffer()->mappedPtr());
        std::ofstream(capture->directory / "sampling.txt")
            << "frame " << sampling->samplingFrameIndex << "\nseed " << sampling->samplingSeed << '\n';
        if (series.frames) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch();
            std::ofstream(capture->directory / "record-ns.txt")
                << std::chrono::duration_cast<std::chrono::nanoseconds>(stamp).count();
        } else if (display) {
            if (auto skyBuffer = buffers->skyUniformBuffer(); skyBuffer && skyBuffer->mappedPtr()) {
                const auto *sky = static_cast<const vk::Data::SkyUBO *>(skyBuffer->mappedPtr());
                std::ofstream file(capture->directory / "sky.txt");
                file.precision(9);
                file << "sun " << sky->sunDirection.x << ' ' << sky->sunDirection.y << ' ' << sky->sunDirection.z
                     << "\nweather " << sky->rainGradient << ' ' << sky->thunderGradient << '\n';
            }
        }
        framework->frameResourceRetainer().retain(capture);
        return capture;
    }
};
} // namespace mcvr::diagnostics
