#include "core/logging.hpp"
#include "core/failure_state.hpp"
#include "core/diagnostics/as_lifetime_trace.hpp"
#include "core/vulkan/as.hpp"
#include "core/diagnostics/scene_replay.hpp"

#include "core/vulkan/buffer_arena.hpp"
#include "core/vulkan/command.hpp"
#include "core/vulkan/device.hpp"
#include "core/vulkan/physical_device.hpp"
#include "core/vulkan/vma.hpp"

#include <algorithm>
#include <bit>
#include <iostream>

vk::BLAS::BLAS(std::shared_ptr<Device> device,
               VkAccelerationStructureKHR blas,
               std::shared_ptr<DeviceLocalBuffer> blasBuffer,
               VkDeviceSize storageBytes,
               VkDeviceSize storageOffset,
               VkBuildAccelerationStructureFlagsKHR buildFlags)
    : device_(device),
      blasBuffer_(blasBuffer),
      blas_(blas),
      storageBytes_(storageBytes),
      storageOffset_(storageOffset),
      buildFlags_(buildFlags) {
    VkAccelerationStructureDeviceAddressInfoKHR deviceAddressInfo{};
    deviceAddressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    deviceAddressInfo.accelerationStructure = blas_;
    blasDeviceAddress_ = vkGetAccelerationStructureDeviceAddressKHR(device->vkDevice(), &deviceAddressInfo);
    device_->resource(VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR, (uint64_t)blas_, blasDeviceAddress_, storageBytes_,
                      "MCVR BLAS", true);
    mcvr::diagnostics::as_lifetime::note(mcvr::diagnostics::as_lifetime::Kind::create, (uint64_t)blas_,
                                         blasDeviceAddress_, blasBuffer_->bufferAddress() + storageOffset,
                                         storageBytes_);
}

vk::BLAS::~BLAS() {
    device_->resource(VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR, (uint64_t)blas_, blasDeviceAddress_, 0, "MCVR BLAS",
                      false);
    mcvr::diagnostics::as_lifetime::note(mcvr::diagnostics::as_lifetime::Kind::destroy, (uint64_t)blas_,
                                         blasDeviceAddress_);
    vkDestroyAccelerationStructureKHR(device_->vkDevice(), blas_, nullptr);
}

std::shared_ptr<vk::DeviceLocalBuffer> vk::BLAS::blasBuffer() {
    return blasBuffer_;
}

VkAccelerationStructureKHR &vk::BLAS::blas() {
    return blas_;
}

VkDeviceAddress &vk::BLAS::blasDeviceAddress() {
    return blasDeviceAddress_;
}

std::shared_ptr<vk::BLAS> vk::BLAS::recordCompaction(const std::shared_ptr<VMA> &vma,
                                                     const std::shared_ptr<CommandBuffer> &commands,
                                                     VkDeviceSize bytes,
                                                     DeviceBufferArena *arena) {
    auto storage =
        arena ?
            arena->allocate(bytes) :
            DeviceBufferArena::Slice{DeviceLocalBuffer::create(vma, device_, false, bytes,
                                                               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                                                   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                               0, VMA_MEMORY_USAGE_GPU_ONLY, 256),
                                     0, bytes};
    VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    create.buffer = storage.buffer->vkBuffer();
    create.offset = storage.offset;
    create.size = bytes;
    create.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    if (auto result = vkCreateAccelerationStructureKHR(device_->vkDevice(), &create, nullptr, &handle);
        result != VK_SUCCESS)
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkCreateAccelerationStructureKHR(compacted BLAS)");
    auto compacted = BLAS::create(device_, handle, std::move(storage.buffer), bytes, storage.offset, buildFlags_);
    compacted->sourceGeometries = sourceGeometries;
    compacted->sourcePrimitiveCounts = sourcePrimitiveCounts;
    VkCopyAccelerationStructureInfoKHR copy{VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR};
    copy.src = blas_;
    copy.dst = handle;
    copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
#ifdef MCVR_BUILD_SCENE_REPLAY
    if (mcvr::replay::captureEnabled()) {
        compacted->captureGeometries = captureGeometries;
        compacted->capturePrimitiveCounts = capturePrimitiveCounts;
        mcvr::replay::registerBlasFlags(compacted.get(), buildFlags_);
    }
#endif
    vkCmdCopyAccelerationStructureKHR(commands->vkCommandBuffer(), &copy);
    return compacted;
}

vk::BLASCompactionQueries::BLASCompactionQueries(std::shared_ptr<Device> device, uint32_t capacity)
    : device_(std::move(device)) {
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
    info.queryCount = capacity;
    if (auto result = vkCreateQueryPool(device_->vkDevice(), &info, nullptr, &pool_); result != VK_SUCCESS)
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkCreateQueryPool(BLAS compaction)");
}

