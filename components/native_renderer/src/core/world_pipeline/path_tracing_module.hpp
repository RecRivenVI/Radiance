#pragma once

#include "common/shared.hpp"
#include "common/singleton.hpp"
#include "core/world_pipeline/atmosphere_stage.hpp"
#include "core/world_pipeline/world_options.hpp"
#include "core/world_pipeline/world_resources.hpp"
#include "core/world_pipeline/optical_guides_stage.hpp"
#include "core/world_pipeline/priority_stage.hpp"
#include "core/world_pipeline/secondary_path_stage.hpp"
#include "core/world_pipeline/sharc_stage.hpp"
#include "core/world_pipeline/primary_hit_stage.hpp"
#include "core/render/modules/world/shader_pack/shader_pack.hpp"
#include "core/render/modules/world/world_module.hpp"

#include <memory>
#include <string>
#include <vector>

class BlueNoise;
class NrdModule;

namespace mcvr::world {

// Fixed world path tracing executor orchestrating explicit stages in built-in Default mode,
// plus a contract-validated adapter path for external world algorithm packs.
class PathTracingModule : public WorldModule, public SharedObject<PathTracingModule> {
  public:
    static constexpr std::string_view NAME = "render_pipeline.module.ray_tracing.name";
    static constexpr uint32_t inputImageNum = 0;
    static constexpr uint32_t outputImageNum = WorldResources::kOutputImageCount;

    PathTracingModule();

    void init(std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline);

    void setUnusedOutputMask(uint32_t mask);
    void setSparseOpticalConsumer(const std::shared_ptr<NrdModule> &consumer);

    bool setOrCreateInputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                std::vector<VkFormat> &formats,
                                uint32_t frameIndex) override;
    bool setOrCreateOutputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                 std::vector<VkFormat> &formats,
                                 uint32_t frameIndex) override;

    void setAttributes(int attributeCount, std::vector<std::string> &attributeKVs) override;

    void build() override;
    std::vector<std::shared_ptr<WorldModuleContext>> &contexts() override;

    void bindTexture(std::shared_ptr<vk::Sampler>, std::shared_ptr<vk::DeviceLocalImage>, int) override {}

    void onResourceReload() override;
    void releaseWorldScene() override;

    std::shared_ptr<WorldModuleRebuildState> captureRebuildState() const override;
    void restoreRebuildState(const std::shared_ptr<WorldModuleRebuildState> &state) override;

    void preClose() override;

    // Preflights an external algorithm pack (strict load + v1 contract + capability check + SPIR-V compile).
    static bool preflightExternalPack(const std::shared_ptr<Framework> &framework,
                                      const ShaderPack::BuildConfig &config,
                                      std::string &error);

    class ExternalAdapter;

  private:
    struct Context;
    struct ExternalContext;
    friend struct Context;
    friend struct ExternalContext;

    void buildBuiltInDefault();
    void buildExternalAdapter();

    bool useExternalAdapter_ = false;
    std::vector<std::string> rawAttributeKVs_;
    BuiltInWorldOptions options_;
    ShaderPack::BuildConfig externalConfig_;
    std::string language_ = "en_us";

    WorldResources resources_;
    SharcStage sharcStage_;
    AtmosphereStage atmosphereStage_;
    PrimaryHitStage primaryHitStage_;
    SecondaryPathStage secondaryPathStage_;
    OpticalGuidesStage opticalGuidesStage_;
    PriorityStage priorityStage_;
    std::shared_ptr<BuiltInShaderCache> shaderCache_;

    std::shared_ptr<ExternalAdapter> externalAdapter_;
    std::vector<std::shared_ptr<WorldModuleContext>> contexts_;
};

} // namespace mcvr::world
