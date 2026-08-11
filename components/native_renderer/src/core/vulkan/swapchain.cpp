#include "core/render/streamline_runtime.hpp"

#include "core/logging.hpp"
#include "core/failure_state.hpp"
#include "core/vulkan/swapchain.hpp"

#include "core/vulkan/device.hpp"
#include "core/vulkan/image.hpp"
#include "core/vulkan/physical_device.hpp"
#include "core/vulkan/window.hpp"

#include "core/render/renderer.hpp"

#include <algorithm>
#include <iostream>
#include <vector>

auto swapchainCout() {
    return mcvr::log::info("Swapchain");
}

auto swapchainCerr() {
    return mcvr::log::error("Swapchain");
}

vk::Swapchain::Swapchain(std::shared_ptr<PhysicalDevice> physicalDevice,
                         std::shared_ptr<Device> device,
                         std::shared_ptr<Window> window)
    : physicalDevice_(physicalDevice), device_(device), window_(window) {
    reconstruct();
}

namespace {
void setDisplayMetadata(VkDevice device, VkSwapchainKHR swapchain, const mcvr::display::Profile &profile) {
    if (profile.encoding == mcvr::display::Encoding::Pq && vkSetHdrMetadataEXT) {
        VkHdrMetadataEXT metadata{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
        metadata.displayPrimaryRed = {0.708f, 0.292f};
        metadata.displayPrimaryGreen = {0.170f, 0.797f};
        metadata.displayPrimaryBlue = {0.131f, 0.046f};
        metadata.whitePoint = {0.3127f, 0.3290f};
        metadata.maxLuminance = profile.peakNits;
        metadata.minLuminance = 0.005f;
        metadata.maxContentLightLevel = profile.peakNits;
        metadata.maxFrameAverageLightLevel = 0.f;
        vkSetHdrMetadataEXT(device, 1, &swapchain, &metadata);
    }
}
mcvr::display::Profile chooseDisplayProfile(const std::vector<VkSurfaceFormatKHR> &formats, GLFWwindow *window) {
    return mcvr::display::select(formats, Renderer::options.hdrEnabled, mcvr::display::monitor(window),
                                 Renderer::options.displayWhiteNits, Renderer::options.uiWhiteNits,
                                 Renderer::options.displayPeakNits);
}
} // namespace

VkExtent2D chooseSwapExtent(const VkSurfaceCapabilitiesKHR &surfaceCapabilities, uint32_t width, uint32_t height) {
    if (surfaceCapabilities.currentExtent.width == -1) {
        VkExtent2D swapChainExtent = {};

        swapChainExtent.width = std::min(std::max(width, surfaceCapabilities.minImageExtent.width),
                                         surfaceCapabilities.maxImageExtent.width);
        swapChainExtent.height = std::min(std::max(height, surfaceCapabilities.minImageExtent.height),
                                          surfaceCapabilities.maxImageExtent.height);
        return swapChainExtent;
    } else {
        return surfaceCapabilities.currentExtent;
    }
}

VkPresentModeKHR choosePresentMode(const std::vector<VkPresentModeKHR> presentModes) {
    const bool fg =
        Renderer::options.dlssFrameGeneration && mcvr::StreamlineRuntime::get().supported(sl::kFeatureDLSS_G);
    if (Renderer::options.vsync && !fg) { return VK_PRESENT_MODE_FIFO_KHR; }

    if (!fg && std::find(presentModes.begin(), presentModes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != presentModes.end()) {
        return VK_PRESENT_MODE_MAILBOX_KHR;
    }

    for (const auto &presentMode : presentModes) {
        if (presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR) { return presentMode; }
    }

    return VK_PRESENT_MODE_FIFO_KHR;
}

void vk::Swapchain::reconstruct() {
    const std::lock_guard latencyLock(latencyMutex_);
    // Find surface capabilities
    VkSurfaceCapabilitiesKHR surfaceCapabilities;
    if (const auto result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_->vkPhysicalDevice(),
                                                                      window_->vkSurface(), &surfaceCapabilities);
        result != VK_SUCCESS) {
        swapchainCerr() << "failed to acquire presentation surface capabilities" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    }

    maxExtent_ = surfaceCapabilities.maxImageExtent;
    minExtent_ = surfaceCapabilities.minImageExtent;

    // Determine number of images for swap chain
    imageCount_ = surfaceCapabilities.minImageCount + 1;
    imageCount_ = std::clamp(imageCount_, (uint32_t)2, (uint32_t)3);
    if (surfaceCapabilities.maxImageCount != 0 && imageCount_ > surfaceCapabilities.maxImageCount) {
        imageCount_ = surfaceCapabilities.maxImageCount;
    }

#ifdef DEBUG
    swapchainCout() << "using " << imageCount_ << " images for swap chain" << std::endl;
#endif

    // Find supported surface formats
    uint32_t formatCount;
    const auto formatCountResult = vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_->vkPhysicalDevice(),
                                                                        window_->vkSurface(), &formatCount, nullptr);
    if (formatCountResult != VK_SUCCESS || formatCount == 0) {
        swapchainCerr() << "failed to get number of supported surface formats" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime,
                             formatCountResult == VK_SUCCESS ? VK_ERROR_FORMAT_NOT_SUPPORTED : formatCountResult,
                             "vkGetPhysicalDeviceSurfaceFormatsKHR(count)");
    }

    std::vector<VkSurfaceFormatKHR> surfaceFormats(formatCount);
    if (const auto result = vkGetPhysicalDeviceSurfaceFormatsKHR(
            physicalDevice_->vkPhysicalDevice(), window_->vkSurface(), &formatCount, surfaceFormats.data());
        result != VK_SUCCESS) {
        swapchainCerr() << "failed to get supported surface formats" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkGetPhysicalDeviceSurfaceFormatsKHR(list)");
    }

