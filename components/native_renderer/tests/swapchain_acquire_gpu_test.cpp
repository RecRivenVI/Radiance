#define NOMINMAX
#define VK_USE_PLATFORM_WIN32_KHR
#include <windows.h>
#include <volk.h>
#include "core/vulkan/image_access.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
void check(VkResult r) {
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR)
        throw std::runtime_error(r == VK_ERROR_DEVICE_LOST ? "VK_ERROR_DEVICE_LOST" :
                                                             "WSI validation failed: " + std::to_string(r));
}
struct Wsi {
    HWND window{};
    VkInstance instance{};
    VkSurfaceKHR surface{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    uint32_t family{};
    VkSwapchainKHR swapchain{};
    VkCommandPool pool{};
    VkSemaphore acquired{};
    std::vector<VkSemaphore> ready;
    VkFence fence{};
    ~Wsi() {
        if (device) {
            vkDeviceWaitIdle(device);
            if (fence) vkDestroyFence(device, fence, nullptr);
            for (auto s : ready) vkDestroySemaphore(device, s, nullptr);
            if (acquired) vkDestroySemaphore(device, acquired, nullptr);
            if (pool) vkDestroyCommandPool(device, pool, nullptr);
            if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
        if (window) DestroyWindow(window);
    }
};
void exercise(Wsi &w) {
    check(volkInitialize());
    const auto module = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = module;
    wc.lpszClassName = L"RadianceAcquireGpuValidation";
    if (!RegisterClassW(&wc)) throw std::runtime_error("Cannot register owned hidden WSI window");
    w.window = CreateWindowExW(0, wc.lpszClassName, L"Radiance WSI validation", WS_POPUP, 0, 0, 64, 64, nullptr,
                               nullptr, module, nullptr);
    if (!w.window) throw std::runtime_error("Cannot create owned hidden WSI window");
    const std::array extensions{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &app;
    create.enabledExtensionCount = 2;
    create.ppEnabledExtensionNames = extensions.data();
    check(vkCreateInstance(&create, nullptr, &w.instance));
    volkLoadInstance(w.instance);
    VkWin32SurfaceCreateInfoKHR surface{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    surface.hinstance = module;
    surface.hwnd = w.window;
    check(vkCreateWin32SurfaceKHR(w.instance, &surface, nullptr, &w.surface));
    uint32_t count{};
    check(vkEnumeratePhysicalDevices(w.instance, &count, nullptr));
    std::vector<VkPhysicalDevice> physicals(count);
    check(vkEnumeratePhysicalDevices(w.instance, &count, physicals.data()));
    for (auto physical : physicals) {
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
        for (uint32_t i = 0; i < count; ++i) {
            VkBool32 present{};
            check(vkGetPhysicalDeviceSurfaceSupportKHR(physical, i, w.surface, &present));
            if (present && (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
                w.physical = physical;
                w.family = i;
                break;
            }
        }
        if (w.physical) break;
    }
    if (!w.physical) throw std::runtime_error("No present/graphics queue for WSI validation");
    const float priority = 1;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = w.family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;
    const char *swapchainExtension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    di.enabledExtensionCount = 1;
    di.ppEnabledExtensionNames = &swapchainExtension;
    check(vkCreateDevice(w.physical, &di, nullptr, &w.device));
    volkLoadDevice(w.device);
    vkGetDeviceQueue(w.device, w.family, 0, &w.queue);
    VkSurfaceCapabilitiesKHR caps{};
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(w.physical, w.surface, &caps));
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(w.physical, w.surface, &count, nullptr));
    std::vector<VkSurfaceFormatKHR> formats(count);
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(w.physical, w.surface, &count, formats.data()));
    assert(!formats.empty() && (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT));
    auto format = formats.front();
    if (format.format == VK_FORMAT_UNDEFINED) format = {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    const auto extent = caps.currentExtent.width == UINT32_MAX ? VkExtent2D{64, 64} : caps.currentExtent;
    VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sc.surface = w.surface;
    sc.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount) sc.minImageCount = std::min(sc.minImageCount, caps.maxImageCount);
    sc.imageFormat = format.format;
    sc.imageColorSpace = format.colorSpace;
    sc.imageExtent = extent;
    sc.imageArrayLayers = 1;
    sc.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    sc.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sc.preTransform = caps.currentTransform;
    sc.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sc.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sc.clipped = VK_TRUE;
    check(vkCreateSwapchainKHR(w.device, &sc, nullptr, &w.swapchain));
    check(vkGetSwapchainImagesKHR(w.device, w.swapchain, &count, nullptr));
    std::vector<VkImage> images(count);
    check(vkGetSwapchainImagesKHR(w.device, w.swapchain, &count, images.data()));
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex = w.family;
    check(vkCreateCommandPool(w.device, &pool, nullptr, &w.pool));
    std::array<VkCommandBuffer, 2> commands{};
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = w.pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 2;
    check(vkAllocateCommandBuffers(w.device, &allocate, commands.data()));
    VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    check(vkCreateSemaphore(w.device, &si, nullptr, &w.acquired));
    w.ready.resize(count);
    for (auto &s : w.ready) check(vkCreateSemaphore(w.device, &si, nullptr, &s));
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    check(vkCreateFence(w.device, &fi, nullptr, &w.fence));
    for (uint32_t frame = 0; frame < 8; ++frame) {
        check(vkWaitForFences(w.device, 1, &w.fence, VK_TRUE, UINT64_MAX));
        check(vkResetFences(w.device, 1, &w.fence));
        check(vkResetCommandPool(w.device, w.pool, 0));
        uint32_t image{};
        check(vkAcquireNextImageKHR(w.device, w.swapchain, UINT64_MAX, w.acquired, VK_NULL_HANDLE, &image));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        check(vkBeginCommandBuffer(commands[0], &begin));
        check(vkEndCommandBuffer(commands[0]));
        check(vkBeginCommandBuffer(commands[1], &begin));
        const auto acquired = vk::acquiredSwapchainAccess(VK_IMAGE_LAYOUT_UNDEFINED);
        VkImageMemoryBarrier transition{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        transition.srcAccessMask = VkAccessFlags(acquired.access);
        transition.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        transition.oldLayout = acquired.layout;
        transition.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        transition.srcQueueFamilyIndex = transition.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        transition.image = images[image];
        transition.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands[1], VkPipelineStageFlags(acquired.stages), VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &transition);
        const VkClearColorValue color{{float(frame) / 8.f, .25f, .5f, 1.f}};
        vkCmdClearColorImage(commands[1], images[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1,
                             &transition.subresourceRange);
        transition.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        transition.dstAccessMask = 0;
        transition.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        transition.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(commands[1], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &transition);
        check(vkEndCommandBuffer(commands[1]));
        const VkPipelineStageFlags wait = vk::swapchainTransferWaitStage;
        std::array<VkSubmitInfo, 2> submits{};
        for (uint32_t i = 0; i < 2; ++i) {
            submits[i] = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submits[i].commandBufferCount = 1;
            submits[i].pCommandBuffers = &commands[i];
        }
        submits[1].waitSemaphoreCount = 1;
        submits[1].pWaitSemaphores = &w.acquired;
        submits[1].pWaitDstStageMask = &wait;
        submits[1].signalSemaphoreCount = 1;
        submits[1].pSignalSemaphores = &w.ready[image];
        check(vkQueueSubmit(w.queue, 2, submits.data(), w.fence));
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &w.ready[image];
        present.swapchainCount = 1;
        present.pSwapchains = &w.swapchain;
        present.pImageIndices = &image;
        check(vkQueuePresentKHR(w.queue, &present));
    }
    check(vkDeviceWaitIdle(w.device));
    std::cout
        << "WSI acquire: 8 real acquire/transfer/present cycles, two-submit boundary and shared execution dependency passed\n";
}
} // namespace
int main() {
    try {
        Wsi w;
        exercise(w);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
