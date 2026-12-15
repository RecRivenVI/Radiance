void externalComputeRoundTrip(Environment &e) {
    const auto readback = e.buffer(128, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    const std::array layouts{VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    std::vector<std::unique_ptr<GuideImage>> images;
    auto command = e.begin();
    for (size_t i = 0; i < layouts.size(); ++i) {
        auto &image = images.emplace_back(std::make_unique<GuideImage>(
            e, VK_FORMAT_R8G8B8A8_UNORM, 4, 4, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_USAGE_SAMPLED_BIT));
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        auto barrier = [&](VkImageLayout before, VkImageLayout next, vk::ImageAccess source,
                           VkPipelineStageFlags2 destinationStages, VkAccessFlags2 destinationAccess) {
            const VkImageMemoryBarrier2 dependency{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                                   .srcStageMask = source.stages,
                                                   .srcAccessMask = source.access,
                                                   .dstStageMask = destinationStages,
                                                   .dstAccessMask = destinationAccess,
                                                   .oldLayout = before,
                                                   .newLayout = next,
                                                   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                                   .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                                   .image = image->image,
                                                   .subresourceRange = range};
            const VkDependencyInfo info{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                        .imageMemoryBarrierCount = 1,
                                        .pImageMemoryBarriers = &dependency};
            vkCmdPipelineBarrier2(command, &info);
        };
        barrier(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, {}, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT);
        const VkClearColorValue first{};
        vkCmdClearColorImage(command, image->image, VK_IMAGE_LAYOUT_GENERAL, &first, 1, &range);
        // Model an opaque evaluator restoring its public input/output layout.
        // Its transition is a write independently of the public sampled-input access.
        barrier(VK_IMAGE_LAYOUT_GENERAL, layouts[i],
                {VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT},
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        barrier(layouts[i], VK_IMAGE_LAYOUT_GENERAL, vk::externalComputeAccess(layouts[i]),
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        const VkClearColorValue expected{{17.f / 255, 93.f / 255, 151.f / 255, 1}};
        vkCmdClearColorImage(command, image->image, VK_IMAGE_LAYOUT_GENERAL, &expected, 1, &range);
        barrier(VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                {VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT},
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        const VkBufferImageCopy copy{
            .bufferOffset = i * 64, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {4, 4, 1}};
        vkCmdCopyImageToBuffer(command, image->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.handle, 1, &copy);
    }
    const VkMemoryBarrier2 host{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                                .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    const VkDependencyInfo info{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &host};
    vkCmdPipelineBarrier2(command, &info);
    e.submit(command, 10);
    check(vmaInvalidateAllocation(e.allocator, readback.allocation, 0, 128));
    const std::array<uint8_t, 4> expected{17, 93, 151, 255};
    for (size_t i = 0; i < 128; ++i) assert(static_cast<const uint8_t *>(readback.mapped)[i] == expected[i % 4]);
    std::cout << "external evaluator layout restoration and subsequent transfer clear passed\n";
}
