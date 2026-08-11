#pragma once

#include "core/world_pipeline/world_options.hpp"
#include "core/world_pipeline/world_resources.hpp"
#include "core/world_pipeline/world_stage_types.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace mcvr::world {

// Primary imaging pass and the unified imaging route for devices without indirect tracing.
class PrimaryHitStage {
  public:
    enum class HitGroupVariant {
        World,
        PriorityBackground,
        PriorityGeometry,
    };

    static StageIOContract ioContract();

    static std::vector<MissShaderSpec> defaultMissShaders(const std::filesystem::path &packRoot);
    static std::vector<HitGroupSpec> defaultHitGroups(const std::filesystem::path &packRoot, HitGroupVariant variant);

    static size_t rtHitMissShaderCount(const std::vector<MissShaderSpec> &missSpecs,
                                       const std::vector<HitGroupSpec> &hitSpecs);

    static void appendRtShaderRequests(const std::vector<MissShaderSpec> &missSpecs,
                                       const std::vector<HitGroupSpec> &hitSpecs,
                                       const std::unordered_map<std::string, std::string> &baseDefines,
                                       std::vector<CompiledShaderRequest> &outRequests);

    static RtPassPipelineInstance
    finalizeRtPassPipeline(const std::shared_ptr<Framework> &framework,
                           const std::shared_ptr<vk::DescriptorTable> &layoutTable,
                           const std::string &passName,
                           const std::vector<MissShaderSpec> &missSpecs,
                           const std::vector<HitGroupSpec> &hitSpecs,
                           const std::shared_ptr<vk::Shader> &rayGenShader,
                           const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                           size_t &shaderOffset,
                           uint32_t frameCount,
                           bool isSharcUpdate);

    void appendShaderRequests(const std::shared_ptr<Framework> &framework,
                              const BuiltInWorldOptions &options,
                              const std::unordered_map<std::string, std::string> &worldExtraDefines,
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
        return worldPass_.sbts;
    }

  private:
    RtPassPipelineInstance worldPass_;
};

} // namespace mcvr::world
