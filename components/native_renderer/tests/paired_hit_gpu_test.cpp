#define VMA_IMPLEMENTATION
#include "core/vulkan/staging_ring.hpp"
#include "core/vulkan/queue_signal_batch.hpp"
#include "core/vulkan/paired_sbt.hpp"
#include "core/render/geometry_partitions.hpp"
#include <array>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <filesystem>
namespace {
void check(VkResult result) {
    if (result != VK_SUCCESS) throw std::runtime_error("Vulkan result " + std::to_string(result));
}
#include "scene_gpu_environment.hpp"
struct Programs {
    VkDevice device;
    std::vector<VkShaderModule> modules;
    VkDescriptorSetLayout descriptors{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    ~Programs() {
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
        if (descriptors) vkDestroyDescriptorSetLayout(device, descriptors, nullptr);
        for (auto module : modules) vkDestroyShaderModule(device, module, nullptr);
    }
    VkShaderModule load(const char *path) {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input || input.tellg() <= 0 || size_t(input.tellg()) % 4)
            throw std::runtime_error("Invalid paired SBT shader");
        std::vector<uint32_t> words(size_t(input.tellg()) / 4);
        input.seekg(0);
        input.read(reinterpret_cast<char *>(words.data()), words.size() * 4);
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = words.size() * 4;
        info.pCode = words.data();
        VkShaderModule module;
        check(vkCreateShaderModule(device, &info, nullptr, &module));
        modules.push_back(module);
        return module;
    }
};
VkAccelerationStructureKHR build(Environment &e,
                                 VkCommandBuffer command,
                                 VkAccelerationStructureTypeKHR type,
                                 std::span<const VkAccelerationStructureGeometryKHR> geometries,
                                 std::span<const uint32_t> counts) {
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    info.type = type;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = uint32_t(geometries.size());
    info.pGeometries = geometries.data();
    VkAccelerationStructureBuildSizesInfoKHR size{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(e.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info,
                                            counts.data(), &size);
    const auto storage =
        e.buffer(size.accelerationStructureSize,
                 VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    const auto scratch = e.buffer(size.buildScratchSize + e.scratchAlignment,
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    info.dstAccelerationStructure = e.acceleration(storage, size.accelerationStructureSize, type);
    info.scratchData.deviceAddress = (scratch.address + e.scratchAlignment - 1) & ~(e.scratchAlignment - 1);
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
    for (auto count : counts) ranges.push_back({count, 0, 0, 0});
    const auto *pointer = ranges.data();
    vkCmdBuildAccelerationStructuresKHR(command, 1, &info, &pointer);
    return info.dstAccelerationStructure;
}
uint64_t address(Environment &e, VkAccelerationStructureKHR structure) {
    VkAccelerationStructureDeviceAddressInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    info.accelerationStructure = structure;
    return vkGetAccelerationStructureDeviceAddressKHR(e.device, &info);
}
void run(int argc, char **argv) {
    if (argc != 4) throw std::runtime_error("Missing paired SBT shaders");
    Environment e;
    if (!e.initialize(true)) throw std::runtime_error("No ray-tracing/timeline/BDA device for paired SBT test");
    Programs programs{e.device};
    const auto raygen = programs.load(argv[1]), miss = programs.load(argv[2]), hit = programs.load(argv[3]);
    const std::array<VkDescriptorSetLayoutBinding, 2> bindings{
        {{0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr},
         {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr}}};
    VkDescriptorSetLayoutCreateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    descriptors.bindingCount = 2;
    descriptors.pBindings = bindings.data();
    check(vkCreateDescriptorSetLayout(e.device, &descriptors, nullptr, &programs.descriptors));
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &programs.descriptors;
    check(vkCreatePipelineLayout(e.device, &layout, nullptr, &programs.layout));
    const std::array<uint32_t, 4> programIds{77, 1, 7, 55};
    const VkSpecializationMapEntry entry{0, 0, sizeof(uint32_t)};
    std::array<VkSpecializationInfo, 4> specializations{};
    std::array<VkPipelineShaderStageCreateInfo, 6> stages{};
    std::array<VkRayTracingShaderGroupCreateInfoKHR, 6> groups{};
    for (size_t i = 0; i < stages.size(); ++i) {
        stages[i] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[i].pName = "main";
        stages[i].stage = i == 0 ? VK_SHADER_STAGE_RAYGEN_BIT_KHR :
                          i == 1 ? VK_SHADER_STAGE_MISS_BIT_KHR :
                                   VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
        stages[i].module = i == 0 ? raygen : i == 1 ? miss : hit;
        if (i >= 2) {
            specializations[i - 2] = {1, &entry, sizeof(uint32_t), &programIds[i - 2]};
            stages[i].pSpecializationInfo = &specializations[i - 2];
        }
        groups[i] = {VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR};
        groups[i].type = i < 2 ? VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR :
                                 VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
        groups[i].generalShader = i < 2 ? uint32_t(i) : VK_SHADER_UNUSED_KHR;
        groups[i].closestHitShader = i >= 2 ? uint32_t(i) : VK_SHADER_UNUSED_KHR;
        groups[i].anyHitShader = groups[i].intersectionShader = VK_SHADER_UNUSED_KHR;
    }
    VkRayTracingPipelineCreateInfoKHR pipeline{VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR};
    pipeline.stageCount = uint32_t(stages.size());
    pipeline.pStages = stages.data();
    pipeline.groupCount = uint32_t(groups.size());
    pipeline.pGroups = groups.data();
    pipeline.maxPipelineRayRecursionDepth = 1;
    pipeline.layout = programs.layout;
    check(vkCreateRayTracingPipelinesKHR(e.device, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &pipeline, nullptr,
                                         &programs.pipeline));
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR properties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 physical{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &properties};
    vkGetPhysicalDeviceProperties2(e.physical, &physical);
    const auto align = [](uint64_t n, uint64_t a) { return (n + a - 1) & ~(a - 1); };
    const auto stride = align(properties.shaderGroupHandleSize, properties.shaderGroupHandleAlignment);
    std::vector<uint8_t> handles(groups.size() * properties.shaderGroupHandleSize);
    check(vkGetRayTracingShaderGroupHandlesKHR(e.device, programs.pipeline, 0, uint32_t(groups.size()), handles.size(),
                                               handles.data()));
    const std::array<VkDescriptorPoolSize, 2> sizes{
        {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 1;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes.data();
    check(vkCreateDescriptorPool(e.device, &pool, nullptr, &programs.pool));
    VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocation.descriptorPool = programs.pool;
    allocation.descriptorSetCount = 1;
    allocation.pSetLayouts = &programs.descriptors;
    VkDescriptorSet set;
    check(vkAllocateDescriptorSets(e.device, &allocation, &set));
    const std::vector<std::string> names{"default", "default", "text", "text_intensity"};
    std::array<float, 36> vertices{};
    for (int g = 0; g < 4; ++g) {
        const float x = float(g) * 4;
        const std::array<float, 9> triangle{x - 1, -1, 0, x + 1, -1, 0, x, 1, 0};
        std::memcpy(vertices.data() + g * 9, triangle.data(), sizeof(triangle));
    }
    const auto vertex = e.buffer(sizeof(vertices),
                                 VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                 true);
    std::memcpy(vertex.mapped, vertices.data(), sizeof(vertices));
    check(vmaFlushAllocation(e.allocator, vertex.allocation, 0, sizeof(vertices)));
    for (uint32_t mode = 0; mode < 2; ++mode) {
        mcvr::hitgroups::Palette palette;
        if (mode) palette.add("text_intensity");
        const auto parts = mcvr::modelPartitions(names, [&](std::string_view name) { return palette.index(name); });
        assert(parts.size() == (mode ? 3 : 2));
        auto command = e.begin();
        std::vector<VkAccelerationStructureInstanceKHR> instances;
        for (const auto &part : parts) {
            std::vector<VkAccelerationStructureGeometryKHR> geometry;
            std::vector<uint32_t> counts;
            for (uint32_t g = part.firstGeometry; g < part.firstGeometry + part.geometryCount; ++g) {
                VkAccelerationStructureGeometryKHR value{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
                value.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
                value.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
                value.geometry.triangles = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
                auto &triangle = value.geometry.triangles;
                triangle.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
                triangle.vertexData.deviceAddress = vertex.address + g * 9 * sizeof(float);
                triangle.vertexStride = 12;
                triangle.maxVertex = 2;
                triangle.indexType = VK_INDEX_TYPE_NONE_KHR;
                geometry.push_back(value);
                counts.push_back(1);
            }
            auto blas = build(e, command, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, geometry, counts);
            VkAccelerationStructureInstanceKHR instance{};
            instance.transform.matrix[0][0] = instance.transform.matrix[1][1] = instance.transform.matrix[2][2] = 1;
            instance.instanceCustomIndex = part.firstGeometry;
            instance.mask = 1;
            instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
            instance.instanceShaderBindingTableRecordOffset = 2 * palette.index(names[part.firstGeometry]);
            instance.accelerationStructureReference = address(e, blas);
            instances.push_back(instance);
        }
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &barrier, 0, nullptr, 0,
                             nullptr);
        const auto input = e.buffer(instances.size() * sizeof(instances[0]),
                                    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    true);
        std::memcpy(input.mapped, instances.data(), instances.size() * sizeof(instances[0]));
        check(vmaFlushAllocation(e.allocator, input.allocation, 0, VK_WHOLE_SIZE));
        VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geometry.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
        geometry.geometry.instances.data.deviceAddress = input.address;
        const uint32_t count = uint32_t(instances.size());
        auto tlas = build(e, command, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, {&geometry, 1}, {&count, 1});
        const auto records = palette.records(
            std::unordered_map<std::string, uint32_t>{{"default", 1}, {"text", 2}, {"text_intensity", 3}}, 1, 0);
        const auto missOffset = align(stride, properties.shaderGroupBaseAlignment);
        const auto hitOffset = align(missOffset + stride, properties.shaderGroupBaseAlignment);
        const auto sbt =
            e.buffer(hitOffset + records.size() * stride,
                     VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, true);
        assert(sbt.address % properties.shaderGroupBaseAlignment == 0);
        auto *bytes = static_cast<uint8_t *>(sbt.mapped);
        const uint32_t one[]{0};
        vk::packSbtHandles({bytes, size_t(stride)}, one, handles, properties.shaderGroupHandleSize, uint32_t(stride),
                           0);
        vk::packSbtHandles({bytes + missOffset, size_t(stride)}, one, handles, properties.shaderGroupHandleSize,
                           uint32_t(stride), 1);
        vk::packSbtHandles({bytes + hitOffset, records.size() * size_t(stride)}, records, handles,
                           properties.shaderGroupHandleSize, uint32_t(stride), 2);
        check(vmaFlushAllocation(e.allocator, sbt.allocation, 0, VK_WHOLE_SIZE));
        const auto output = e.buffer(8 * 2 * sizeof(uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        VkWriteDescriptorSetAccelerationStructureKHR asWrite{
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        asWrite.accelerationStructureCount = 1;
        asWrite.pAccelerationStructures = &tlas;
        VkDescriptorBufferInfo outputInfo{output.handle, 0, VK_WHOLE_SIZE};
        std::array<VkWriteDescriptorSet, 2> writes{};
        for (auto &write : writes) {
            write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set;
            write.descriptorCount = 1;
        }
        writes[0].pNext = &asWrite;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        writes[1].dstBinding = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].pBufferInfo = &outputInfo;
        vkUpdateDescriptorSets(e.device, 2, writes.data(), 0, nullptr);
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, programs.pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, programs.layout, 0, 1, &set, 0,
                                nullptr);
        const VkStridedDeviceAddressRegionKHR raygenRegion{sbt.address, stride, stride},
            missRegion{sbt.address + missOffset, stride, stride},
            hitRegion{sbt.address + hitOffset, stride, records.size() * stride}, empty{};
        vkCmdTraceRaysKHR(command, &raygenRegion, &missRegion, &hitRegion, &empty, 4, 1, 1);
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                             &barrier, 0, nullptr, 0, nullptr);
        e.submit(command, mode + 1);
        check(vmaInvalidateAllocation(e.allocator, output.allocation, 0, VK_WHOLE_SIZE));
        const auto *values = static_cast<const uint32_t *>(output.mapped);
        for (uint32_t g = 0; g < 4; ++g) {
            assert(values[g * 4] == 77 && values[g * 4 + 1] == g);
            assert(values[g * 4 + 2] == (g < 2 ? 1u : g == 3 && mode ? 55u : 7u) && values[g * 4 + 3] == g);
        }
        std::cout << (mode ? "external alias" : "built-in canonical") << ": " << parts.size() << " homogeneous BLAS, "
                  << records.size() * stride << " B immutable paired Hit SBT, shadow/imaging stride=0 hits passed\n";
    }
}
} // namespace
int main(int argc, char **argv) {
    try {
        run(argc, argv);
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
