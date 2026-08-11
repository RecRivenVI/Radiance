#pragma once

#include "core/world_pipeline/world_options.hpp"
#include "core/world_pipeline/world_resources.hpp"
#include "core/world_pipeline/world_stage_types.hpp"

namespace mcvr::world {

class SecondaryPathStage {
  public:
    static StageIOContract ioContract();

    void appendShaderRequests(const std::shared_ptr<Framework> &framework,
                              const BuiltInWorldOptions &options,
                              const std::unordered_map<std::string, std::string> &worldDefines,
                              std::vector<CompiledShaderRequest> &requests) const;

    void buildPipelines(const std::shared_ptr<Framework> &framework,
                        const WorldResources &resources,
                        const BuiltInWorldOptions &options,
                        const std::vector<std::shared_ptr<vk::Shader>> &shaders,
                        size_t &offset);

    void record(const StageFrameContext &frame, const WorldResources &resources);
    void releaseWorldScene();
    void preClose();

    const std::vector<std::shared_ptr<vk::SBT>> &sbts() const {
        return pass_.sbts;
    }

  private:
    RtPassPipelineInstance pass_;
    std::shared_ptr<vk::ComputePipeline> dispatchPipeline_;
};

} // namespace mcvr::world