// Select a surface format
#ifdef DEBUG
    for (int i = 0; i < formatCount; i++) {
        swapchainCout() << "Supported Format: " << surfaceFormats[i].format
                        << " ColorSpace: " << surfaceFormats[i].colorSpace << std::endl;
    }
#endif
    displayProfile_ = chooseDisplayProfile(surfaceFormats, window_->window());
    surfaceFormat_ = displayProfile_.surface;
    swapchainCout() << "Display output encoding=" << uint32_t(displayProfile_.encoding)
                    << " format=" << surfaceFormat_.format << " colorSpace=" << surfaceFormat_.colorSpace
                    << " referenceWhite=" << displayProfile_.referenceWhite << " uiWhite=" << displayProfile_.uiWhite
                    << " peakNits=" << displayProfile_.peakNits << std::endl;

    // Find supported present modes
    uint32_t presentModeCount;
    const auto presentCountResult = vkGetPhysicalDeviceSurfacePresentModesKHR(
        physicalDevice_->vkPhysicalDevice(), window_->vkSurface(), &presentModeCount, nullptr);
    if (presentCountResult != VK_SUCCESS || presentModeCount == 0) {
        swapchainCerr() << "failed to get number of supported presentation modes" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime,
                             presentCountResult == VK_SUCCESS ? VK_ERROR_INITIALIZATION_FAILED : presentCountResult,
                             "vkGetPhysicalDeviceSurfacePresentModesKHR(count)");
    }

    std::vector<VkPresentModeKHR> presentModes(presentModeCount);
    if (const auto result = vkGetPhysicalDeviceSurfacePresentModesKHR(
            physicalDevice_->vkPhysicalDevice(), window_->vkSurface(), &presentModeCount, presentModes.data());
        result != VK_SUCCESS) {
        swapchainCerr() << "failed to get supported presentation modes" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkGetPhysicalDeviceSurfacePresentModesKHR(list)");
    }

    presentMode_ = choosePresentMode(presentModes);
    swapchainCout() << "Selected Vulkan present mode=" << presentMode_ << std::endl;

    // Select swap chain size
    int framebufferWidth = 0, framebufferHeight = 0;
    GLFW_GetFramebufferSize(window_->window(), &framebufferWidth, &framebufferHeight);
    extent_ = chooseSwapExtent(surfaceCapabilities, framebufferWidth, framebufferHeight);

    // Determine transformation to use (preferring no transform)
    VkSurfaceTransformFlagBitsKHR surfaceTransform;
    if (surfaceCapabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) {
        surfaceTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    } else {
        surfaceTransform = surfaceCapabilities.currentTransform;
    }

    // Finally, create the swap chain
    VkSwapchainKHR oldSwapchain = swapchain_;

    VkSwapchainCreateInfoKHR createInfo = {};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = window_->vkSurface();
    createInfo.minImageCount = imageCount_;
    createInfo.imageFormat = surfaceFormat_.format;
    createInfo.imageColorSpace = surfaceFormat_.colorSpace;
    createInfo.imageExtent = extent_;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                            VK_IMAGE_USAGE_SAMPLED_BIT; // TODO: cancel VK_IMAGE_USAGE_SAMPLED_BIT
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.queueFamilyIndexCount = 0;
    createInfo.pQueueFamilyIndices = nullptr;
    createInfo.preTransform = surfaceTransform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode = presentMode_;
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = oldSwapchain;
    VkSwapchainLatencyCreateInfoNV latency{VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV};
    if (device_->nativeLatencyEnabled() && vkLatencySleepNV && vkSetLatencyMarkerNV && vkSetLatencySleepModeNV) {
        latency.latencyModeEnable = VK_TRUE;
        createInfo.pNext = &latency;
    }

    if (const auto result = vkCreateSwapchainKHR(device_->vkDevice(), &createInfo, nullptr, &swapchain_);
        result != VK_SUCCESS) {
        swapchainCerr() << "failed to create swap chain" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkCreateSwapchainKHR");
    } else {
#ifdef DEBUG
        swapchainCout() << "created swap chain" << std::endl;
#endif
    }

    setDisplayMetadata(device_->vkDevice(), swapchain_, displayProfile_);
    latencyMode_ = -1;
    lastPacedNativeFrame_ = 0;
    latencyFailed_ = false;
    if (latency.latencyModeEnable && latencyTimeline_ == VK_NULL_HANDLE) {
        const VkSemaphoreTypeCreateInfo type{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                             .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
        const VkSemaphoreCreateInfo create{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &type};
        if (vkCreateSemaphore(device_->vkDevice(), &create, nullptr, &latencyTimeline_) != VK_SUCCESS)
            latencyTimeline_ = VK_NULL_HANDLE;
    }
    swapchainImages_.clear();
    if (oldSwapchain != VK_NULL_HANDLE) { vkDestroySwapchainKHR(device_->vkDevice(), oldSwapchain, nullptr); }

    // Store the images used by the swap chain
    // Note: these are the images that swap chain image indices refer to
    // Note: actual number of images may differ from requested number, since it's a lower bound
    uint32_t actualImageCount = 0;
    const auto imageCountResult = vkGetSwapchainImagesKHR(device_->vkDevice(), swapchain_, &actualImageCount, nullptr);
    if (imageCountResult != VK_SUCCESS || actualImageCount == 0) {
        swapchainCerr() << "failed to acquire number of swap chain images" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime,
                             imageCountResult == VK_SUCCESS ? VK_ERROR_INITIALIZATION_FAILED : imageCountResult,
                             "vkGetSwapchainImagesKHR(count)");
    }
