struct AssemblyProgram {
    VkDevice device;
    VkShaderModule shader{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    ~AssemblyProgram() {
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (shader) vkDestroyShaderModule(device, shader, nullptr);
    }
};
void staticAssemblyRoundTrip(Environment &e, const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() <= 0 || size_t(input.tellg()) % 4) throw std::runtime_error("Invalid S4 SPIR-V");
    std::vector<uint32_t> words(size_t(input.tellg()) / 4);
    input.seekg(0);
    input.read(reinterpret_cast<char *>(words.data()), words.size() * 4);
    AssemblyProgram program{e.device};
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = words.size() * 4;
    module.pCode = words.data();
    check(vkCreateShaderModule(e.device, &module, nullptr, &program.shader));
    struct Push {
        uint64_t instances, pages;
        double x, y, z;
        uint32_t first, instanceBase, groupBase, pad;
    };
    static_assert(sizeof(Push) == 56 && offsetof(Push, first) == 40);
    VkPushConstantRange pushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &pushRange;
    check(vkCreatePipelineLayout(e.device, &layout, nullptr, &program.layout));
    VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline.stage.module = program.shader;
    pipeline.stage.pName = "main";
    pipeline.layout = program.layout;
    check(vkCreateComputePipelines(e.device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &program.pipeline));
    const auto rows = e.buffer(4 * sizeof(VkAccelerationStructureInstanceKHR),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, true);
    const auto pages =
        e.buffer(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, true);
    const uint32_t page[]{0, 2, 0, 0};
    std::memcpy(pages.mapped, page, sizeof(page));
    check(vmaFlushAllocation(e.allocator, pages.allocation, 0, sizeof(page)));
    std::array<VkAccelerationStructureInstanceKHR, 4> original{};
    const std::array<glm::ivec3, 2> origins{glm::ivec3(30000016, 96, -30000000), glm::ivec3(30000032, 112, -30000016)};
    for (int row = 0; row < 2; ++row) {
        auto &value = original[row + 2];
        value.transform.matrix[0][0] = value.transform.matrix[1][1] = value.transform.matrix[2][2] = 1;
        for (int axis = 0; axis < 3; ++axis) std::memcpy(&value.transform.matrix[axis][3], &origins[row][axis], 4);
        value.mask = 1;
        value.instanceShaderBindingTableRecordOffset = uint32_t(2 + row * 16);
    }
    std::array<VkAccelerationStructureInstanceKHR, 2> previous{};
    const std::array<glm::dvec3, 3> cameras{glm::dvec3(30000020, 101, -30000010), glm::dvec3(30000100, 110, -30000001),
                                            glm::dvec3(30000128, 110, -30000001)};
    for (size_t frame = 0; frame < cameras.size(); ++frame) {
        std::memcpy(rows.mapped, original.data(), sizeof(original));
        check(vmaFlushAllocation(e.allocator, rows.allocation, 0, sizeof(original)));
        const auto reference = mcvr::sectionReferenceOrigin(cameras[frame]);
        Push push{rows.address, pages.address, reference.x, reference.y, reference.z, 0, 2, 0, 0};
        auto command = e.begin();
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline);
        vkCmdPushConstants(command, program.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(command, 1, 1, 1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier,
                             0, nullptr, 0, nullptr);
        e.submit(command, 5 + frame);
        check(vmaInvalidateAllocation(e.allocator, rows.allocation, 0, sizeof(original)));
        const auto *result = static_cast<const VkAccelerationStructureInstanceKHR *>(rows.mapped);
        assert(!std::memcmp(result, original.data(), 2 * sizeof(original[0])));
        for (int row = 0; row < 2; ++row) {
            const auto &value = result[row + 2];
            for (int axis = 0; axis < 3; ++axis)
                assert(value.transform.matrix[axis][3] == float(double(origins[row][axis]) - reference[axis]));
            assert(value.instanceCustomIndex == uint32_t(row));
            assert(value.instanceShaderBindingTableRecordOffset ==
                   original[row + 2].instanceShaderBindingTableRecordOffset);
            if (frame == 1) assert(!std::memcmp(&value, &previous[row], sizeof(value)));
            previous[row] = value;
        }
    }
    std::cout
        << "production S4 shader: static prefix indices, paired SBT, stable 256-cell origin and boundary passed\n";
}
void segmentedDirectoryRoundTrip(Environment &e) {
    struct Range {
        size_t start, end;
    };
    const std::array<Range, 2> ranges{{{100, 101}, {102, 103}}};
    const auto plan = vk::stagedCopies(std::span<const Range>(ranges), 24);
    assert(plan.bytes == 48 && plan.regions.size() == 2);
    const auto staging = e.ring->allocate(plan.bytes).value();
    std::memset(e.ring->mappedPtr(staging.offset), 0x7e, plan.bytes);
    check(vmaFlushAllocation(e.allocator, e.ring->allocation(), staging.offset, plan.bytes));
    const auto output = e.buffer(256 * 24, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    auto command = e.begin();
    vkCmdFillBuffer(command, output.handle, 0, 256 * 24, 0x6a6a6a6au);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0,
                         nullptr, 0, nullptr);
    const auto batch = vk::rebasedStagedCopies(plan.regions, staging.offset, plan.bytes, 256 * 24);
    vkCmdCopyBuffer(command, e.ring->buffer(), output.handle, static_cast<uint32_t>(batch.regions.size()),
                    batch.regions.data());
    const auto submitted = batch.bytes;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0,
                         nullptr, 0, nullptr);
    e.submit(command, 8);
    check(vmaInvalidateAllocation(e.allocator, output.allocation, 0, 256 * 24));
    const auto *bytes = static_cast<const uint8_t *>(output.mapped);
    for (size_t byte = 0; byte < 256 * 24; ++byte)
        assert(bytes[byte] == (byte / 24 == 100 || byte / 24 == 102 ? 0x7e : 0x6a));
    assert(submitted == 48);
    e.ring->release(staging.id);
    std::cout << "segmented directory: 2 real VkBufferCopy regions, 48 B, all untouched rows preserved\n";
}
