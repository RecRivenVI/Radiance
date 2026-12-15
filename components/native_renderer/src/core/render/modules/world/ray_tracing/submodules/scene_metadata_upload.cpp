#include "core/render/modules/world/ray_tracing/submodules/world_prepare.hpp"
#include "core/diagnostics/frame_profile.hpp"
#include "core/diagnostics/table_delta.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/render/scene_scope.hpp"
#include "core/vulkan/staged_copies.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

bool WorldPrepareContext::uploadHistory(std::span<const glm::mat4> matrices,
                                        bool completedExclusiveSlot,
                                        VkBufferUsageFlags usage,
                                        const mcvr::ScenePartitions &parts) {
    const auto host = parts.hostStaticRows;
    const auto staticRows = parts.reserved.staticInstances;
    const auto rows = matrices.size() - host.y + staticRows;
    if (!rows) return false;
    mcvr::profile::Scope timing("pt.metadata.history-transport");
    historyUpload.encode(matrices, host.x, host.y);
    const auto bytes = historyUpload.words.size() * sizeof(glm::uvec4);
    const auto outputBytes = rows * sizeof(glm::mat4);
    if (bytes >= outputBytes && !staticRows) return false;

    auto context = frameworkContext.lock();
    auto framework = context->framework.lock();
    auto device = framework->device();
    auto command = context->worldCommandBuffer;
    auto packed = completedExclusiveSlot ? packedHistory : nullptr;
    auto output = completedExclusiveSlot && historyUploadTable ? lastObjToWorldMat : nullptr;
    auto table = completedExclusiveSlot ? historyUploadTable : nullptr;
    if (!packed || packed->size() < bytes)
        packed =
            vk::HostVisibleBuffer::create(framework->vma(), device, std::bit_ceil(std::max(bytes, sizeof(glm::uvec4))),
                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    if (!output || output->size() < outputBytes)
        output = vk::DeviceLocalBuffer::create(framework->vma(), device, false, std::bit_ceil(outputBytes), usage);
    if (bytes) packed->uploadToBuffer(historyUpload.words.data(), bytes, 0);
    if (!table) {
        table = vk::DescriptorTableBuilder{}
                    .beginDescriptorLayoutSet()
                    .beginDescriptorLayoutSetBinding()
                    .defineDescriptorLayoutSetBinding(
                        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT})
                    .defineDescriptorLayoutSetBinding(
                        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT})
                    .endDescriptorLayoutSetBinding()
                    .endDescriptorLayoutSet()
                    .definePushConstant({VK_SHADER_STAGE_COMPUTE_BIT, 0, 16})
                    .build(device);
    }
    table->bindBuffer(packed, 0, 0)->bindBuffer(output, 0, 1);
    if (!owner.historyUploadPipeline_) {
        auto shader =
            vk::Shader::create(device, (Renderer::folderPath / "shaders/world/scene_history_unpack_comp.spv").string());
        owner.historyUploadPipeline_ =
            vk::ComputePipelineBuilder{}.defineShader(shader).definePipelineLayout(table).build(device);
    }
    auto &keep = framework->frameResourceRetainer();
    keep.retain(packed);
    keep.retain(output);
    keep.retain(table);
    const auto cmd = command->vkCommandBuffer();
    const auto timestamp = context->auditGpu.begin(cmd, "scene-history-unpack-gpu");
    command->bindComputePipeline(owner.historyUploadPipeline_);
    const auto set = table->descriptorSet().front();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, table->vkPipelineLayout(), 0, 1, &set, 0, nullptr);
    const auto limit = framework->physicalDevice()->properties().limits.maxComputeWorkGroupCount[0];
    const auto count = static_cast<uint32_t>(rows);
    for (uint64_t first = 0; first < count;) {
        const uint32_t groups = static_cast<uint32_t>(std::min<uint64_t>((count - first + 63) / 64, limit));
        const uint32_t push[]{static_cast<uint32_t>(first), count, 0u, staticRows};
        vkCmdPushConstants(cmd, table->vkPipelineLayout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
        vkCmdDispatch(cmd, groups, 1, 1);
        first += uint64_t(groups) * 64;
    }
    command->barriersBufferImage(
        {{.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
          .srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT,
          .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
          .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
          .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
          .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
          .buffer = output}},
        {});
    context->auditGpu.end(cmd, timestamp);
    packedHistory = completedExclusiveSlot ? packed : nullptr;
    historyUploadTable = completedExclusiveSlot ? table : nullptr;
    lastObjToWorldMat = std::move(output);
    if (mcvr::profile::enabled()) {
        mcvr::profile::emit(mcvr::profile::frame, 5, "metadata.host-upload", 1, bytes);
        mcvr::profile::emit(mcvr::profile::frame, 5, "metadata.transforms.packed", matrices.size(), bytes);
        mcvr::profile::emit(mcvr::profile::frame, 5, "metadata.transforms.reused-tlas", staticRows,
                            staticRows * sizeof(glm::mat4));
    }
    return true;
}

