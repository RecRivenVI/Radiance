#pragma once

#include "core/all_extern.hpp"

namespace vk {
class Device;

class Semaphore : public SharedObject<Semaphore> {
  public:
    explicit Semaphore(std::shared_ptr<Device> device);
    Semaphore(std::shared_ptr<Device> device, bool timeline);
    ~Semaphore();

    VkSemaphore &vkSemaphore();

  private:
    std::shared_ptr<Device> device_;

    VkSemaphore semaphore_ = VK_NULL_HANDLE;
};

class Fence : public SharedObject<Fence> {
  public:
    Fence(std::shared_ptr<Device> device);
    Fence(std::shared_ptr<Device> device, bool signaled);
    ~Fence();

    VkFence &vkFence();

  private:
    std::shared_ptr<Device> device_;

    VkFence fence_ = VK_NULL_HANDLE;
};
}; // namespace vk
