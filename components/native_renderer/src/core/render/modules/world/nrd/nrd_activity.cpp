#include "nrd_activity.hpp"
#include <spirv_reflect.h>
#include "core/failure_state.hpp"
#include <stdexcept>
#include <limits>
#include <string_view>
namespace mcvr::nrd_activity {
namespace {
    void checked(VkResult r) {
        if (r != VK_SUCCESS) mcvr::failure::raise(mcvr::failure::Kind::runtime, r, "NRD activity Vulkan operation");
    }
    void barrier(const VolkDeviceTable &api,
                 VkCommandBuffer c,
                 VkBuffer b,
                 VkPipelineStageFlags from,
                 VkAccessFlags source,
                 VkPipelineStageFlags to,
                 VkAccessFlags dest) {
        const VkBufferMemoryBarrier m{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                                      nullptr,
                                      source,
                                      dest,
                                      VK_QUEUE_FAMILY_IGNORED,
                                      VK_QUEUE_FAMILY_IGNORED,
                                      b,
                                      0,
                                      VK_WHOLE_SIZE};
        api.vkCmdPipelineBarrier(c, from, to, 0, 0, nullptr, 1, &m, 0, nullptr);
    }
} // namespace
Gate::Gate(VkDevice device, std::span<const uint32_t> spirv, PFN_vkGetDeviceProcAddr getDeviceProcAddr)
    : device_(device) {
    // The caller owns loader initialization; a DLL and an isolated test executable
    // can have distinct Volk globals. Retain this device's dispatch explicitly.
    if (!getDeviceProcAddr) throw std::invalid_argument("Missing Vulkan device loader");
#define NRD_ACTIVITY_LOAD(name)                                                                                        \
    vk_.name = reinterpret_cast<PFN_##name>(getDeviceProcAddr(device, #name));                                         \
    if (!vk_.name) throw std::runtime_error("Missing Vulkan command " #name)
    NRD_ACTIVITY_LOAD(vkCreateDescriptorSetLayout);
    NRD_ACTIVITY_LOAD(vkDestroyDescriptorSetLayout);
    NRD_ACTIVITY_LOAD(vkCreatePipelineLayout);
    NRD_ACTIVITY_LOAD(vkDestroyPipelineLayout);
    NRD_ACTIVITY_LOAD(vkCreateShaderModule);
    NRD_ACTIVITY_LOAD(vkDestroyShaderModule);
    NRD_ACTIVITY_LOAD(vkCreateComputePipelines);
    NRD_ACTIVITY_LOAD(vkDestroyPipeline);
    NRD_ACTIVITY_LOAD(vkCmdPipelineBarrier);
    NRD_ACTIVITY_LOAD(vkCmdBindPipeline);
    NRD_ACTIVITY_LOAD(vkCmdPushDescriptorSetKHR);
    NRD_ACTIVITY_LOAD(vkCmdPushConstants);
    NRD_ACTIVITY_LOAD(vkCmdFillBuffer);
    NRD_ACTIVITY_LOAD(vkCmdDispatch);
    NRD_ACTIVITY_LOAD(vkCmdUpdateBuffer);
    NRD_ACTIVITY_LOAD(vkCmdDispatchIndirect);
#undef NRD_ACTIVITY_LOAD

    try {
        std::array<VkDescriptorSetLayoutBinding, 4> bindings{};
        for (uint32_t i = 0; i < 4; ++i)
            bindings[i] = {i, i == 3 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                           VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        si.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
        si.bindingCount = 4;
        si.pBindings = bindings.data();
        checked(vk_.vkCreateDescriptorSetLayout(device, &si, nullptr, &set_));
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1;
        li.pSetLayouts = &set_;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &push;
        checked(vk_.vkCreatePipelineLayout(device, &li, nullptr, &layout_));
        VkShaderModule module{};
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = spirv.size_bytes();
        mi.pCode = spirv.data();
        checked(vk_.vkCreateShaderModule(device, &mi, nullptr, &module));
        VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pi.stage.module = module;
        pi.stage.pName = "main";
        pi.layout = layout_;
        auto result = vk_.vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &pipeline_);
        vk_.vkDestroyShaderModule(device, module, nullptr);
        checked(result);
    } catch (...) {
        if (pipeline_) vk_.vkDestroyPipeline(device_, pipeline_, nullptr);
        if (layout_) vk_.vkDestroyPipelineLayout(device_, layout_, nullptr);
        if (set_) vk_.vkDestroyDescriptorSetLayout(device_, set_, nullptr);
        throw;
    }
}
Gate::~Gate() {
    if (pipeline_) vk_.vkDestroyPipeline(device_, pipeline_, nullptr);
    if (layout_) vk_.vkDestroyPipelineLayout(device_, layout_, nullptr);
    if (set_) vk_.vkDestroyDescriptorSetLayout(device_, set_, nullptr);
}
void Gate::bind(VkCommandBuffer command, const Inputs &in, VkBuffer constants, const std::array<uint32_t, 8> &p) const {
    // The mode is a push constant: synchronize every statically accessible binding,
    // including modes whose runtime branch leaves that binding untouched.
    const VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
                                 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                                     VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_WRITE_BIT |
                                     VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
                                 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
    vk_.vkCmdPipelineBarrier(command,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                 VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &memory, 0, nullptr, 0, nullptr);
    const std::array<VkDescriptorBufferInfo, 3> buffers{
        {{in.control, 0, VK_WHOLE_SIZE}, {in.history, 0, VK_WHOLE_SIZE}, {constants, 0, VK_WHOLE_SIZE}}};
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, in.guide, VK_IMAGE_LAYOUT_GENERAL};
    std::array<VkWriteDescriptorSet, 4> writes{};
    for (uint32_t i = 0; i < 4; ++i) {
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = i == 3 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (i == 3)
            writes[i].pImageInfo = &image;
        else
            writes[i].pBufferInfo = &buffers[i];
    }
    vk_.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    vk_.vkCmdPushDescriptorSetKHR(command, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 4, writes.data());
    vk_.vkCmdPushConstants(command, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 32, p.data());
}
void Gate::count(VkCommandBuffer command, const Inputs &in, uint32_t w, uint32_t h) const {
    barrier(vk_, command, in.control, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    vk_.vkCmdFillBuffer(command, in.control, 0, 4, 0);
    barrier(vk_, command, in.control, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    bind(command, in, in.control, {0, w, h, 0, 0, 0, 0, 0});
    vk_.vkCmdDispatch(command, (w + 15) / 16, (h + 15) / 16, 1);
    barrier(vk_, command, in.control, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    barrier(vk_, command, in.history, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    bind(command, in, in.control, {1, w, h, 0, 0, 0, 0, 0});
    vk_.vkCmdDispatch(command, 1, 1, 1);
    barrier(vk_, command, in.control, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_HOST_READ_BIT);
}
void Gate::mask(VkCommandBuffer command, const Inputs &in, std::span<const VkDispatchIndirectCommand> grids) const {
    if (grids.empty() || grids.size() > maxDispatches) throw std::runtime_error("NRD activity dispatch capacity");
    barrier(vk_, command, in.control, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    vk_.vkCmdUpdateBuffer(command, in.control, dispatchOffset, grids.size_bytes(), grids.data());
    barrier(vk_, command, in.control, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    bind(command, in, in.control, {2, 0, 0, uint32_t(grids.size()), 0, 0, 0, 0});
    vk_.vkCmdDispatch(command, 1, 1, 1);
    barrier(vk_, command, in.control, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
}
void Gate::restart(VkCommandBuffer command,
                   const Inputs &in,
                   VkBuffer constants,
                   const std::array<uint32_t, 4> &offsets) const {
    barrier(vk_, command, constants, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    bind(command, in, constants, {3, 0, 0, 0, offsets[0], offsets[1], offsets[2], offsets[3]});
    vk_.vkCmdDispatchIndirect(command, in.control, resetOffset);
    barrier(vk_, command, constants, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_UNIFORM_READ_BIT);
}
std::array<uint32_t, 4> reblurResetWords(std::span<const uint32_t> spirv, uint32_t bytes) {
    SpvReflectShaderModule m{};
    if (spvReflectCreateShaderModule(spirv.size_bytes(), spirv.data(), &m) != SPV_REFLECT_RESULT_SUCCESS)
        throw std::runtime_error("NRD restart SPIR-V reflection failed");
    struct Release {
        SpvReflectShaderModule &m;
        ~Release() {
            spvReflectDestroyShaderModule(&m);
        }
    } release{m};
    const std::array<std::string_view, 4> names{"gStabilizationStrength", "gMaxAccumulatedFrameNum",
                                                "gMaxFastAccumulatedFrameNum", "gResetHistory"};
    std::array<uint32_t, 4> words;
    words.fill(UINT32_MAX);
    const auto visit = [&](auto &&self, const SpvReflectBlockVariable &v) -> void {
        for (uint32_t k = 0; k < 4; ++k)
            if (v.name && names[k] == v.name) {
                if (v.size != 4 || v.absolute_offset % 4 || v.absolute_offset + 4 > bytes)
                    throw std::runtime_error("NRD restart constant ABI mismatch");
                words[k] = v.absolute_offset / 4;
            }
        for (uint32_t k = 0; k < v.member_count; ++k) self(self, v.members[k]);
    };
    for (uint32_t b = 0; b < m.descriptor_binding_count; ++b)
        if (m.descriptor_bindings[b].descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER)
            visit(visit, m.descriptor_bindings[b].block);
    for (auto w : words)
        if (w == UINT32_MAX) throw std::runtime_error("NRD restart constant not present in shader ABI");
    return words;
}
} // namespace mcvr::nrd_activity