void WorldPrepareContext::uploadMetadata(const mcvr::SceneMetadata &frame, const mcvr::ScenePartitions &parts) {
    mcvr::profile::Phases profile("pt.metadata.allocate-copy");
    auto context = frameworkContext.lock();
    auto framework = context->framework.lock();
    auto vma = framework->vma();
    auto device = framework->device();
    auto cmdBuffer = context->worldCommandBuffer;

    const bool observing = mcvr::profile::enabled();
    const auto epoch = mcvr::profile::epoch.load();
    const bool cold = epoch != metadataProfileEpoch;
    // acquireContext waited for this exclusive slot's fence. Auxiliary views and
    // repeated recordings in the same frame still need immutable versions.
    const bool completedExclusiveSlot =
        !SceneRecordingScope::active() && context->frameSerial != 0 && metadataRecordedFrame != context->frameSerial;
    metadataRecordedFrame = context->frameSerial;
    mcvr::profile::Accumulated allocationTime("pt.metadata.allocation");
    mcvr::profile::Accumulated copyTime("pt.metadata.staging-copy");
    mcvr::profile::Accumulated observationTime("pt.metadata.content-check");
    mcvr::profile::Accumulated recordTime("pt.metadata.upload-record");
    std::array<vk::CommandBuffer::BufferMemoryBarrier, 10> barriers;
    size_t pending = 0;
    const auto tables = metadataLayout.prepare(frame, parts);
    auto prepare = [&](const mcvr::SceneTable &data, TableState &table, const char *name, VkBufferUsageFlags usage) {
        const auto bytes = data.size();
        if (mcvr::profile::flowAuditEnabled()) {
            mcvr::profile::observeTable(table.cache.observedContent(), data, table.stride, name);
        }
        if (mcvr::profile::contentAuditEnabled()) {
            mcvr::profile::Scope observation(observationTime);
            auto &previous = table.observed;
            const bool equal = !cold && data.equals(std::as_bytes(std::span(previous)));
            mcvr::profile::emit(mcvr::profile::frame, 5, name, equal ? 0 : 1, bytes);
            if (!equal) {
                previous.resize(bytes);
                data.write(std::as_writable_bytes(std::span(previous)));
            }
        }
        // Rebase immutable ranges into the completed slot's spare buffer.
        mcvr::profile::Scope selectionTime("pt.metadata.select-content");
        std::vector<VkBufferCopy> uploads;
        const auto selection = table.cache.acquirePatched(
            data,
            [&](const mcvr::SceneTable &, const mcvr::SceneTablePatch &patch, const auto &source) {
                auto buffer = source;
                if (!patch.inPlace) {
                    buffer = completedExclusiveSlot ? table.cache.spareBuffer() : nullptr;
                    if (!buffer || buffer->size() < bytes) {
                        mcvr::profile::Scope allocation(allocationTime);
                        const auto capacity = std::bit_ceil(std::max<size_t>(bytes, 4096));
                        buffer = vk::DeviceLocalBuffer::create(vma, device, false, capacity, usage);
                        if (observing)
                            mcvr::profile::emit(mcvr::profile::frame, 5, (std::string(name) + ".allocation").c_str(), 1,
                                                capacity);
                    }
                }
                {
                    mcvr::profile::Scope copy(copyTime);
                    if (patch.uploadBytes) {
                        buffer->writeToStagingBuffer(patch.uploadBytes, [&](void *destination, size_t) {
                            auto *target = static_cast<std::byte *>(destination);
                            size_t offset = 0;
                            for (const auto &upload : patch.uploads) {
                                std::memcpy(target + offset, upload.bytes.data(), upload.bytes.size());
                                uploads.push_back({offset, upload.target, upload.bytes.size()});
                                offset += upload.bytes.size();
                            }
                        });
                    }
                }
                if (observing) {
                    mcvr::profile::emit(mcvr::profile::frame, 5, "metadata.host-upload", 1, patch.uploadBytes);
                    if (patch.inPlace)
                        mcvr::profile::emit(mcvr::profile::frame, 5, "metadata.resident-update", 1,
                                            patch.residentBytes);
                }
                if (mcvr::profile::flowAuditEnabled()) {
                    uint64_t copied = 0;
                    for (const auto &copy : patch.copies) copied += copy.bytes;
                    mcvr::profile::emit(mcvr::profile::frame, 5, (std::string(name) + ".host-upload").c_str(),
                                        patch.uploads.size(), patch.uploadBytes);
                    mcvr::profile::emit(mcvr::profile::frame, 5, (std::string(name) + ".gpu-copy").c_str(),
                                        patch.copies.size(), copied);
                }
                return buffer;
            },
            [&](const auto &buffer, const mcvr::SceneTablePatch &patch, const auto &source) {
                mcvr::profile::Scope record(recordTime);
                // The slot fence completed every earlier use of the selected target.
                if (source && !patch.inPlace) {
                    // Source tables are immutable. This also covers a source uploaded earlier
                    // in the same command stream, not just a completed previous frame.
                    cmdBuffer->barriersBufferImage(
                        {{
                            .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                            .dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                            .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
                            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                            .buffer = source,
                        }},
                        {});
                    std::vector<VkBufferCopy> copies;
                    copies.reserve(patch.copies.size());
                    for (const auto &copy : patch.copies) copies.push_back({copy.source, copy.target, copy.bytes});
                    vkCmdCopyBuffer(cmdBuffer->vkCommandBuffer(), source->vkBuffer(), buffer->vkBuffer(),
                                    uint32_t(copies.size()), copies.data());
                }
                if (!uploads.empty()) vk::recordStagedCopies(*buffer, cmdBuffer->vkCommandBuffer(), uploads);
                // Make the changed table ranges visible to the world passes.
                barriers.at(pending++) = {
                    .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                    VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                                    VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                    .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .buffer = buffer,
                };
            },
            [&](const auto &buffer) { framework->frameResourceRetainer().retain(buffer); }, true, true,
            completedExclusiveSlot, table.capacity);
        table.capacity = selection.buffer->size();
        if (observing)
            mcvr::profile::emit(mcvr::profile::frame, 5, selection.uploaded ? "metadata.upload" : "metadata.reuse", 1,
                                bytes);
        return selection.buffer;
    };
    const VkBufferUsageFlags addressUsage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    auto &state = metadataTables;
    blasOffsetsBuffer = prepare(tables.offsets, state.offsets, "metadata.offsets.changed", addressUsage);
    const auto &rows = tables.geometry;
    auto &columns = state.geometry;
    indexBufferAddr = prepare(rows.indices, columns.indices, "metadata.indices.changed", addressUsage);
    positionBufferAddr = prepare(rows.positions, columns.positions, "metadata.positions.changed", addressUsage);
    materialBufferAddr = prepare(rows.materials, columns.materials, "metadata.materials.changed", addressUsage);
    lastIndexBufferAddr = prepare(rows.lastIndices, columns.lastIndices, "metadata.last-indices.changed", addressUsage);
    lastPositionBufferAddr =
        prepare(rows.lastPositions, columns.lastPositions, "metadata.last-positions.changed", addressUsage);
    if (!parts.packHistory || !uploadHistory(frame.transforms, completedExclusiveSlot, addressUsage, parts)) {
        historyUploadTable.reset();
        lastObjToWorldMat = prepare(metadataLayout.history(frame, parts), state.transforms,
                                    "metadata.transforms.changed", addressUsage);
    }
    instanceAppearanceBuffer = prepare(rows.appearances, columns.appearances, "metadata.appearances.changed",
                                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    waterExclusionBuffer = prepare(mcvr::sceneTable(frame.water), state.water, "metadata.water.changed",
                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    sceneSampleKeys = prepare(tables.sampleKeys, state.sampleKeys, "metadata.sample-keys.changed",
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    if (pending) {
        mcvr::profile::Scope record(recordTime);
        cmdBuffer->barriersBufferImageSpan(std::span(barriers).first(pending), {});
    }
    if (observing) {
        metadataProfileEpoch = epoch;
        mcvr::profile::emit(mcvr::profile::frame, 5, "metadata.barrier-groups", pending != 0, 0);
    }
}
