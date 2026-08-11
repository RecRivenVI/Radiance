#pragma once

#include "core/world_pipeline/world_options.hpp"
#include "core/world_pipeline/world_resources.hpp"
#include "core/world_pipeline/world_stage_types.hpp"

#include <memory>
#include <unordered_map>
#include <vector>

namespace mcvr::world {

// Sparse optical reconstruction and layered coverage background passes.
class OpticalGuidesStage {
  public:
    static StageIOContract ioContract();

    void appendShaderRequests(const std::shared_ptr<Framework> &framework,
                              const BuiltInWorldOptions &options,
                              const std::unordered_map<std::string, std::string> &stageExtraDefines,
                              std::vector<CompiledShaderRequest> &outRequests) const;

    void buildPipelines(const std::shared_ptr<Framework> &framework,
                        const WorldResources &resources,
                        const BuiltInWorldOptions &options,
                        const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                        size_t &shaderOffset);

    void record(const StageFrameContext &frame, const WorldResources &resources, const BuiltInWorldOptions &options);

    void releaseWorldScene();
    void preClose();

    const std::vector<std::shared_ptr<vk::SBT>> &sbts() const {
        return guidesPass_.sbts;
    }

    const std::vector<std::shared_ptr<vk::SBT>> &coverageSbts() const {
        return coveragePass_.sbts;
    }

    const std::vector<std::shared_ptr<vk::SBT>> &coverageSurfaceSbts() const {
        return coverageSurfacePass_.sbts;
    }

  private:
    bool active_ = false;
    RtPassPipelineInstance guidesPass_;
    RtPassPipelineInstance coverageSurfacePass_;
    RtPassPipelineInstance coveragePass_;
    std::shared_ptr<vk::ComputePipeline> dispatchPipeline_;
};

} // namespace mcvr::world
