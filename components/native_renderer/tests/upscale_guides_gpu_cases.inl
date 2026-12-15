#include "gpu_image_fixture.hpp"
void upscaleGuidesRoundTrip(Environment &e, const std::array<std::filesystem::path, 4> &paths) {
    constexpr uint32_t sw = 3, sh = 2, dw = 7, dh = 5;
    const std::array formats{VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT};
    const std::array<uint32_t, 3> channels{1, 2, 4};
    std::array<std::vector<uint16_t>, 3> data;
    for (size_t kind = 0; kind < 3; ++kind) {
        for (uint32_t pixel = 0; pixel < sw * sh; ++pixel)
            for (uint32_t component = 0; component < channels[kind]; ++component) {
                const float value = kind == 0      ? std::array<float, 6>{1, 1.25f, 25, .875f, 7, 28}[pixel] :
                                    kind == 1      ? (float(int(pixel) * 3 - int(component) * 8) - 5) / 8.f :
                                    component == 3 ? (float(pixel) - 1) / 3.f :
                                    pixel == 0     ? 0.f :
                                                     (float(int(pixel) - int(component) * 2) - 1) / 4.f;
                data[kind].push_back(glm::packHalf1x16(value));
            }
    }
    std::vector<std::unique_ptr<GuideImage>> images;
    for (size_t kind = 0; kind < 3; ++kind) images.push_back(std::make_unique<GuideImage>(e, formats[kind], sw, sh));
    for (size_t set = 0; set < 2; ++set)
        for (size_t kind = 0; kind < 3; ++kind)
            images.push_back(std::make_unique<GuideImage>(e, formats[kind], dw, dh));
    struct Descriptors {
        VkDevice device;
        VkDescriptorSetLayout layout{};
        VkDescriptorPool pool{};
        ~Descriptors() {
            if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
            if (layout) vkDestroyDescriptorSetLayout(device, layout, nullptr);
        }
    } descriptors{e.device};
    const std::array<uint32_t, 6> binding{0, 1, 2, 4, 5, 6};
    std::array<VkDescriptorSetLayoutBinding, 6> bindings{};
    for (size_t i = 0; i < 6; ++i)
        bindings[i] = {binding[i], VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layoutInfo.bindingCount = 6;
    layoutInfo.pBindings = bindings.data();
    check(vkCreateDescriptorSetLayout(e.device, &layoutInfo, nullptr, &descriptors.layout));
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 12};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 2;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    check(vkCreateDescriptorPool(e.device, &poolInfo, nullptr, &descriptors.pool));
    const std::array layouts{descriptors.layout, descriptors.layout};
    std::array<VkDescriptorSet, 2> sets{};
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = descriptors.pool;
    allocate.descriptorSetCount = 2;
    allocate.pSetLayouts = layouts.data();
    check(vkAllocateDescriptorSets(e.device, &allocate, sets.data()));
    for (size_t set = 0; set < 2; ++set) {
        std::array<VkDescriptorImageInfo, 6> infos{};
        std::array<VkWriteDescriptorSet, 6> writes{};
        for (size_t i = 0; i < 6; ++i) {
            infos[i].imageView = images[i % 2 ? 3 + set * 3 + i / 2 : i / 2]->view;
            infos[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = sets[set];
            writes[i].dstBinding = binding[i];
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            writes[i].pImageInfo = &infos[i];
        }
        vkUpdateDescriptorSets(e.device, 6, writes.data(), 0, nullptr);
    }
    struct Push {
        float x, y;
        uint32_t sw, sh, dw, dh;
    } push{float(dw) / sw, float(dh) / sh, sw, sh, dw, dh};
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push)};
    std::array<std::unique_ptr<AssemblyProgram>, 4> programs;
    for (size_t i = 0; i < 4; ++i) {
        programs[i] = std::make_unique<AssemblyProgram>(e.device);
        auto &p = *programs[i];
        std::ifstream file(paths[i], std::ios::binary | std::ios::ate);
        if (!file || file.tellg() <= 0 || size_t(file.tellg()) % 4) throw std::runtime_error("Invalid upscale SPIR-V");
        std::vector<uint32_t> words(size_t(file.tellg()) / 4);
        file.seekg(0);
        file.read(reinterpret_cast<char *>(words.data()), words.size() * 4);
        VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        shader.codeSize = words.size() * 4;
        shader.pCode = words.data();
        check(vkCreateShaderModule(e.device, &shader, nullptr, &p.shader));
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &descriptors.layout;
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges = &range;
        check(vkCreatePipelineLayout(e.device, &layout, nullptr, &p.layout));
        VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeline.stage.module = p.shader;
        pipeline.stage.pName = "main";
        pipeline.layout = p.layout;
        check(vkCreateComputePipelines(e.device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &p.pipeline));
    }
    auto command = e.begin();
    const auto transition = [&](size_t i, VkImageLayout oldLayout, VkImageLayout newLayout, VkAccessFlags source,
                                VkAccessFlags target, VkPipelineStageFlags from, VkPipelineStageFlags to) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = source;
        barrier.dstAccessMask = target;
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = images[i]->image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(command, from, to, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    };
    for (size_t kind = 0; kind < 3; ++kind) {
        const auto bytes = data[kind].size() * 2;
        auto input = e.buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
        std::memcpy(input.mapped, data[kind].data(), bytes);
        check(vmaFlushAllocation(e.allocator, input.allocation, 0, bytes));
        transition(kind, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                   VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {sw, sh, 1};
        vkCmdCopyBufferToImage(command, input.handle, images[kind]->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &copy);
        transition(kind, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    }
    for (size_t i = 3; i < 9; ++i)
        transition(i, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT,
                   VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    for (size_t i = 0; i < 4; ++i) {
        auto &p = *programs[i];
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, 1, &sets[i == 3 ? 1 : 0], 0,
                                nullptr);
        vkCmdPushConstants(command, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(command, (dw + 15) / 16, (dh + 15) / 16, 1);
    }
    std::array<Buffer, 6> outputs;
    for (size_t i = 0; i < 6; ++i) {
        auto bytes = dw * dh * channels[i % 3] * 2;
        outputs[i] = e.buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
        transition(3 + i, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
                   VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {dw, dh, 1};
        vkCmdCopyImageToBuffer(command, images[3 + i]->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, outputs[i].handle,
                               1, &copy);
    }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr,
                         0, nullptr);
    e.submit(command, 9);
    for (size_t i = 0; i < 6; ++i) check(vmaInvalidateAllocation(e.allocator, outputs[i].allocation, 0, VK_WHOLE_SIZE));
    for (size_t kind = 0; kind < 3; ++kind) {
        const auto count = dw * dh * channels[kind];
        assert(std::memcmp(outputs[kind].mapped, outputs[kind + 3].mapped, count * 2) == 0);
        const auto *actual = static_cast<const uint16_t *>(outputs[kind + 3].mapped);
        const auto load = [&](int x, int y, uint32_t c) {
            return glm::unpackHalf1x16(
                data[kind][(std::clamp(y, 0, int(sh) - 1) * sw + std::clamp(x, 0, int(sw) - 1)) * channels[kind] + c]);
        };
        for (uint32_t y = 0; y < dh; ++y)
            for (uint32_t x = 0; x < dw; ++x) {
                const float sx = (float(x) + .5f) / float(dw) * sw - .5f, sy = (float(y) + .5f) / float(dh) * sh - .5f;
                const int px = int(std::floor(sx)), py = int(std::floor(sy));
                const float fx = sx - std::floor(sx), fy = sy - std::floor(sy);
                std::array<float, 4> expected{};
                for (uint32_t c = 0; c < channels[kind]; ++c) {
                    const auto a = load(px, py, c), b = load(px + 1, py, c), d = load(px, py + 1, c),
                               f = load(px + 1, py + 1, c);
                    expected[c] = std::lerp(std::lerp(a, b, fx), std::lerp(d, f, fx), fy);
                    if (kind == 0 &&
                        std::max({a, b, d, f}) - std::min({a, b, d, f}) > std::max(.5f, std::min({a, b, d, f}) * .02f))
                        expected[c] = std::min({a, b, d, f});
                    if (kind == 1) expected[c] *= c == 0 ? push.x : push.y;
                }
                if (kind == 2) {
                    const float length =
                        std::sqrt(expected[0] * expected[0] + expected[1] * expected[1] + expected[2] * expected[2]);
                    if (length > 1e-5f)
                        for (size_t c = 0; c < 3; ++c) expected[c] /= length;
                    expected[3] = std::clamp(expected[3], 0.f, 1.f);
                }
                for (uint32_t c = 0; c < channels[kind]; ++c) {
                    const float got = glm::unpackHalf1x16(actual[(y * dw + x) * channels[kind] + c]);
                    assert(std::isfinite(got) &&
                           std::abs(got - expected[c]) <= .002f * std::max(1.f, std::abs(expected[c])));
                }
            }
    }
    std::cout
        << "DLSS fused guides: three production passes == one dispatch bitwise, edge depth/motion/normal CPU oracle passed\n";
}
