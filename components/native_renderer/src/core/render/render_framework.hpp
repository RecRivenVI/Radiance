#pragma once

#include "core/util/close_gate.hpp"
#include "core/diagnostics/gpu_profile.hpp"
#include "core/util/deferred_frame_commands.hpp"

#include "core/logging.hpp"
#include "core/render/frame_retention.hpp"
#include "common/shared.hpp"
#include "common/singleton.hpp"
#include "core/all_extern.hpp"
#include "core/render/modules/world/dlss/dlss_wrapper.hpp"
#include "core/render/modules/world/dlss/fg_present_policy.hpp"
#include "core/render/ui_coverage.hpp"
#include "core/render/pipeline.hpp"
#include "core/vulkan/all_core_vulkan.hpp"

#include <chrono>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class DlssFrameGeneration;
class Framework;
class Textures;
class UIModule;
struct UIModuleContext;
struct EntityFrameInputs;
namespace sl {
struct FrameToken;
}
namespace mcvr::scene {
class Spaces;
}

class FrameResourceRetainer : public SharedObject<FrameResourceRetainer> {
  public:
    FrameResourceRetainer(std::shared_ptr<Framework> framework);
    ~FrameResourceRetainer();

    template <typename T>
    void retain(std::shared_ptr<T> resource);
    template <typename T>
    void retainAsync(std::shared_ptr<T> resource);

    // `frameSerial` increases per acquired frame; `completedSerial` is the newest frame whose main-queue
    // fence has signaled. See mcvr::FrameRetention for the release rule.
    void beginFrame(uint64_t frameSerial, uint64_t completedSerial);
    // Swapchain recreation, device idle: releases everything and adopts the new frame count.
    void clearAfterGpuIdle(uint64_t currentFrameSerial);
    // Diagnostics: held groups, resources and the age of the oldest group in frames.
    std::string census();

  private:
    using Retention = mcvr::FrameRetention<std::shared_ptr<const void>>;
    void drainAsync();
    static uint64_t workerFrameSerial();
    Retention retention_;
    Retention asyncRetention_;
    uint32_t framesInFlight_ = 0;
    uint64_t currentSerial_ = 0;
    std::recursive_mutex mtx_;
    std::mutex asyncMtx_;
    std::condition_variable asyncCv_;
    std::deque<std::vector<Retention::Group>> asyncQueue_;
    bool asyncDraining_ = false;
    // Keep jthread last so background destruction finishes before member synchronization primitives tear down.
    std::jthread asyncWorker_;
};

class FrameworkContext : public SharedObject<FrameworkContext> {
  public:
    std::weak_ptr<Framework> framework;

    uint32_t frameIndex;
    uint32_t presentImageIndex = 0;
    bool lateImageAcquire = false;
    // Serial of the frame being recorded in this context, and of the last frame submitted with its
    // commandFinishedFence (0 before the first submission).
    uint64_t frameSerial = 0;
    uint64_t submittedSerial = 0;
    uint64_t chunkTraceSerial = 0;
    uint64_t uiPtRecordingGeneration = 0;

    std::shared_ptr<vk::Instance> instance;
    std::shared_ptr<vk::Window> window;
    std::shared_ptr<vk::PhysicalDevice> physicalDevice;
    std::shared_ptr<vk::Device> device;
    std::shared_ptr<vk::VMA> vma;
    std::shared_ptr<vk::Swapchain> swapchain;
    std::shared_ptr<vk::CommandPool> commandPool;
    std::shared_ptr<vk::Semaphore> imageAcquiredSemaphore = nullptr;
    std::shared_ptr<vk::Fence> commandFinishedFence;

    std::shared_ptr<vk::CommandBuffer> uploadCommandBuffer;
    std::shared_ptr<vk::CommandBuffer> overlayCommandBuffer;
    std::shared_ptr<vk::CommandBuffer> worldCommandBuffer;
    std::shared_ptr<vk::CommandBuffer> preWorldCommandBuffer;
    std::shared_ptr<vk::CommandBuffer> overlayContinuationBuffer;
    mcvr::DeferredFrameCommands<vk::CommandBuffer> uiPtCommands;
    std::shared_ptr<vk::CommandBuffer> fuseCommandBuffer;
    std::shared_ptr<vk::CommandBuffer> presentCommandBuffer;

