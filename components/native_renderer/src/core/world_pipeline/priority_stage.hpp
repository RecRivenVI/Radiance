#pragma once

#include "core/world_pipeline/world_options.hpp"
#include "core/world_pipeline/world_resources.hpp"
#include "core/world_pipeline/world_stage_types.hpp"

#include <memory>
#include <unordered_map>
#include <vector>

namespace mcvr::world {

// Renders priority_background (text backgrounds/layers), priority_geometry (outlines/first-person/priority layers),
// and composites them onto out:radiance.
class PriorityStage {
  public:
    static StageIOContract ioContract();

    void appendShaderRequests(const BuiltInWorldOptions &options,
                              const std::unordered_map<std::string, std::string> &stageExtraDefines,
                              std::vector<CompiledShaderRequest> &outRequests) const;

    void buildPipelines(const std::shared_ptr<Framework> &framework,
                        const WorldResources &resources,
                        const BuiltInWorldOptions &options,
                        const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                        size_t &shaderOffset);

    void record(const StageFrameContext &frame, const WorldResources &resources);

    void releaseWorldScene();
    void preClose();

    std::vector<std::shared_ptr<vk::SBT>> allSbts() const;

  private:
    RtPassPipelineInstance backgroundPass_;
    RtPassPipelineInstance geometryPass_;
    std::shared_ptr<vk::ComputePipeline> compositePipeline_;
    std::vector<bool> compositionDirty_;
};

} // namespace mcvr::world
