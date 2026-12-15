#pragma once

#include "core/world_pipeline/world_options.hpp"
#include "core/world_pipeline/world_stage_types.hpp"

#include <array>
#include <span>
#include <initializer_list>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class BlueNoise;

namespace mcvr::world {

enum class WorldResourceId : uint8_t {
    OutRadiance = 0,
    OutDiffuseAlbedoMetallic = 1,
    OutSpecularAlbedo = 2,
    OutNormalRoughness = 3,
    OutMotionVector = 4,
    OutLinearDepth = 5,
    OutSpecularHitDepth = 6,
    OutFirstHitDepth = 7,
    OutFirstHitDiffuseDirectLight = 8,
    OutFirstHitDiffuseIndirectLight = 9,
    OutFirstHitSpecular = 10,
    OutFirstHitClear = 11,
    OutFirstHitBaseEmission = 12,
    OutPriorityComposite = 13,
    OutFirstHitRefraction = 14,
    OutReflectionGuide = 15,
    OutReflectionMotionDepth = 16,
    OutTransmissionGuide = 17,
    OutTransmissionMotionDepth = 18,
    OutReflectionMaterialFactor = 19,
    OutTransmissionMaterialFactor = 20,

    TransLut,
    SkyCube,
    MaterialState,
    PostStarCloudTransmittance,
    VolumetricCloudTemporal,
    VolumetricCloudHistory,
    PriorityGeometry,
    PriorityBackground,

    CloudBasicNoise,
    CloudDetailNoise,
    CloudWeather,
    CloudCurl,
    CloudCoverageNoise,

    GuideInputBuffer,
};

// Owns Set 3 output images, Set 5 built-in runtime images/buffers, Set 6 execution flags,
// Sets 0..6 descriptor tables, BlueNoise tables, and parallel cached SPIR-V compilation.
class WorldResources {
  public:
    static constexpr uint32_t kOutputImageCount = 21;
    static constexpr uint32_t kGuideImageCount = 6;
    static constexpr size_t kOpticalGuideEntryBytes = 112;
    static constexpr size_t kSurfaceQueueEntryBytes = 3 * sizeof(uint32_t);
    static constexpr size_t kSecondaryQueueEntryBytes = 16 * sizeof(uint32_t);
    static constexpr size_t kSecondaryCommandBytes = sizeof(uint32_t) + sizeof(VkTraceRaysIndirectCommandKHR);
    static constexpr uint32_t kMaterialStateBinding = 3;
    static constexpr uint32_t kExecutionSet = 6;
    static constexpr uint32_t kExecutionBinding = 0;

    static constexpr std::array<std::string_view, kOutputImageCount> kOutputNames = {
        "out:radiance",
        "out:diffuse_albedo_metallic",
        "out:specular_albedo",
        "out:normal_roughness",
        "out:motion_vector",
        "out:linear_depth",
        "out:specular_hit_depth",
        "out:first_hit_depth",
        "out:first_hit_diffuse_direct_light",
        "out:first_hit_diffuse_indirect_light",
        "out:first_hit_specular",
        "out:first_hit_clear",
        "out:first_hit_base_emission",
        "out:priority_composite",
        "out:first_hit_refraction",
        "out:reflection_guide",
        "out:reflection_motion_depth",
        "out:transmission_guide",
        "out:transmission_motion_depth",
        "out:reflection_material_factor",
        "out:transmission_material_factor",
    };

    void init(const std::shared_ptr<Framework> &framework, const std::shared_ptr<WorldPipeline> &worldPipeline);

    bool setOrCreateOutputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                 std::vector<VkFormat> &formats,
                                 uint32_t frameIndex,
                                 BuiltInWorldOptions &options);

    void setUnusedOutputMask(uint32_t mask) {
        unusedOutputMask_ = mask;
    }
    uint32_t outputWriteMask() const {
        return outputWriteMask_;
    }

    void buildDescriptorTables();
    void initRuntimeResources(const BuiltInWorldOptions &options);
    void uploadStaticResources();
    void bindRuntimeDescriptorsForAllFrames();

    void resetSceneDescriptorsAfterGpuIdle();
    void onResourceReload();

    void bindFrameInputs(StageFrameContext &frame, const BuiltInWorldOptions &options, bool resetExecutionFlags);
    void captureReplayOutputsIfNeeded(const StageFrameContext &frame) const;

    void transition(const StageFrameContext &frame,
                    std::span<const WorldResourceId> reads,
                    std::span<const WorldResourceId> writes,
                    std::optional<WorldResourceId> fullscreenTarget = std::nullopt,
                    VkPipelineStageFlags2 consumer = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR) const;
    void transition(const StageFrameContext &frame,
                    std::initializer_list<WorldResourceId> reads,
                    std::initializer_list<WorldResourceId> writes,
                    std::optional<WorldResourceId> fullscreenTarget = std::nullopt,
                    VkPipelineStageFlags2 consumer = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR) const {
        transition(frame, std::span(reads.begin(), reads.size()), std::span(writes.begin(), writes.size()),
                   fullscreenTarget, consumer);
    }