    mcvr::profile::GpuFrame auditGpu;
    int auditUpload = -1, auditWorld = -1, auditOverlay = -1, auditFuse = -1;
    VkQueryPool frameTimestampQueryPool = VK_NULL_HANDLE;
    uint32_t gpuProfileSequence = 0;
    bool timestampQuerySubmitted = false;
    bool worldRenderRequired = false;
    bool worldInputsFinished = false;
    bool worldRendered = false;
    bool fgGameFrame = false;
    bool fgHudlessCaptured = false;
    uint32_t presentedSdkFrames = 0;
    mcvr::ui::GuiRole fgGuiRole = mcvr::ui::GuiRole::Foreground;
    mcvr::dlss::GuiFrameState fgGui;
    uint32_t fgBackgroundDependentDraws = 0;
    uint32_t fgAffineBackgroundDraws = 0;
    uint32_t fgWeightedBlurPasses = 0;
    bool frameSubmitted = false;
    std::vector<std::function<void(Textures &)>> pendingTextureUpdates;
    size_t pendingTextureBytes = 0;
    // The producer can fill this slot before the previously sealed slot finishes.
    bool splitWorldInputs = false;
    bool buildWorldEntities = false;
    std::unique_ptr<EntityFrameInputs> entityInputs;
    std::shared_ptr<std::vector<std::shared_ptr<vk::DeviceLocalBuffer>>> worldUploads;
    std::vector<std::function<void()>> pendingWorldUpdates;
    std::optional<vk::Data::WorldUBO> worldUniform;
    std::optional<vk::Data::SkyUBO> skyUniform;
    std::vector<vk::Data::TextureMapEntry> pendingTextureMapping;
    std::vector<std::shared_ptr<vk::Semaphore>> pendingChunkSemaphores;
    std::vector<std::function<void(vk::Data::WorldUBO &)>> cameraEffects;
    std::unique_ptr<mcvr::scene::Spaces> sceneSpaces;
    glm::dvec3 cameraPosition{};
    bool renderWorld = false;
    sl::FrameToken *streamlineToken = nullptr;
    bool streamlinePacing = false;
    struct Timeline {
        enum Event { Handoff, Worker, Inputs, Textures, Buffers, World, Compose, Acquire, Submit, Submitted, Count };
        std::array<uint64_t, Count> times{};
        uint64_t owner = 0;
    } timeline;
    void noteTimeline(Timeline::Event event);

    FrameworkContext(std::shared_ptr<Framework> framework, uint32_t frame_index);
    ~FrameworkContext();

    const std::shared_ptr<vk::CommandBuffer> &recordingOverlayCommands() const;
    std::shared_ptr<vk::DeviceLocalImage> composeFinal();
    void recordPresentCopy(const std::shared_ptr<vk::DeviceLocalImage> &finalColor);
    void finishWorldInputs();
    std::shared_ptr<vk::CommandBuffer> uiPtCommandStorage();
    std::shared_ptr<vk::CommandBuffer> beginUiPtCommands();
};

class DisplayOutput;

class Framework : public SharedObject<Framework> {
    friend FrameworkContext;
    friend FrameResourceRetainer;

  public:
    Framework();
    ~Framework();

