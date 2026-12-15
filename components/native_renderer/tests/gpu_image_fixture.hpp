#pragma once
struct GuideImage {
    Environment *environment;
    VkImage image{};
    VmaAllocation memory{};
    VkImageView view{};
    GuideImage(Environment &e,
               VkFormat format,
               uint32_t width,
               uint32_t height,
               VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT,
               VkImageUsageFlags attachmentUsage = 0)
        : environment(&e) {
        VkImageCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        create.imageType = VK_IMAGE_TYPE_2D;
        create.format = format;
        create.extent = {width, height, 1};
        create.mipLevels = create.arrayLayers = 1;
        create.samples = VK_SAMPLE_COUNT_1_BIT;
        create.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | attachmentUsage;
        if (aspect == VK_IMAGE_ASPECT_COLOR_BIT) create.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        check(vmaCreateImage(e.allocator, &create, &allocation, &image, &memory, nullptr));
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = format;
        info.subresourceRange = {aspect, 0, 1, 0, 1};
        check(vkCreateImageView(e.device, &info, nullptr, &view));
    }
    ~GuideImage() {
        vkDestroyImageView(environment->device, view, nullptr);
        vmaDestroyImage(environment->allocator, image, memory);
    }
};