    std::shared_ptr<vk::DescriptorTable> descriptorTable(uint32_t frameIndex) const {
        return descriptorTables_.at(frameIndex);
    }
    std::shared_ptr<vk::Shader> fullScreenVertexShader() const {
        return fullScreenVertexShader_;
    }
    std::shared_ptr<vk::DeviceLocalImage> imageFor(WorldResourceId id, uint32_t frameIndex) const;
    std::shared_ptr<vk::DeviceLocalBuffer> guideInputBuffer() const {
        return guideInputBuffer_;
    }
    const std::shared_ptr<vk::DeviceLocalBuffer> &guideCommandBuffer() const {
        return guideCommandBuffer_;
    }
    void resetGuideWork(const StageFrameContext &frame) const;
    const std::shared_ptr<vk::DeviceLocalBuffer> &secondaryWorkBuffer() const {
        return secondaryWorkBuffer_;
    }
    uint32_t frameCount() const {
        return frameCount_;
    }
    uint32_t viewCount() const {
        return viewCount_;
    }
    uint32_t renderWidth() const {
        return renderWidth_;
    }
    uint32_t renderHeight() const {
        return renderHeight_;
    }

    // Compiles all shader requests in parallel, reusing matching entries in sharedCache across rebuilds.
    static std::vector<std::shared_ptr<vk::Shader>>
    compileShaders(const std::shared_ptr<vk::Device> &device,
                   const BuiltInWorldOptions &options,
                   const std::vector<CompiledShaderRequest> &requests,
                   const std::unordered_map<std::string, std::string> &globalExtraDefines,
                   std::shared_ptr<BuiltInShaderCache> &sharedCache);

    static std::string computeShaderBuildKey(const BuiltInWorldOptions &options,
                                             const std::unordered_map<std::string, std::string> &globalExtraDefines);

    void preClose();

  private:
    uint32_t textureSlot(bool shared, uint32_t frameIndex) const {
        return shared ? frameIndex / std::max(1u, framesPerView_) : frameIndex;
    }
    bool isPlaceholderImage(uint32_t frameIndex, const std::shared_ptr<vk::DeviceLocalImage> &image) const;

    std::weak_ptr<Framework> framework_;
    std::weak_ptr<WorldPipeline> worldPipeline_;

    uint32_t frameCount_ = 0;
    uint32_t viewCount_ = 1;
    uint32_t framesPerView_ = 1;
    uint32_t renderWidth_ = 0;
    uint32_t renderHeight_ = 0;

    uint32_t unusedOutputMask_ = 0;
    uint32_t outputWriteMask_ = (1u << kOutputImageCount) - 1u;

    std::vector<std::unordered_map<VkFormat, std::shared_ptr<vk::DeviceLocalImage>>> outputPlaceholders_;
    std::array<std::vector<std::shared_ptr<vk::DeviceLocalImage>>, kOutputImageCount> outputs_;

    std::vector<std::shared_ptr<vk::DescriptorTable>> descriptorTables_;
    std::vector<std::shared_ptr<vk::DeviceLocalBuffer>> executionBuffers_;
    WorldExecutionFlags executionFlags_{};

    std::shared_ptr<BlueNoise> coverageNoise_;
    bool coverageNoisePending_ = true;

    std::shared_ptr<vk::Shader> fullScreenVertexShader_;

    // Samplers for Set 5 images
    std::shared_ptr<vk::Sampler> linearRepeatSampler_;
    std::shared_ptr<vk::Sampler> linearClampSampler_;
    std::shared_ptr<vk::Sampler> nearestClampSampler_;

    // Set 5 runtime images
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> transLutImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> skyCubeImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> materialStateImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> postStarCloudTransmittanceImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> volumetricCloudTemporalImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> volumetricCloudHistoryImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> priorityGeometryImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> priorityBackgroundImages_;

    // Set 5 imported cloud assets (uploaded once)
    std::shared_ptr<vk::DeviceLocalImage> cloudBasicNoiseImage_;
    std::shared_ptr<vk::DeviceLocalImage> cloudDetailNoiseImage_;
    std::shared_ptr<vk::DeviceLocalImage> cloudWeatherImage_;
    std::shared_ptr<vk::DeviceLocalImage> cloudCurlImage_;
    std::shared_ptr<vk::DeviceLocalImage> cloudCoverageNoiseImage_;
    bool cloudAssetsUploaded_ = false;

    // Set 5 runtime storage buffer
    std::shared_ptr<vk::DeviceLocalBuffer> guideInputBuffer_;
    std::shared_ptr<vk::DeviceLocalBuffer> guideCommandBuffer_;
    std::shared_ptr<vk::DeviceLocalBuffer> secondaryWorkBuffer_;
    std::shared_ptr<vk::DeviceLocalBuffer> guidePixelsBuffer_;
};

} // namespace mcvr::world