    void init(GLFWwindow *window);
    VkResult acquireContext(bool lateImageAcquire = false, bool overlayOnly = false);
    VkResult acquireInputContext();
    VkResult activateProducerFrame();
    void deferInputAcquire();
    VkResult waitForInputLatencyBudget();
    VkResult waitFrameCompletion(const FrameworkContext &slot) const;
    VkResult dispatchFrame(bool menuFrame);
    VkResult finishExecutedFrame();
    VkResult submitCommand();
    VkResult present(bool trackPcl = true);
    VkResult presentToQueue(bool trackPcl = true);
    uint64_t frameSerial() const;
    void setMenuFrame(bool value) {
        menuFrame_ = value;
    }
    void captureFrameGenerationHudless(FrameworkContext &frame, const std::shared_ptr<vk::DeviceLocalImage> &color);
    void blurFrameGenerationHudless(FrameworkContext &frame,
                                    const vk::Data::OverlayPostUBO &parameters,
                                    const std::shared_ptr<vk::DeviceLocalImage> &color);
    std::shared_ptr<vk::DeviceLocalImage> frameGenerationHudless(FrameworkContext &frame) const;
    std::shared_ptr<vk::DeviceLocalImage>
    encodeDisplay(FrameworkContext &, const std::shared_ptr<vk::DeviceLocalImage> &, uint32_t role = 0);
    VkResult recreate(bool forcePresentation = false, bool checkSurface = true);
    VkResult warmupCurrentPipeline(const std::function<void(const char *, size_t, size_t)> &progress);
    VkResult waitDeviceIdle();
    VkResult waitRenderQueueIdle();
    VkResult waitBackendQueueIdle();
    VkResult flushForReadback();
    VkResult readPixels(int x, int y, int width, int height, int format, int type, void *destination);
    void close();
    bool isRunning() const;
    bool isDeviceLost() const noexcept;
    // Early rendering runs off the GLFW event thread and must never wait for window events.
    bool nonBlockingResize = false;
    VkResult lastFailure() const noexcept;
    std::string lastFailureDescription() const;
    VkResult recordFailure(VkResult result, const char *operation) noexcept;

    VkResult takeScreenshot(bool withUI, int width, int height, int channel, void *dstPointer);

    std::recursive_mutex &recreateMtx();

    std::shared_ptr<vk::Instance> instance();
    std::shared_ptr<vk::Window> window();
    std::shared_ptr<vk::PhysicalDevice> physicalDevice();
    std::shared_ptr<vk::Device> device();
    std::shared_ptr<vk::VMA> vma();
    std::shared_ptr<vk::Swapchain> swapchain();
    std::shared_ptr<vk::CommandPool> mainCommandPool();
    std::shared_ptr<vk::CommandPool> asyncCommandPool();

    std::shared_ptr<vk::CommandBuffer> worldAsyncCommandBuffer();

    std::vector<std::shared_ptr<vk::Fence>> &commandFinishedFences();
    std::vector<std::shared_ptr<FrameworkContext>> &contexts();
    uint32_t mainFrameSlotCount() const {
        return recordingSlotCount;
    }
    uint32_t recordingContextCount();
    std::shared_ptr<FrameworkContext> safeAcquireCurrentContext();
    std::shared_ptr<FrameworkContext> acquireOverlayContext();
    bool canReadProducerQueries() const;
    FrameworkContext *producerWorldInput();
    const FrameworkContext *worldInputSlot() const;
    void releaseWorldInputs();
    void prepareWorldComposition();
    void applyWorldUniforms(FrameworkContext &context);
    bool stageWorldUpdate(std::function<void()> update);
    std::shared_ptr<FrameworkContext> deferredTextureContext();

    std::shared_ptr<Pipeline> pipeline();

    FrameResourceRetainer &frameResourceRetainer();

    uint32_t beginGpuProfile();
    bool isGpuProfileReady(uint32_t sequence);
    uint64_t gpuProfileTimeNs(uint32_t sequence);
    uint32_t effectiveFrameRateLimit() const;

  private:
    VkResult finishPresentation(VkResult result, const FrameworkContext &frame);
    std::shared_ptr<FrameworkContext> recordingContext() const;
    VkResult acquireSwapchainImage(std::shared_ptr<vk::Semaphore> &semaphore, uint32_t &imageIndex);
    void resetProducerInputs(bool overlayAlreadyOpen);
    void prepareSharedProducerInputs();
    void applyWorldUpdates(FrameworkContext &context);
    void applyWorldInputs(FrameworkContext &context);
    std::shared_ptr<vk::Semaphore> acquireSemaphore();
    void recycleSemaphore(std::shared_ptr<vk::Semaphore> semaphore);
    void rebuildPresentationSemaphores();
    VkResult waitForDrawableWindow();
    void limitFrameRate(bool paced);
    VkResult inactiveResult() const;
    VkResult completeGpuProfile(const std::shared_ptr<FrameworkContext> &context);
    VkResult traceFrameTimeline(const FrameworkContext &context, const uint64_t (&timestamps)[2], uint64_t mask);
    void storeGpuProfileResult(uint32_t sequence, uint64_t durationNs);

