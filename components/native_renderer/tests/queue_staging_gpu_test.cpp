#include <glm/gtc/packing.hpp>
#include <cmath>
#include <numeric>
#define VMA_IMPLEMENTATION
#include "core/vulkan/staging_ring.hpp"
#include "core/vulkan/queue_signal_batch.hpp"
#include "core/render/chunk_scheduling.hpp"
#include "core/render/partitioned_scene_layout.hpp"
#include "core/vulkan/staged_copies.hpp"
#include "core/vulkan/image_access.hpp"
#include <fstream>
#include <filesystem>

#include <array>
#include <cassert>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
void check(VkResult result) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(result == VK_ERROR_DEVICE_LOST ? "VK_ERROR_DEVICE_LOST" :
                                                                  "Vulkan result " + std::to_string(result));
}
#include "scene_gpu_environment.hpp"
void ringRoundTrip(Environment &e) {
    constexpr uint64_t MiB = 1024 * 1024;
    const auto a = e.ring->allocate(16 * MiB).value();
    const auto b = e.ring->allocate(8 * MiB).value();
    const auto destination = e.buffer(4096, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    auto transfer = [&](const auto &range, uint8_t pattern, uint64_t offset, VkCommandBuffer command) {
        std::memset(e.ring->mappedPtr(range.offset), pattern, 16);
        check(vmaFlushAllocation(e.allocator, e.ring->allocation(), range.offset, 16));
        VkBufferCopy copy{range.offset, offset, 16};
        vkCmdCopyBuffer(command, e.ring->buffer(), destination.handle, 1, &copy);
    };
    auto command = e.begin();
    transfer(a, 0x39, 0, command);
    transfer(b, 0xa7, 16, command);
    e.submit(command, 1, true);
    check(vmaInvalidateAllocation(e.allocator, destination.allocation, 0, 32));
    for (int i = 0; i < 32; ++i) assert(static_cast<const uint8_t *>(destination.mapped)[i] == (i < 16 ? 0x39 : 0xa7));
    e.ring->release(a.id);
    const auto c = e.ring->allocate(16 * MiB).value();
    assert(c.offset == 0 && b.offset == 16 * MiB);
    assert(!e.ring->allocate(16 * MiB));
    command = e.begin();
    transfer(c, 0x5c, 32, command);
    e.submit(command, 2, false, true);
    check(vmaInvalidateAllocation(e.allocator, destination.allocation, 32, 16));
    for (int i = 0; i < 16; ++i) {
        assert(static_cast<const uint8_t *>(destination.mapped)[32 + i] == 0x5c);
        assert(static_cast<const uint8_t *>(e.ring->mappedPtr(b.offset))[i] == 0xa7);
    }
    e.ring->release(b.id);
    e.ring->release(c.id);
    const auto whole = e.ring->allocate(vk::StagingRing::capacity).value();
    e.ring->release(whole.id);
}
void singleQueueCompaction(Environment &e) {
    const auto vertices = e.buffer(36,
                                   VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                   true);
    const std::array<float, 9> triangle{0, 0, 0, 1, 0, 0, 0, 1, 0};
    std::memcpy(vertices.mapped, triangle.data(), sizeof(triangle));
    check(vmaFlushAllocation(e.allocator, vertices.allocation, 0, sizeof(triangle)));
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geometry.geometry.triangles = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
    geometry.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    geometry.geometry.triangles.vertexData.deviceAddress = vertices.address;
    geometry.geometry.triangles.vertexStride = 12;
    geometry.geometry.triangles.maxVertex = 2;
    geometry.geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
    VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build.flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.geometryCount = 1;
    build.pGeometries = &geometry;
    const uint32_t count = 1;
    VkAccelerationStructureBuildSizesInfoKHR size{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(e.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, &count,
                                            &size);
    const auto storage =
        e.buffer(size.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    build.dstAccelerationStructure = e.acceleration(storage, size.accelerationStructureSize);
    const auto scratch = e.buffer(size.buildScratchSize + e.scratchAlignment,
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    build.scratchData.deviceAddress = (scratch.address + e.scratchAlignment - 1) & ~(e.scratchAlignment - 1);
    VkQueryPoolCreateInfo query{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    query.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
    query.queryCount = 1;
    check(vkCreateQueryPool(e.device, &query, nullptr, &e.sizes));
    query.queryType = VK_QUERY_TYPE_TIMESTAMP;
    query.queryCount = 4;
    check(vkCreateQueryPool(e.device, &query, nullptr, &e.timestamps));
    auto command = e.begin();
    vkCmdResetQueryPool(command, e.sizes, 0, 1);
    vkCmdResetQueryPool(command, e.timestamps, 0, 4);
    vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, e.timestamps, 0);
    VkAccelerationStructureBuildRangeInfoKHR range{1, 0, 0, 0};
    const auto *rangePointer = &range;
    vkCmdBuildAccelerationStructuresKHR(command, 1, &build, &rangePointer);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &barrier, 0, nullptr, 0,
                         nullptr);
    vkCmdWriteAccelerationStructuresPropertiesKHR(command, 1, &build.dstAccelerationStructure,
                                                  VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, e.sizes, 0);
    vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, e.timestamps, 1);
    e.submit(command, 3);
    uint64_t compactedSize = 0;
    check(vkGetQueryPoolResults(e.device, e.sizes, 0, 1, sizeof(compactedSize), &compactedSize, sizeof(uint64_t),
                                VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    assert(compactedSize && compactedSize <= size.accelerationStructureSize);
    const auto compacted = e.buffer(compactedSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    const auto target = e.acceleration(compacted, compactedSize);
    command = e.begin();
    vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, e.timestamps, 2);
    VkCopyAccelerationStructureInfoKHR copy{VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR};
    copy.src = build.dstAccelerationStructure;
    copy.dst = target;
    copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
    vkCmdCopyAccelerationStructureKHR(command, &copy);
    vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, e.timestamps, 3);
    e.submit(command, 4);
    std::array<uint64_t, 4> times{};
    check(vkGetQueryPoolResults(e.device, e.timestamps, 0, 4, sizeof(times), times.data(), sizeof(uint64_t),
                                VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    const uint64_t mask = e.timestampBits == 64 ? UINT64_MAX : (uint64_t{1} << e.timestampBits) - 1;
    const auto elapsed =
        uint64_t(double(((times[1] - times[0]) & mask) + ((times[3] - times[2]) & mask)) * e.timestampPeriod);
    mcvr::chunkScheduling::FrameGpuBudget budget;
    budget.beginFrame(1);
    const auto reserved = budget.charge(1);
    budget.complete(reserved, elapsed, 1);
    budget.beginFrame(10);
    assert(budget.availableSections() >= 1);
    std::cout << "single queue BLAS " << size.accelerationStructureSize << " -> " << compactedSize
              << " B, measured build+compact " << elapsed << " ns\n";
}
#include "scene_layout_gpu_cases.inl"
#include "upscale_guides_gpu_cases.inl"
#include "external_compute_gpu_cases.inl"
} // namespace
int main(int argc, char **argv) {
    try {
        Environment environment;
        if (!environment.initialize(false, false, true)) {
            std::cout << "SKIP: no timeline/BDA/AS/synchronization2 queue with timestamps\n";
            return 77;
        }
        ringRoundTrip(environment);
        singleQueueCompaction(environment);
        if (argc != 6) throw std::runtime_error("Missing production S4 shader path");
        staticAssemblyRoundTrip(environment, argv[1]);
        segmentedDirectoryRoundTrip(environment);
        upscaleGuidesRoundTrip(environment, {argv[2], argv[3], argv[4], argv[5]});
        externalComputeRoundTrip(environment);
        std::cout << "production staging ring wrap and monotonic queue completion passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
