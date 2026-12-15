#pragma once
#include "core/all_extern.hpp"
#include "core/core_export.hpp"
#include <array>
#include <span>
namespace mcvr::nrd_activity {
inline constexpr uint32_t maxDispatches = 64;
inline constexpr VkDeviceSize prepareOffset = 16, resetOffset = 28, dispatchOffset = 64;
inline constexpr VkDeviceSize controlSize = dispatchOffset + maxDispatches * sizeof(VkDispatchIndirectCommand);
struct Inputs {
    VkBuffer control, history;
    VkImageView guide;
};
// One compute pipeline serves reduction, argument masking and conditional REBLUR restart.
class MCVR_CORE_API Gate {
  public:
    Gate(VkDevice device, std::span<const uint32_t> spirv, PFN_vkGetDeviceProcAddr getDeviceProcAddr);
    ~Gate();
    Gate(const Gate &) = delete;
    Gate &operator=(const Gate &) = delete;
    void count(VkCommandBuffer command, const Inputs &in, uint32_t width, uint32_t height) const;
    void mask(VkCommandBuffer command, const Inputs &in, std::span<const VkDispatchIndirectCommand> grids) const;
    void restart(VkCommandBuffer command,
                 const Inputs &in,
                 VkBuffer constants,
                 const std::array<uint32_t, 4> &offsets) const;

  private:
    void bind(VkCommandBuffer command,
              const Inputs &in,
              VkBuffer constants,
              const std::array<uint32_t, 8> &parameters) const;
    VolkDeviceTable vk_{};
    VkDevice device_;
    VkDescriptorSetLayout set_{};
    VkPipelineLayout layout_{};
    VkPipeline pipeline_{};
};
MCVR_CORE_API std::array<uint32_t, 4> reblurResetWords(std::span<const uint32_t> spirv, uint32_t constantBufferBytes);
} // namespace mcvr::nrd_activity