#ifdef DEBUG
    mcvr::log::info("Swapchain") << "actualImageCount: " << actualImageCount << std::endl;
#endif
    imageCount_ = actualImageCount;

    std::vector<VkImage> images(actualImageCount);
    if (const auto result = vkGetSwapchainImagesKHR(device_->vkDevice(), swapchain_, &actualImageCount, images.data());
        result != VK_SUCCESS) {
        swapchainCerr() << "failed to acquire swap chain images" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkGetSwapchainImagesKHR(list)");
    }
    swapchainImages_.clear();
    for (int i = 0; i < actualImageCount; i++) {
        swapchainImages_.push_back(
            SwapchainImage::create(device_, images[i], extent_.width, extent_.height, surfaceFormat_.format));
    }

#ifdef DEBUG
    swapchainCout() << "acquired swap chain images" << std::endl;
#endif
}

void vk::Swapchain::release() {
    const std::lock_guard latencyLock(latencyMutex_);
    swapchainImages_.clear();
    if (swapchain_ != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device_->vkDevice(), swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}

bool vk::Swapchain::hasNativeLatency() const {
    if (!device_->nativeLatencyEnabled()) return false;
    const std::lock_guard lock(latencyMutex_);
    return latencyTimeline_ != VK_NULL_HANDLE && swapchain_ != VK_NULL_HANDLE && !latencyFailed_ &&
           !Renderer::options.dlssFrameGeneration;
}

bool vk::Swapchain::paceNativeFrame(uint32_t frame, int mode, uint32_t intervalUs) {
    std::unique_lock lock(latencyMutex_);
    if (latencyTimeline_ == VK_NULL_HANDLE || swapchain_ == VK_NULL_HANDLE || latencyFailed_) return false;
    if (Renderer::options.dlssFrameGeneration) mode = 0;
    auto accept = [&](VkResult result) {
        if (result == VK_SUCCESS) return true;
        latencyFailed_ = true;
        if (result == VK_ERROR_DEVICE_LOST) device_->recordFailure(result, "Native latency pacing");
        swapchainCerr() << "Native latency pacing failed, result=" << result << std::endl;
        return false;
    };
    if (latencyMode_ != mode || latencyIntervalUs_ != intervalUs) {
        const VkLatencySleepModeInfoNV info{.sType = VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV,
                                            .lowLatencyMode = mode != 0,
                                            .lowLatencyBoost = mode > 1,
                                            .minimumIntervalUs = intervalUs};
        if (!accept(vkSetLatencySleepModeNV(device_->vkDevice(), swapchain_, &info))) return false;
        latencyMode_ = mode;
        latencyIntervalUs_ = intervalUs;
        swapchainCout() << "Native Vulkan latency mode=" << mode << ", intervalUs=" << intervalUs << std::endl;
    }
    // Present completion for the previous token can overlap pacing the next token.
    if (!mode || frame == lastPacedNativeFrame_) return true;
    const VkLatencySleepInfoNV sleep{.sType = VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV,
                                     .signalSemaphore = latencyTimeline_,
                                     .value = ++latencyValue_};
    if (!accept(vkLatencySleepNV(device_->vkDevice(), swapchain_, &sleep))) return false;
    lastPacedNativeFrame_ = frame;
    const auto sleepSwapchain = swapchain_;
    const VkSemaphoreWaitInfo wait{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
                                   .semaphoreCount = 1,
                                   .pSemaphores = &sleep.signalSemaphore,
                                   .pValues = &sleep.value};
    lock.unlock();
    const auto result = vkWaitSemaphores(device_->vkDevice(), &wait, 500'000'000);
    lock.lock();
    if (sleepSwapchain != swapchain_) return false;
    if (!accept(result)) {
        if (result != VK_ERROR_DEVICE_LOST) vkSetLatencySleepModeNV(device_->vkDevice(), swapchain_, nullptr);
        return false;
    }
    return true;
}

void vk::Swapchain::nativeLatencyMarker(uint64_t frame, VkLatencyMarkerNV marker) {
    const std::lock_guard lock(latencyMutex_);
    if (latencyTimeline_ == VK_NULL_HANDLE || swapchain_ == VK_NULL_HANDLE || latencyFailed_ ||
        Renderer::options.dlssFrameGeneration || !frame)
        return;
    const VkSetLatencyMarkerInfoNV info{
        .sType = VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV, .presentID = frame, .marker = marker};
    vkSetLatencyMarkerNV(device_->vkDevice(), swapchain_, &info);
}

uint32_t vk::Swapchain::nativeLatencyTimings(std::span<VkLatencyTimingsFrameReportNV> reports) {
    const std::lock_guard lock(latencyMutex_);
    if (!vkGetLatencyTimingsNV || latencyTimeline_ == VK_NULL_HANDLE || swapchain_ == VK_NULL_HANDLE || latencyFailed_)
        return 0;
    VkGetLatencyMarkerInfoNV info{.sType = VK_STRUCTURE_TYPE_GET_LATENCY_MARKER_INFO_NV,
                                  .timingCount = uint32_t(reports.size()),
                                  .pTimings = reports.data()};
    for (auto &report : reports) report.sType = VK_STRUCTURE_TYPE_LATENCY_TIMINGS_FRAME_REPORT_NV;
    vkGetLatencyTimingsNV(device_->vkDevice(), swapchain_, &info);
    return std::min(info.timingCount, uint32_t(reports.size()));
}

vk::Swapchain::~Swapchain() {
    release();
    if (latencyTimeline_ != VK_NULL_HANDLE) vkDestroySemaphore(device_->vkDevice(), latencyTimeline_, nullptr);

#ifdef DEBUG
    swapchainCout() << "swapchain deconstructed" << std::endl;
#endif
}

VkSwapchainKHR &vk::Swapchain::vkSwapchain() {
    return swapchain_;
}

VkExtent2D &vk::Swapchain::vkExtent() {
    return extent_;
}

VkExtent2D &vk::Swapchain::vkMaxExtent() {
    return maxExtent_;
}

VkExtent2D &vk::Swapchain::vkMinExtent() {
    return minExtent_;
}

VkSurfaceFormatKHR &vk::Swapchain::vkSurfaceFormat() {
    return surfaceFormat_;
}

std::vector<std::shared_ptr<vk::SwapchainImage>> &vk::Swapchain::swapchainImages() {
    return swapchainImages_;
}

uint32_t vk::Swapchain::imageCount() {
    return imageCount_;
}

bool vk::Swapchain::needsReconstruction() {
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_->vkPhysicalDevice(), window_->vkSurface(), &caps) !=
        VK_SUCCESS)
        return true;
    int width = 0, height = 0;
    GLFW_GetFramebufferSize(window_->window(), &width, &height);
    if (width <= 0 || height <= 0) return false;
    auto extent = chooseSwapExtent(caps, width, height);
    if (extent.width != extent_.width || extent.height != extent_.height || imageCount_ < caps.minImageCount ||
        (caps.maxImageCount && imageCount_ > caps.maxImageCount))
        return true;
    uint32_t count = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_->vkPhysicalDevice(), window_->vkSurface(), &count,
                                             nullptr) != VK_SUCCESS ||
        !count)
        return true;
    std::vector<VkSurfaceFormatKHR> formats(count);
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_->vkPhysicalDevice(), window_->vkSurface(), &count,
                                             formats.data()) != VK_SUCCESS)
        return true;
    auto profile = chooseDisplayProfile(formats, window_->window());
    auto format = profile.surface;
    if (profile.encoding != displayProfile_.encoding || format.format != surfaceFormat_.format ||
        format.colorSpace != surfaceFormat_.colorSpace)
        return true;
    // Luminance is frame data, not a new image format. Sliders must not rebuild the scene.
    if (profile.peakNits != displayProfile_.peakNits || profile.uiWhite != displayProfile_.uiWhite ||
        profile.referenceWhite != displayProfile_.referenceWhite) {
        displayProfile_ = profile;
        setDisplayMetadata(device_->vkDevice(), swapchain_, displayProfile_);
    }
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_->vkPhysicalDevice(), window_->vkSurface(), &count,
                                                  nullptr) != VK_SUCCESS ||
        !count)
        return true;
    std::vector<VkPresentModeKHR> modes(count);
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_->vkPhysicalDevice(), window_->vkSurface(), &count,
                                                  modes.data()) != VK_SUCCESS)
        return true;
    return choosePresentMode(modes) != presentMode_;
}
