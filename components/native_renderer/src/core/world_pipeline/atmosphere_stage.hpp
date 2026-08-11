#pragma once

#include "core/world_pipeline/world_options.hpp"
#include "core/world_pipeline/world_resources.hpp"
#include "core/world_pipeline/world_stage_types.hpp"

#include <memory>
#include <vector>

namespace mcvr::world {

// Generates atmosphere transmittance LUT and sky cube map, and applies temporal volumetric clouds.
class AtmosphereStage {
  public:
    static StageIOContract skyContract();
    static StageIOContract cloudContract();

    void appendShaderRequests(const BuiltInWorldOptions &options,
                              const std::unordered_map<std::string, std::string> &worldExtraDefines,
                              std::vector<CompiledShaderRequest> &outRequests) const;

    void buildPipelines(const std::shared_ptr<Framework> &framework,
                        const WorldResources &resources,
                        const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                        size_t &shaderOffset);

    void recordSky(StageFrameContext &frame, const WorldResources &resources);
    void recordClouds(StageFrameContext &frame, const WorldResources &resources, const BuiltInWorldOptions &options);

    void preClose();

  private:
    struct FullScreenPassState {
        std::shared_ptr<vk::RenderPass> renderPass;
        std::vector<std::vector<std::shared_ptr<vk::Framebuffer>>> framebuffers;
        std::vector<std::shared_ptr<vk::GraphicsPipeline>> pipelines;
    };

    FullScreenPassState transLutPass_;
    FullScreenPassState skyCubePass_;
    std::shared_ptr<vk::ComputePipeline> cloudTemporalPipeline_;
    std::shared_ptr<vk::ComputePipeline> cloudApplyPipeline_;
};

} // namespace mcvr::world