vk::BLASCompactionQueries::~BLASCompactionQueries() {
    vkDestroyQueryPool(device_->vkDevice(), pool_, nullptr);
}

void vk::BLASCompactionQueries::record(const std::shared_ptr<CommandBuffer> &commands,
                                       std::span<const VkAccelerationStructureKHR> handles) {
    commands->barriersMemory({{.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                               .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                               .dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                               .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR}});
    const auto count = static_cast<uint32_t>(handles.size());
    vkCmdResetQueryPool(commands->vkCommandBuffer(), pool_, 0, count);
    vkCmdWriteAccelerationStructuresPropertiesKHR(commands->vkCommandBuffer(), count, handles.data(),
                                                  VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, pool_, 0);
}

std::vector<VkDeviceSize> vk::BLASCompactionQueries::read(uint32_t count) const {
    std::vector<VkDeviceSize> sizes(count);
    const auto result =
        vkGetQueryPoolResults(device_->vkDevice(), pool_, 0, count, sizes.size() * sizeof(VkDeviceSize), sizes.data(),
                              sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    if (result != VK_SUCCESS)
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkGetQueryPoolResults(BLAS compaction)");
    return sizes;
}

vk::TLAS::TLAS(std::shared_ptr<Device> device,
               VkAccelerationStructureKHR tlas,
               std::shared_ptr<DeviceLocalBuffer> tlasBuffer)
    : device_(device), tlas_(tlas), tlasBuffer_(tlasBuffer) {
    VkAccelerationStructureDeviceAddressInfoKHR deviceAddressInfo{};
    deviceAddressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    deviceAddressInfo.accelerationStructure = tlas_;
    tlasDeviceAddress_ = vkGetAccelerationStructureDeviceAddressKHR(device->vkDevice(), &deviceAddressInfo);
    device_->resource(VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR, (uint64_t)tlas_, tlasDeviceAddress_,
                      tlasBuffer_->size(), "MCVR TLAS", true);
}

vk::TLAS::~TLAS() {
    device_->resource(VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR, (uint64_t)tlas_, tlasDeviceAddress_, 0, "MCVR TLAS",
                      false);
    vkDestroyAccelerationStructureKHR(device_->vkDevice(), tlas_, nullptr);
}

std::shared_ptr<vk::DeviceLocalBuffer> vk::TLAS::tlasBuffer() {
    return tlasBuffer_;
}

VkAccelerationStructureKHR &vk::TLAS::tlas() {
    return tlas_;
}

VkDeviceAddress &vk::TLAS::tlasDeviceAddress() {
    return tlasDeviceAddress_;
}

vk::BLASBuilder::BLASGeometryBuilder::BLASGeometryBuilder(vk::BLASBuilder &parent) : parent(parent) {}

vk::BLASBuilder::BLASGeometryBuilder &vk::BLASBuilder::BLASGeometryBuilder::definePlaceholderGeometry() {
    VkAccelerationStructureGeometryTrianglesDataKHR trianglesData{};
    trianglesData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    trianglesData.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT; // A format is needed, but it won't be used.
    trianglesData.vertexData.deviceAddress = 0;
    trianglesData.vertexStride = 0;
    trianglesData.maxVertex = 0;
    trianglesData.indexType = VK_INDEX_TYPE_NONE_KHR;
    trianglesData.indexData.deviceAddress = 0;
    trianglesData.transformData.deviceAddress = 0;

    VkAccelerationStructureGeometryKHR placeholderGeometry{};
    placeholderGeometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    placeholderGeometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    placeholderGeometry.geometry.triangles = trianglesData;

    placeholderGeometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;

    geometries.push_back(placeholderGeometry);
    primitiveCounts.push_back(0);

    return *this;
}

std::shared_ptr<vk::BLASBuilder> vk::BLASBuilder::BLASGeometryBuilder::endGeometries() {
    return parent.shared_from_this();
}

vk::BLASBuilder::BLASBuilder() : geometryBuilder_(*this) {}

std::shared_ptr<vk::BLASBuilder::BLASGeometryBuilder> vk::BLASBuilder::beginGeometries() {
    return std::shared_ptr<vk::BLASBuilder::BLASGeometryBuilder>(shared_from_this(), &geometryBuilder_);
}

std::shared_ptr<vk::BLASBuilder> vk::BLASBuilder::defineBuildProperty(VkBuildAccelerationStructureFlagsKHR flags) {
    mode_ = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    flags_ = flags;
    return shared_from_this();
}

std::shared_ptr<vk::BLASBuilder> vk::BLASBuilder::defineUpdateProperty(VkBuildAccelerationStructureFlagsKHR flags,
                                                                       VkAccelerationStructureKHR srcBLAS) {
    mode_ = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
    flags_ = flags;
    srcBLAS_ = srcBLAS;
    return shared_from_this();
}

std::shared_ptr<vk::BLASBuilder> vk::BLASBuilder::querySizeInfo(std::shared_ptr<Device> device) {
    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.mode = mode_;
    buildInfo.flags = flags_;
    buildInfo.geometryCount = static_cast<uint32_t>(geometryBuilder_.geometries.size());
    buildInfo.pGeometries = geometryBuilder_.geometries.data();

    sizeInfo_.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(device->vkDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                            &buildInfo, geometryBuilder_.primitiveCounts.data(), &sizeInfo_);

    return shared_from_this();
}

std::shared_ptr<vk::BLASBuilder> vk::BLASBuilder::allocateBuffers(std::shared_ptr<PhysicalDevice> physicalDevice,
                                                                  std::shared_ptr<Device> device,
                                                                  std::shared_ptr<VMA> vma) {
    blasBuffer_ = DeviceLocalBuffer::create(vma, device, false, sizeInfo_.accelerationStructureSize,
                                            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                            0, VMA_MEMORY_USAGE_GPU_ONLY, 256);

    scratchBuffer_ = DeviceLocalBuffer::create(
        vma, device, false,
        mode_ == VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR ? sizeInfo_.buildScratchSize :
                                                                  sizeInfo_.updateScratchSize,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, VMA_MEMORY_USAGE_GPU_ONLY,
        physicalDevice->accelerationStructProperties().minAccelerationStructureScratchOffsetAlignment);

    return shared_from_this();
}

std::shared_ptr<vk::BLAS> vk::BLASBuilder::buildAndSubmit(std::shared_ptr<Device> device,
                                                          std::shared_ptr<CommandBuffer> commandBuffer) {
    VkAccelerationStructureCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    createInfo.buffer = blasBuffer_->vkBuffer();
    createInfo.size = sizeInfo_.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

    if (const auto result = vkCreateAccelerationStructureKHR(device->vkDevice(), &createInfo, nullptr, &dstBLAS_);
        result != VK_SUCCESS) {
        mcvr::log::info("As") << "Cannot create BLAS" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkCreateAccelerationStructureKHR(BLAS triangles)");
    }

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.mode = mode_;
    buildInfo.flags = flags_;
    buildInfo.geometryCount = static_cast<uint32_t>(geometryBuilder_.geometries.size());
    buildInfo.pGeometries = geometryBuilder_.geometries.data();

    buildInfo.srcAccelerationStructure = srcBLAS_;
    buildInfo.dstAccelerationStructure = dstBLAS_;
    buildInfo.scratchData.deviceAddress = scratchBuffer_->bufferAddress();

    std::vector<VkAccelerationStructureBuildRangeInfoKHR> buildRanges;
    for (const auto &count : geometryBuilder_.primitiveCounts) {
        VkAccelerationStructureBuildRangeInfoKHR range{};
        range.primitiveCount = count;
        range.primitiveOffset = 0;
        buildRanges.push_back(range);
    }

    const VkAccelerationStructureBuildRangeInfoKHR *pBuildRanges = buildRanges.data();
    vkCmdBuildAccelerationStructuresKHR(commandBuffer->vkCommandBuffer(), 1, &buildInfo, &pBuildRanges);

    auto result = BLAS::create(device, dstBLAS_, blasBuffer_, sizeInfo_.accelerationStructureSize, 0, flags_);
    result->sourceGeometries = geometryBuilder_.geometries;
    result->sourcePrimitiveCounts = geometryBuilder_.primitiveCounts;
#ifdef MCVR_BUILD_SCENE_REPLAY
    if (mcvr::replay::captureEnabled()) {
        result->captureGeometries = geometryBuilder_.geometries;
        result->capturePrimitiveCounts = geometryBuilder_.primitiveCounts;
        mcvr::replay::registerBlasFlags(result.get(), flags_);
    }
#endif
    return result;
}

std::shared_ptr<vk::BLAS> vk::BLASBuilder::build(std::shared_ptr<Device> device) {
    VkAccelerationStructureCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    createInfo.buffer = blasBuffer_->vkBuffer();
    createInfo.size = sizeInfo_.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

    if (const auto result = vkCreateAccelerationStructureKHR(device->vkDevice(), &createInfo, nullptr, &dstBLAS_);
        result != VK_SUCCESS) {
        mcvr::log::info("As") << "Cannot create BLAS" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkCreateAccelerationStructureKHR(BLAS AABBs)");
    }

    auto result = BLAS::create(device, dstBLAS_, blasBuffer_, sizeInfo_.accelerationStructureSize, 0, flags_);
    result->sourceGeometries = geometryBuilder_.geometries;
    result->sourcePrimitiveCounts = geometryBuilder_.primitiveCounts;
#ifdef MCVR_BUILD_SCENE_REPLAY
    if (mcvr::replay::captureEnabled()) {
        result->captureGeometries = geometryBuilder_.geometries;
        result->capturePrimitiveCounts = geometryBuilder_.primitiveCounts;
        mcvr::replay::registerBlasFlags(result.get(), flags_);
    }
#endif
    return result;
}

std::shared_ptr<vk::BLAS> vk::BLASBuilder::buildExternal(std::shared_ptr<Device> device,
                                                         std::shared_ptr<DeviceLocalBuffer> buffer,
                                                         VkDeviceSize offset) {
    VkAccelerationStructureCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    createInfo.buffer = buffer->vkBuffer();
    createInfo.size = sizeInfo_.accelerationStructureSize;
    createInfo.offset = offset;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

    if (const auto result = vkCreateAccelerationStructureKHR(device->vkDevice(), &createInfo, nullptr, &dstBLAS_);
        result != VK_SUCCESS) {
        mcvr::log::info("As") << "Cannot create BLAS" << std::endl;
        mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkCreateAccelerationStructureKHR(BLAS update)");
    }

    auto result = BLAS::create(device, dstBLAS_, buffer, sizeInfo_.accelerationStructureSize, offset, flags_);
    result->sourceGeometries = geometryBuilder_.geometries;
    result->sourcePrimitiveCounts = geometryBuilder_.primitiveCounts;
#ifdef MCVR_BUILD_SCENE_REPLAY
    if (mcvr::replay::captureEnabled()) {
        result->captureGeometries = geometryBuilder_.geometries;
        result->capturePrimitiveCounts = geometryBuilder_.primitiveCounts;
        mcvr::replay::registerBlasFlags(result.get(), flags_);
    }
#endif
    return result;
}

void vk::BLASBuilder::submit(std::shared_ptr<vk::CommandBuffer> commandBuffer) {
    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.mode = mode_;
    buildInfo.flags = flags_;
    buildInfo.geometryCount = static_cast<uint32_t>(geometryBuilder_.geometries.size());
    buildInfo.pGeometries = geometryBuilder_.geometries.data();

    buildInfo.srcAccelerationStructure = srcBLAS_;
    buildInfo.dstAccelerationStructure = dstBLAS_;
    buildInfo.scratchData.deviceAddress = scratchBuffer_->bufferAddress();

    std::vector<VkAccelerationStructureBuildRangeInfoKHR> buildRanges;
    for (const auto &count : geometryBuilder_.primitiveCounts) {
        VkAccelerationStructureBuildRangeInfoKHR range{};
        range.primitiveCount = count;
        range.primitiveOffset = 0;
        buildRanges.push_back(range);
    }

    const VkAccelerationStructureBuildRangeInfoKHR *pBuildRanges = buildRanges.data();
    vkCmdBuildAccelerationStructuresKHR(commandBuffer->vkCommandBuffer(), 1, &buildInfo, &pBuildRanges);
}

void vk::BLASBuilder::submitExternal(std::shared_ptr<CommandBuffer> commandBuffer,
                                     VkDeviceAddress scratchBufferAddress) {
    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.mode = mode_;
    buildInfo.flags = flags_;
    buildInfo.geometryCount = static_cast<uint32_t>(geometryBuilder_.geometries.size());
    buildInfo.pGeometries = geometryBuilder_.geometries.data();

    buildInfo.srcAccelerationStructure = srcBLAS_;
    buildInfo.dstAccelerationStructure = dstBLAS_;
    buildInfo.scratchData.deviceAddress = scratchBufferAddress;

    std::vector<VkAccelerationStructureBuildRangeInfoKHR> buildRanges;
    for (const auto &count : geometryBuilder_.primitiveCounts) {
        VkAccelerationStructureBuildRangeInfoKHR range{};
        range.primitiveCount = count;
        range.primitiveOffset = 0;
        buildRanges.push_back(range);
    }

    const VkAccelerationStructureBuildRangeInfoKHR *pBuildRanges = buildRanges.data();
    vkCmdBuildAccelerationStructuresKHR(commandBuffer->vkCommandBuffer(), 1, &buildInfo, &pBuildRanges);
}

void vk::BLASBuilder::batchSubmit(std::vector<std::shared_ptr<BLASBuilder>> &builders,
                                  std::shared_ptr<CommandBuffer> commandBuffer) {
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> buildInfos;
    std::vector<std::vector<VkAccelerationStructureBuildRangeInfoKHR>> buildRanges;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR *> pbuildRanges;
    buildInfos.reserve(builders.size());
    buildRanges.reserve(builders.size());
    pbuildRanges.reserve(builders.size());

    for (int i = 0; i < builders.size(); i++) {
        VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
        buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        buildInfo.mode = builders[i]->mode_;
        buildInfo.flags = builders[i]->flags_;
        buildInfo.geometryCount = static_cast<uint32_t>(builders[i]->geometryBuilder_.geometries.size());
        buildInfo.pGeometries = builders[i]->geometryBuilder_.geometries.data();

        buildInfo.srcAccelerationStructure = builders[i]->srcBLAS_;
        buildInfo.dstAccelerationStructure = builders[i]->dstBLAS_;
        buildInfo.scratchData.deviceAddress = builders[i]->scratchBuffer_->bufferAddress();
        buildInfos.push_back(buildInfo);

        std::vector<VkAccelerationStructureBuildRangeInfoKHR> buildRange;
        for (const auto &count : builders[i]->geometryBuilder_.primitiveCounts) {
            VkAccelerationStructureBuildRangeInfoKHR range{};
            range.primitiveCount = count;
            range.primitiveOffset = 0;
            buildRange.push_back(range);
        }
        buildRanges.push_back(buildRange);
        pbuildRanges.push_back(buildRanges[buildRanges.size() - 1].data());
    }

    vkCmdBuildAccelerationStructuresKHR(commandBuffer->vkCommandBuffer(), buildInfos.size(), buildInfos.data(),
                                        pbuildRanges.data());
}


void vk::BLASBuilder::batchSubmitExternal(std::vector<std::shared_ptr<BLASBuilder>> &builders,
                                          std::vector<VkDeviceAddress> scratchBufferAddress,
                                          std::shared_ptr<CommandBuffer> commandBuffer) {
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> buildInfos;
    std::vector<std::vector<VkAccelerationStructureBuildRangeInfoKHR>> buildRanges;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR *> pbuildRanges;
    buildInfos.reserve(builders.size());
    buildRanges.reserve(builders.size());
    pbuildRanges.reserve(builders.size());

    for (int i = 0; i < builders.size(); i++) {
        VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
        buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        buildInfo.mode = builders[i]->mode_;
        buildInfo.flags = builders[i]->flags_;
        buildInfo.geometryCount = static_cast<uint32_t>(builders[i]->geometryBuilder_.geometries.size());
        buildInfo.pGeometries = builders[i]->geometryBuilder_.geometries.data();

        buildInfo.srcAccelerationStructure = builders[i]->srcBLAS_;
        buildInfo.dstAccelerationStructure = builders[i]->dstBLAS_;
        buildInfo.scratchData.deviceAddress = scratchBufferAddress[i];
        buildInfos.push_back(buildInfo);

        std::vector<VkAccelerationStructureBuildRangeInfoKHR> buildRange;
        for (const auto &count : builders[i]->geometryBuilder_.primitiveCounts) {
            VkAccelerationStructureBuildRangeInfoKHR range{};
            range.primitiveCount = count;
            range.primitiveOffset = 0;
            buildRange.push_back(range);
        }
        buildRanges.push_back(buildRange);
        pbuildRanges.push_back(buildRanges[buildRanges.size() - 1].data());
    }

    vkCmdBuildAccelerationStructuresKHR(commandBuffer->vkCommandBuffer(), buildInfos.size(), buildInfos.data(),
                                        pbuildRanges.data());
}

std::shared_ptr<vk::BLASBuilder> vk::BLASBatchBuilder::defineBLASBuilder() {
    auto blasBuilder = BLASBuilder::create();
    builders_.push_back(blasBuilder);
    return blasBuilder;
}

std::shared_ptr<vk::BLASBatchBuilder>
vk::BLASBatchBuilder::allocateBuffers(std::shared_ptr<PhysicalDevice> physicalDevice,
                                      std::shared_ptr<Device> device,
                                      std::shared_ptr<VMA> vma,
                                      Storage storage,
                                      DeviceBufferArena *arena) {
    const VkDeviceSize scratchAlignment =
        physicalDevice->accelerationStructProperties().minAccelerationStructureScratchOffsetAlignment;
    const VkDeviceSize blasAlignment = 256; // VK_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT_KHR

    auto alignUp = [](VkDeviceSize value, VkDeviceSize alignment) -> VkDeviceSize {
        return (value + alignment - 1) & ~(alignment - 1);
    };

    VkDeviceSize totalBlasSize = 0;
    VkDeviceSize totalScratchSize = 0;

    for (auto builder : builders_) {
        blasOffsets_.push_back(storage == Storage::shared ? totalBlasSize : 0);
        totalBlasSize += builder->sizeInfo_.accelerationStructureSize;
        totalBlasSize = alignUp(totalBlasSize, blasAlignment);

        scratchOffsets_.push_back(totalScratchSize);
        totalScratchSize += builder->mode_ == VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR ?
                                builder->sizeInfo_.buildScratchSize :
                                builder->sizeInfo_.updateScratchSize;
        totalScratchSize = alignUp(totalScratchSize, scratchAlignment);
    }

    auto createStorage = [&](VkDeviceSize size) {
        return DeviceLocalBuffer::create(vma, device, false, size,
                                         VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                             VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                         0, VMA_MEMORY_USAGE_GPU_ONLY, blasAlignment);
    };
    if (arena != nullptr) {
        blasBuffers_.reserve(builders_.size());
        for (size_t i = 0; i < builders_.size(); ++i) {
            auto slice = arena->allocate(builders_[i]->sizeInfo_.accelerationStructureSize);
            blasOffsets_[i] = slice.offset;
            blasBuffers_.push_back(std::move(slice.buffer));
        }
    } else if (storage == Storage::shared) {
        blasBuffers_.assign(builders_.size(), createStorage(totalBlasSize));
    } else {
        blasBuffers_.reserve(builders_.size());
        for (const auto &builder : builders_)
            blasBuffers_.push_back(createStorage(builder->sizeInfo_.accelerationStructureSize));
    }

    scratchBuffer_ = DeviceLocalBuffer::create(
        vma, device, false, totalScratchSize,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, VMA_MEMORY_USAGE_GPU_ONLY,
        physicalDevice->accelerationStructProperties().minAccelerationStructureScratchOffsetAlignment);

    for (int i = 0; i < scratchOffsets_.size(); i++) {
        scratchAddresses_.push_back(scratchBuffer_->bufferAddress() + scratchOffsets_[i]);
    }

    return shared_from_this();
}

std::vector<std::shared_ptr<vk::BLAS>> vk::BLASBatchBuilder::build(std::shared_ptr<Device> device) {
    std::vector<std::shared_ptr<vk::BLAS>> results;

    for (size_t i = 0; i < builders_.size(); ++i) {
        results.push_back(builders_[i]->buildExternal(device, blasBuffers_[i], blasOffsets_[i]));
    }

    return results;
}

void vk::BLASBatchBuilder::submit(std::shared_ptr<vk::CommandBuffer> commandBuffer) {
    BLASBuilder::batchSubmitExternal(builders_, scratchAddresses_, commandBuffer);
}

vk::TLASBuilder::TLASInstanceBuilder::TLASInstanceBuilder(TLASBuilder &parent) : parent(parent) {}

vk::TLASBuilder::TLASInstanceBuilder &
vk::TLASBuilder::TLASInstanceBuilder::defineInstance(VkTransformMatrixKHR transform,
                                                     uint32_t customIndex,
                                                     uint32_t mask,
                                                     uint32_t offset,
                                                     VkGeometryInstanceFlagsKHR flag,
                                                     const std::shared_ptr<BLAS> &blas) {
    VkAccelerationStructureInstanceKHR instance{};
    instance.transform = transform;
    instance.instanceCustomIndex = customIndex;
    instance.mask = mask;
    instance.instanceShaderBindingTableRecordOffset = offset;
    instance.flags = flag;
    instance.accelerationStructureReference = blas->blasDeviceAddress();
    instances.push_back(instance);
    instanceModels.push_back(blas.get());
    owners.push_back(blas);
    return *this;
}

bool vk::TLASBuilder::TLASInstanceBuilder::reserveInput(std::shared_ptr<Device> device,
                                                        std::shared_ptr<VMA> vma,
                                                        size_t count,
                                                        VkBufferUsageFlags usage,
                                                        bool reuseStorage) {
    const size_t bytes = sizeof(VkAccelerationStructureInstanceKHR) * count;
    const VkBufferUsageFlags fullUsage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                         VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | usage;
    if (!reuseStorage || !instanceBuffer || (instanceBuffer->usageFlags() & fullUsage) != fullUsage ||
        instanceBuffer->size() < bytes) {
        const size_t allocBytes = reuseStorage ? std::bit_ceil(std::max<size_t>(bytes, 4096)) : bytes;
        instanceBuffer = DeviceLocalBuffer::create(vma, device, false, allocBytes, fullUsage, 0,
                                                   VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 16);
        return false;
    }
    return true;
}

std::shared_ptr<vk::TLASBuilder> vk::TLASBuilder::TLASInstanceBuilder::endInstanceBuilder(
    std::shared_ptr<Device> device, std::shared_ptr<VMA> vma, VkBufferUsageFlags usage, bool reuseStorage) {
    reserveInput(device, vma, instances.size(), usage, reuseStorage);
    const size_t bytes = sizeof(VkAccelerationStructureInstanceKHR) * instances.size();
    instanceBuffer->uploadToStagingBuffer(instances.data(), bytes, 0);
    if (mcvr::diagnostics::as_lifetime::membershipEnabled()) {
        for (size_t i = 0; i < instances.size(); ++i) {
            if (instances[i].accelerationStructureReference == 0) continue;
            mcvr::diagnostics::as_lifetime::note(
                mcvr::diagnostics::as_lifetime::Kind::instance, (uint64_t)instanceModels[i]->blas(),
                instances[i].accelerationStructureReference, instanceBuffer->bufferAddress(), i);
        }
    }

    VkAccelerationStructureGeometryKHR geometry{};
    geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geometry.geometry.instances.arrayOfPointers = VK_FALSE;
    geometry.geometry.instances.data.deviceAddress = instanceBuffer->bufferAddress();
    geometries.assign(1, geometry);

    return parent.shared_from_this();
}

vk::TLASBuilder::TLASBuilder() : tlasInstanceBuilder_(*this) {}

vk::TLASBuilder::TLASInstanceBuilder &vk::TLASBuilder::beginInstanceBuilder() {
    gpuInstanceCount_ = 0;
    return tlasInstanceBuilder_;
}

void vk::TLASBuilder::adoptStorageFrom(TLASBuilder &previous, VkBufferUsageFlags requiredInstanceUsage) {
    if (previous.tlasInstanceBuilder_.instanceBuffer &&
        (previous.tlasInstanceBuilder_.instanceBuffer->usageFlags() & requiredInstanceUsage) == requiredInstanceUsage) {
        tlasInstanceBuilder_.instanceBuffer = std::move(previous.tlasInstanceBuilder_.instanceBuffer);
    }
    if (previous.tlasBuffer_) tlasBuffer_ = std::move(previous.tlasBuffer_);
    if (previous.scratchBuffer_) scratchBuffer_ = std::move(previous.scratchBuffer_);
}

void vk::TLASBuilder::useGpuInstances(std::shared_ptr<DeviceLocalBuffer> buffer, uint32_t count) {
    if (!buffer || !count || VkDeviceSize(count) * sizeof(VkAccelerationStructureInstanceKHR) > buffer->size())
        throw std::invalid_argument("Invalid GPU TLAS instance input");
    gpuInstanceCount_ = count;
    tlasInstanceBuilder_.instanceBuffer = std::move(buffer);
    VkAccelerationStructureGeometryKHR geometry{};
    geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geometry.geometry.instances.data.deviceAddress = tlasInstanceBuilder_.instanceBuffer->bufferAddress();
    tlasInstanceBuilder_.geometries.assign(1, geometry);
}

uint32_t vk::TLASBuilder::instanceCount() const {
    return gpuInstanceCount_ ? gpuInstanceCount_ : static_cast<uint32_t>(tlasInstanceBuilder_.instances.size());
}

std::shared_ptr<vk::TLASBuilder> vk::TLASBuilder::defineBuildProperty(VkBuildAccelerationStructureFlagsKHR flags) {
    mode_ = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    flags_ = flags;
    srcTLAS_ = VK_NULL_HANDLE;
    return shared_from_this();
}

std::shared_ptr<vk::TLASBuilder> vk::TLASBuilder::defineUpdateProperty(VkBuildAccelerationStructureFlagsKHR flags,
                                                                       VkAccelerationStructureKHR srcTLAS) {
    mode_ = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
    flags_ = flags;
    srcTLAS_ = srcTLAS;
    return shared_from_this();
}

std::shared_ptr<vk::TLASBuilder> vk::TLASBuilder::querySizeInfo(std::shared_ptr<Device> device) {
    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.mode = mode_;
    buildInfo.flags = flags_;
    buildInfo.geometryCount = static_cast<uint32_t>(tlasInstanceBuilder_.geometries.size()); // normally 1
    buildInfo.pGeometries = tlasInstanceBuilder_.geometries.data(); // TODO: actually not necessary

    const uint32_t count = instanceCount();
    sizeInfo_.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(device->vkDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                            &buildInfo, &count, &sizeInfo_);
    return shared_from_this();
}

std::shared_ptr<vk::TLASBuilder> vk::TLASBuilder::allocateBuffers(std::shared_ptr<PhysicalDevice> physicalDevice,
                                                                  std::shared_ptr<Device> device,
                                                                  std::shared_ptr<VMA> vma,
                                                                  bool reuseStorage) {
    if (!reuseStorage || !tlasBuffer_ || tlasBuffer_->size() < sizeInfo_.accelerationStructureSize) {
        const size_t allocBytes =
            reuseStorage ? std::bit_ceil(std::max<size_t>(sizeInfo_.accelerationStructureSize, size_t{4096})) :
                           sizeInfo_.accelerationStructureSize;
        tlasBuffer_ = DeviceLocalBuffer::create(vma, device, false, allocBytes,
                                                VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                0, VMA_MEMORY_USAGE_GPU_ONLY, 256);
    }

    const size_t scratchAlign = std::max<size_t>(
        4096, physicalDevice->accelerationStructProperties().minAccelerationStructureScratchOffsetAlignment);
    const auto requiredScratch = reuseStorage && (flags_ & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR) ?
                                     std::max(sizeInfo_.buildScratchSize, sizeInfo_.updateScratchSize) :
                                 mode_ == VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR ? sizeInfo_.buildScratchSize :
                                                                                           sizeInfo_.updateScratchSize;
    if (!reuseStorage || !scratchBuffer_ || scratchBuffer_->size() < requiredScratch) {
        const size_t allocBytes =
            reuseStorage ? std::bit_ceil(std::max<size_t>(requiredScratch, scratchAlign)) : requiredScratch;
        scratchBuffer_ = DeviceLocalBuffer::create(
            vma, device, false, allocBytes,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0,
            VMA_MEMORY_USAGE_GPU_ONLY,
            physicalDevice->accelerationStructProperties().minAccelerationStructureScratchOffsetAlignment);
    }

    return shared_from_this();
}

std::shared_ptr<vk::TLAS> vk::TLASBuilder::buildAndSubmit(std::shared_ptr<Device> device,
                                                          std::shared_ptr<CommandBuffer> commandBuffer,
                                                          bool assembledInstances,
                                                          std::shared_ptr<TLAS> target) {
    device->checkpoint(commandBuffer->vkCommandBuffer(), "world.TLAS.build");
    assembledInstances |= gpuInstanceCount_ != 0;
    if (!assembledInstances)
        tlasInstanceBuilder_.instanceBuffer->uploadToBuffer(
            commandBuffer, tlasInstanceBuilder_.instances.size() * sizeof(VkAccelerationStructureInstanceKHR), 0, 0);
    std::vector<vk::CommandBuffer::BufferMemoryBarrier> bufferBarriers{{
        .srcStageMask = assembledInstances ? VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT :
                                             VK_PIPELINE_STAGE_2_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = tlasInstanceBuilder_.instanceBuffer,
    }};
    commandBuffer->barriersBufferImage(bufferBarriers, {});

    if (target && target->tlasBuffer() == tlasBuffer_) {
        dstTLAS_ = target->tlas();
    } else {
        VkAccelerationStructureCreateInfoKHR tlasCreateInfo{};
        tlasCreateInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        tlasCreateInfo.buffer = tlasBuffer_->vkBuffer();
        tlasCreateInfo.size = tlasBuffer_->size();
        tlasCreateInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;

        if (const auto result =
                vkCreateAccelerationStructureKHR(device->vkDevice(), &tlasCreateInfo, nullptr, &dstTLAS_);
            result != VK_SUCCESS) {
            mcvr::log::info("As") << "Cannot create TLAS" << std::endl;
            mcvr::failure::raise(mcvr::failure::Kind::runtime, result, "vkCreateAccelerationStructureKHR(TLAS)");
        }
        target = TLAS::create(device, dstTLAS_, tlasBuffer_);
    }

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.mode = mode_;
    buildInfo.flags = flags_;
    buildInfo.geometryCount = static_cast<uint32_t>(tlasInstanceBuilder_.geometries.size());
    buildInfo.pGeometries = tlasInstanceBuilder_.geometries.data();

    buildInfo.srcAccelerationStructure = srcTLAS_;
    buildInfo.dstAccelerationStructure = dstTLAS_;
    buildInfo.scratchData.deviceAddress = scratchBuffer_->bufferAddress();

    VkAccelerationStructureBuildRangeInfoKHR buildRanges{};
    buildRanges.primitiveCount = instanceCount();
    buildRanges.primitiveOffset = 0;

    const VkAccelerationStructureBuildRangeInfoKHR *pBuildRanges = &buildRanges;
    mcvr::diagnostics::as_lifetime::note(
        mcvr::diagnostics::as_lifetime::Kind::build, (uint64_t)dstTLAS_, (uint64_t)commandBuffer->vkCommandBuffer(),
        tlasInstanceBuilder_.instanceBuffer->bufferAddress(), buildRanges.primitiveCount);
    vkCmdBuildAccelerationStructuresKHR(commandBuffer->vkCommandBuffer(), 1, &buildInfo, &pBuildRanges);

    return target;
}
