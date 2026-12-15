#include "core/world_pipeline/named_scene_adapter.hpp"
#include "core/render/render_framework.hpp"
#include "core/vulkan/all_core_vulkan.hpp"
#include <algorithm>
#include <cstring>

namespace mcvr::world {
std::shared_ptr<const PathTracingScene>
NamedSceneAdapter::prepare(const std::shared_ptr<const PathTracingScene> &source,
                           const std::shared_ptr<Framework> &framework,
                           const std::shared_ptr<vk::CommandBuffer> &command) {
    if (!source || !source->tlas) return source;
    if (!source->namedInput) throw std::logic_error("External adapter requires named scene publication");
    auto &keep = framework->frameResourceRetainer();
    const auto device = framework->device();
    const auto vma = framework->vma();
    std::erase_if(refinements_, [](const auto &entry) { return entry.second.source.expired(); });
    auto output = std::make_shared<PathTracingScene>(*source);
    auto tlas = vk::TLASBuilder::create();
    auto &instances = tlas->beginInstanceBuilder();
    std::vector<uint32_t> offsets;
    std::vector<glm::mat4> history;
    std::vector<glm::uvec2> keys;
    for (const auto &instance : source->namedInput->instances) {
        std::vector<uint32_t> groups;
        const auto names = source->namedInput->groups(instance);
        groups.reserve(names.size());
        for (auto raw : names) groups.push_back(palette.index(hitgroups::Registry::global().name(raw)));
        if (groups.empty()) throw std::logic_error("Named BLAS has no shader class");
        const Key key{instance.model.get(), groups};
        auto &cached = refinements_[key];
        if (cached.source.expired()) {
            cached = {};
            cached.source = instance.model;
            const auto &geometry = instance.model->sourceGeometries;
            const auto &counts = instance.model->sourcePrimitiveCounts;
            if (geometry.size() != groups.size() || counts.size() != groups.size())
                throw std::logic_error("Named BLAS geometry contract mismatch");
            const bool uniform = std::all_of(groups.begin(), groups.end(), [&](auto id) { return id == groups[0]; });
            for (uint32_t first = 0; first < groups.size();) {
                uint32_t end = first + 1;
                while (end < groups.size() && groups[end] == groups[first]) ++end;
                auto model = uniform ? std::shared_ptr<vk::BLAS>{} : instance.model;
                if (!uniform) {
                    auto builder = vk::BLASBuilder::create();
                    auto geos = builder->beginGeometries();
                    geos->geometries.assign(geometry.begin() + first, geometry.begin() + end);
                    geos->primitiveCounts.assign(counts.begin() + first, counts.begin() + end);
                    builder = geos->endGeometries();
                    builder->defineBuildProperty(VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR)
                        ->querySizeInfo(device)
                        ->allocateBuffers(framework->physicalDevice(), device, vma);
                    model = builder->buildAndSubmit(device, command);
                    keep.retain(builder);
                }
                cached.parts.push_back({first, end - first, groups[first], std::move(model)});
                first = end;
            }
        }
        for (const auto &part : cached.parts) {
            const auto slot = uint32_t(offsets.size());
            instances.defineInstance(instance.value.transform, slot, instance.value.mask, 2 * part.group,
                                     instance.value.flags, part.model ? part.model : instance.model);
            offsets.push_back(instance.geometryBase + part.first);
            history.push_back(instance.previous);
            keys.emplace_back(instance.value.instanceCustomIndex, instance.geometryBase + part.first);
        }
    }
    if (offsets.empty()) {
        output->tlas.reset();
        return output;
    }
    command->barriersMemory({{.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                              .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                              .dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                              .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR}});
    auto builder = instances.endInstanceBuilder(device, vma);
    builder->defineBuildProperty(VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR)
        ->querySizeInfo(device)
        ->allocateBuffers(framework->physicalDevice(), device, vma);
    output->tlas = builder->buildAndSubmit(device, command);
    keep.retain(builder);
    command->barriersMemory(
        {{.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
          .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
          .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
          .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR}});
    const auto upload = [&](const auto &values) {
        auto buffer = vk::DeviceLocalBuffer::create(vma, device, false, values.size() * sizeof(values[0]),
                                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        buffer->writeToStagingBuffer(
            [&](void *destination, size_t bytes) { std::memcpy(destination, values.data(), bytes); });
        buffer->uploadToBuffer(command);
        command->barriersBufferImage(
            {{.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
              .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
              .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
              .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
              .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
              .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
              .buffer = buffer}},
            {});
        return buffer;
    };
    output->blasOffsetsBuffer = upload(offsets);
    output->lastObjToWorldMat = upload(history);
    output->sceneSampleKeys = upload(keys);
    keep.retain(output);
    return output;
}
} // namespace mcvr::world