  private:
    std::shared_ptr<vk::Instance> instance_;
    std::shared_ptr<vk::Window> window_;
    std::shared_ptr<vk::PhysicalDevice> physicalDevice_;
    std::shared_ptr<vk::Device> device_;
    std::shared_ptr<vk::Semaphore> frameTimeline_;
    std::shared_ptr<vk::VMA> vma_;
    std::shared_ptr<vk::Swapchain> swapchain_;
    std::shared_ptr<vk::CommandPool> mainCommandPool_;
    std::shared_ptr<vk::CommandPool> asyncCommandPool_;
    std::vector<std::shared_ptr<vk::CommandPool>> slotCommandPools_;

    std::vector<std::shared_ptr<vk::CommandBuffer>> uploadCommandBuffers_;
    std::vector<std::shared_ptr<vk::CommandBuffer>> overlayCommandBuffers_;
    std::vector<std::shared_ptr<vk::CommandBuffer>> worldCommandBuffers_;
    std::vector<std::shared_ptr<vk::CommandBuffer>> fuseCommandBuffers_;
    std::shared_ptr<vk::CommandBuffer> worldAsyncCommandBuffer_;

    std::unique_ptr<DlssFrameGeneration> frameGeneration_;
    std::unique_ptr<DisplayOutput> displayOutput_;
    std::shared_ptr<Pipeline> pipeline_;

    std::vector<std::shared_ptr<vk::Semaphore>> presentReadySemaphores_;
    std::vector<std::shared_ptr<vk::Fence>> commandFinishedFences_;

    std::vector<std::shared_ptr<FrameworkContext>> contexts_;

    std::shared_ptr<FrameworkContext> producerContext_;
    std::shared_ptr<FrameworkContext> submittedContext_;
    bool producerInputsPending_ = false;
    bool rebuildAfterRecording_ = false;
    bool forcePresentationRebuild_ = false;
    const uint32_t recordingSlotCount;
    uint32_t nextContextIndex_ = 0;
    std::queue<uint32_t> indexHistory_;

    std::queue<std::shared_ptr<vk::Semaphore>> recycledImageAcquiredSemaphores_;
    std::mutex acquiredSemaphoreMtx_;
    std::recursive_mutex recreateMtx_;
    std::chrono::steady_clock::time_point lastSurfaceCheck_{};
    bool suboptimalSwapchain_ = false;
    bool preparingInitialWorld_ = false;
    bool menuFrame_ = true;

    std::atomic_bool running_{true};
    mcvr::CloseGate closeGate_;
    std::atomic_bool worldDrawStarted_{false};
    std::chrono::steady_clock::time_point frameLimitAnchor_{};
    uint32_t frameLimitFps_ = 0;

    bool timelineClockAvailable_ = false;
    uint64_t previousGpuFrameSerial_ = 0, previousGpuEnd_ = 0;
    uint32_t timestampValidBits_ = 0;
    float timestampPeriodNs_ = 0.0F;
    uint32_t nextGpuProfileSequence_ = 1;
    std::map<uint32_t, uint64_t> completedGpuProfiles_;
    std::mutex gpuProfileMtx_;

    std::shared_ptr<FrameResourceRetainer> frameResourceRetainer_;
    uint64_t frameSerial_ = 0;
};

template <typename T>
void FrameResourceRetainer::retain(std::shared_ptr<T> resource) {
    std::unique_lock<std::recursive_mutex> lck(mtx_);

    if (resource != nullptr) {
        retention_.retain(resource, workerFrameSerial());

#ifdef DEBUG
        if constexpr (std::is_same_v<T, vk::DeviceLocalImage>) {
            mcvr::log::info("RenderFramework") << "Frame resource retainer enqueued image (" << resource->debugName
                                               << ") in frame: " << currentSerial_ << std::endl;
        }
#endif
    }
}

template <typename T>
void FrameResourceRetainer::retainAsync(std::shared_ptr<T> resource) {
    std::unique_lock<std::recursive_mutex> lck(mtx_);

    if (resource != nullptr) { asyncRetention_.retain(std::move(resource), workerFrameSerial()); }
}
