#define VMA_IMPLEMENTATION
#include "core/render/modules/world/nrd/nrd_activity.hpp"
#include "core/vulkan/shader.hpp"
#include "core/vulkan/staging_ring.hpp"
#include "core/vulkan/queue_signal_batch.hpp"
#include <NRD.h>
#include <glm/gtc/packing.hpp>
#include <array>
#include <cassert>
#include <cstring>
#include <iostream>
#include <stdexcept>
namespace {
void check(VkResult result) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(result == VK_ERROR_DEVICE_LOST ? "VK_ERROR_DEVICE_LOST" :
                                                                  "NRD GPU test: " + std::to_string(result));
}
#include "scene_gpu_environment.hpp"
#include "gpu_image_fixture.hpp"
std::array<uint32_t, 4> reflectedWords(uint32_t &constantSize) {
    nrd::Instance *instance{};
    const nrd::DenoiserDesc denoiser{nrd::Identifier(nrd::Denoiser::REBLUR_SPECULAR), nrd::Denoiser::REBLUR_SPECULAR};
    const nrd::InstanceCreationDesc create{{}, &denoiser, 1};
    assert(nrd::CreateInstance(create, instance) == nrd::Result::SUCCESS);
    struct Release {
        nrd::Instance *instance;
        ~Release() {
            nrd::DestroyInstance(*instance);
        }
    } release{instance};
    auto *desc = nrd::GetInstanceDesc(*instance);
    constantSize = desc->constantBufferMaxDataSize;
    uint32_t reflected = 0;
    std::array<uint32_t, 4> words{};
    for (uint32_t i = 0; i < desc->pipelinesNum; ++i) {
        const auto &pipeline = desc->pipelines[i];
        if (!pipeline.hasConstantData || std::string_view(pipeline.shaderIdentifier).starts_with("Clear.")) continue;
        auto current = mcvr::nrd_activity::reblurResetWords(
            {reinterpret_cast<const uint32_t *>(pipeline.computeShaderSPIRV.bytecode),
             pipeline.computeShaderSPIRV.size / 4},
            constantSize);
        if (reflected) assert(current == words);
        words = current;
        ++reflected;
    }
    assert(reflected > 8);
    nrd::CommonSettings common{};
    for (int i = 0; i < 4; ++i) {
        common.viewToClipMatrix[i * 4 + i] = 1;
        common.viewToClipMatrixPrev[i * 4 + i] = 1;
        common.worldToViewMatrix[i * 4 + i] = 1;
        common.worldToViewMatrixPrev[i * 4 + i] = 1;
    }
    common.resourceSize[0] = common.resourceSizePrev[0] = common.rectSize[0] = common.rectSizePrev[0] = 64;
    common.resourceSize[1] = common.resourceSizePrev[1] = common.rectSize[1] = common.rectSizePrev[1] = 32;
    common.timeDeltaBetweenFrames = 16.6667f;
    nrd::ReblurSettings settings{};
    settings.enableAntiFirefly = true;
    settings.hitDistanceReconstructionMode = nrd::HitDistanceReconstructionMode::AREA_5X5;
    assert(nrd::SetDenoiserSettings(*instance, denoiser.identifier, &settings) == nrd::Result::SUCCESS);
    uint32_t largestPlan = 0;
    for (auto mode :
         {nrd::AccumulationMode::CLEAR_AND_RESTART, nrd::AccumulationMode::CONTINUE, nrd::AccumulationMode::RESTART}) {
        common.accumulationMode = mode;
        assert(nrd::SetCommonSettings(*instance, common) == nrd::Result::SUCCESS);
        const nrd::DispatchDesc *dispatches{};
        uint32_t count{};
        assert(nrd::GetComputeDispatches(*instance, &denoiser.identifier, 1, dispatches, count) ==
               nrd::Result::SUCCESS);
        largestPlan = std::max(largestPlan, count);
        assert(count > 0 && count <= mcvr::nrd_activity::maxDispatches);
        for (uint32_t d = 0; d < count; ++d) {
            const auto &dispatch = dispatches[d];
            const auto &pipeline = desc->pipelines[dispatch.pipelineIndex];
            if (!pipeline.hasConstantData || std::string_view(pipeline.shaderIdentifier).starts_with("Clear."))
                continue;
            for (uint32_t k = 0; k < 4; ++k) {
                assert(words[k] * 4 + 4 <= dispatch.constantBufferDataSize);
                uint32_t value{};
                std::memcpy(&value, dispatch.constantBufferData + words[k] * 4, 4);
                if (mode != nrd::AccumulationMode::CONTINUE)
                    assert(value == (k == 3 ? 1u : 0u));
                else if (k == 3)
                    assert(value == 0u);
                else if (k == 1 || k == 2)
                    assert(value != 0u);
            }
        }
        ++common.frameIndex;
    }
    std::cout << "NRD public restart constants matched; largest initialization/steady dispatch plan " << largestPlan
              << "/" << mcvr::nrd_activity::maxDispatches << '\n';

    std::cout << "Pinned NRD: reflected " << reflected << " REBLUR constant ABIs, restart fields ";
    for (auto w : words) std::cout << w << ' ';
    std::cout << '\n';
    return words;
}
void exercise(Environment &e, const char *shader) {
    using namespace mcvr::nrd_activity;
    uint32_t constantSize{};
    const auto words = reflectedWords(constantSize);
    auto program = vk::Shader::compileGlslToSpv(shader, VK_SHADER_STAGE_COMPUTE_BIT);
    Gate gate(e.device, program.spirv, vkGetDeviceProcAddr);
    constexpr uint32_t width = 35, height = 3;
    GuideImage guide(e, VK_FORMAT_R16G16B16A16_SFLOAT, width, height);
    auto control = e.buffer(controlSize,
                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                            true);
    auto history = e.buffer(4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    auto constants = e.buffer(constantSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    auto upload = e.buffer(width * height * 8, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    std::memset(control.mapped, 0, controlSize);
    std::memset(history.mapped, 0, 4);
    check(vmaFlushAllocation(e.allocator, control.allocation, 0, VK_WHOLE_SIZE));
    check(vmaFlushAllocation(e.allocator, history.allocation, 0, VK_WHOLE_SIZE));
    const Inputs in{control.handle, history.handle, guide.view};
    const std::array<VkDispatchIndirectCommand, 3> grids{{{4, 9, 1}, {1, 2, 1}, {37, 18, 1}}};
    const std::array<uint32_t, 5> counts{0, 17, 17, 0, 2};
    for (uint32_t step = 0; step < counts.size(); ++step) {
        std::memset(upload.mapped, 0, width * height * 8);
        for (uint32_t i = 0; i < counts[step]; ++i)
            static_cast<uint16_t *>(upload.mapped)[i * 4 + 1] = glm::packHalf1x16(1.f);
        // Near-zero normals must not be counted as valid guides.
        static_cast<uint16_t *>(upload.mapped)[(width * height - 1) * 4] = glm::packHalf1x16(.25f);
        std::fill_n(static_cast<uint32_t *>(constants.mapped), constantSize / 4, 0x3f400000u);
        check(vmaFlushAllocation(e.allocator, upload.allocation, 0, VK_WHOLE_SIZE));
        check(vmaFlushAllocation(e.allocator, constants.allocation, 0, VK_WHOLE_SIZE));
        auto command = e.begin();
        VkImageMemoryBarrier before{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        before.srcAccessMask = step ? VK_ACCESS_SHADER_READ_BIT : 0;
        before.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        before.oldLayout = step ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
        before.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        before.srcQueueFamilyIndex = before.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        before.image = guide.image;
        before.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &before);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {width, height, 1};
        vkCmdCopyBufferToImage(command, upload.handle, guide.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        auto after = before;
        after.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        after.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        after.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        after.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &after);
        gate.count(command, in, width, height);
        gate.mask(command, in, grids);
        gate.restart(command, in, constants.handle, words);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                             nullptr, 0, nullptr);
        e.submit(command, step + 1);
        for (const auto &b : {control, history, constants})
            check(vmaInvalidateAllocation(e.allocator, b.allocation, 0, VK_WHOLE_SIZE));
        const auto *c = static_cast<const uint32_t *>(control.mapped);
        const bool active = counts[step] > 0;
        const bool restart = active && (step == 0 || counts[step - 1] == 0);
        assert(c[0] == counts[step] && c[4] == (active ? (width + 15) / 16 : 0) && c[5] == 1 && c[6] == 1);
        assert(c[7] == uint32_t(restart));
        assert(*static_cast<const uint32_t *>(history.mapped) == uint32_t(active));
        for (uint32_t i = 0; i < grids.size(); ++i) {
            assert(c[16 + i * 3] == (active ? grids[i].x : 0));
            assert(c[17 + i * 3] == grids[i].y && c[18 + i * 3] == 1);
        }
        for (uint32_t i = 0; i < constantSize / 4; ++i) {
            uint32_t expected = 0x3f400000u;
            if (restart) {
                for (uint32_t k = 0; k < 4; ++k)
                    if (i == words[k]) expected = k == 3 ? 1u : 0u;
            }
            assert(static_cast<const uint32_t *>(constants.mapped)[i] == expected);
        }
    }
    std::cout
        << "NRD activity: exact tiled counts, zero/active indirect grids, continuous history and reactivation-only restart passed\n";
}
} // namespace
int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("Expected production activity shader");
        Environment e;
        if (!e.initialize()) return 77;
        exercise(e, argv[1]);
        return 0;
    } catch (const std::exception &x) {
        std::cerr << x.what() << '\n';
        return 1;
    }
}
