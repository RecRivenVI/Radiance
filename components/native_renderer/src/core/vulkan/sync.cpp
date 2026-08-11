#include "core/vulkan/sync.hpp"

#include "core/failure_state.hpp"
#include "core/vulkan/device.hpp"

vk::Semaphore::Semaphore(std::shared_ptr<Device> device) : Semaphore(device, false) {}

vk::Semaphore::Semaphore(std::shared_ptr<Device> device, bool timeline) : device_(device) {
    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    const VkSemaphoreTypeCreateInfo type{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                         .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    if (timeline) semaphoreInfo.pNext = &type;

    const VkResult result = vkCreateSemaphore(device_->vkDevice(), &semaphoreInfo, nullptr, &semaphore_);
    if (result != VK_SUCCESS) mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkCreateSemaphore");
}

vk::Semaphore::~Semaphore() {
    vkDestroySemaphore(device_->vkDevice(), semaphore_, nullptr);
}

VkSemaphore &vk::Semaphore::vkSemaphore() {
    return semaphore_;
}

vk::Fence::Fence(std::shared_ptr<Device> device) : Fence(device, false) {}

vk::Fence::Fence(std::shared_ptr<Device> device, bool signaled) : device_(device) {
    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (signaled) { fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT; }

    const VkResult result = vkCreateFence(device_->vkDevice(), &fenceInfo, nullptr, &fence_);
    if (result != VK_SUCCESS) mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkCreateFence");
}

vk::Fence::~Fence() {
    vkDestroyFence(device_->vkDevice(), fence_, nullptr);
}

VkFence &vk::Fence::vkFence() {
    return fence_;
}
