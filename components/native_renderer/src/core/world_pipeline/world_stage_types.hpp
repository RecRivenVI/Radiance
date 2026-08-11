#pragma once

#include "core/diagnostics/gpu_profile.hpp"
#include "core/render/hit_groups.hpp"
#include "core/vulkan/all_core_vulkan.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class Framework;
class FrameworkContext;
class WorldPipeline;
struct WorldPipelineContext;
namespace mcvr::world {
struct PublishedSceneSnapshot;
}

namespace mcvr::world {

struct StageIOContract {
    std::string_view name;
    std::vector<std::string_view> reads;
    std::vector<std::string_view> writes;
    std::string_view gpuSpanLabel;
};

struct WorldExecutionFlags {
    bool transLutReady = false;
    bool cloudHistoryPingInput = true;
    bool cloudHistoryReady = false;
};

struct MissShaderSpec {
    std::string name;
    std::filesystem::path relativePath;
};

struct HitGroupSpec {
    std::string name;
    std::optional<std::filesystem::path> closestHit;
    std::optional<std::filesystem::path> anyHit;
    std::optional<std::filesystem::path> intersection;
    std::unordered_map<std::string, std::string> definitions;
};

struct CompiledShaderRequest {
    std::filesystem::path absolutePath;
    VkShaderStageFlagBits stage = VK_SHADER_STAGE_ALL;
    std::unordered_map<std::string, std::string> localDefines;
    bool injectExecutionSource = true;
};

struct BuiltInShaderCache {
    std::string buildKey;
    std::unordered_map<std::string, std::shared_ptr<vk::Shader>> shaders;
};

struct StageFrameContext {
    std::shared_ptr<Framework> framework;
    std::shared_ptr<FrameworkContext> frameworkContext;
    std::shared_ptr<vk::CommandBuffer> commandBuffer;
    std::shared_ptr<vk::DescriptorTable> descriptorTable;
    std::shared_ptr<const PublishedSceneSnapshot> snapshot;
    uint32_t frameIndex = 0;
    uint32_t mainQueueIndex = 0;
    uint32_t renderWidth = 0;
    uint32_t renderHeight = 0;
    bool gpuProfiling = false;
    mcvr::profile::GpuFrame *auditGpu = nullptr;
    WorldExecutionFlags *executionFlags = nullptr;
};

struct RtPassPipelineConfig {
    std::string passName;
    std::shared_ptr<vk::DescriptorTable> layoutTable;
    std::shared_ptr<vk::Shader> rayGenShader;
    std::vector<std::pair<std::string, std::shared_ptr<vk::Shader>>> missShaders;
    struct CompiledHitGroup {
        std::string name;
        VkRayTracingShaderGroupTypeKHR type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
        std::shared_ptr<vk::Shader> closestHit;
        std::shared_ptr<vk::Shader> anyHit;
        std::shared_ptr<vk::Shader> intersection;
    };
    std::vector<CompiledHitGroup> hitGroups;
    std::string defaultHitGroupName = "default";
    uint32_t frameCount = 0;
    bool isSharcUpdate = false;
};

struct RtPassPipelineInstance {
    std::shared_ptr<vk::RayTracingPipeline> pipeline;
    std::vector<std::shared_ptr<vk::SBT>> sbts;
    std::unordered_map<std::string, uint32_t> hitGroupNameToIndex;
    uint32_t fallbackHitGroupIndex = 0;
    uint32_t shadowHitGroupIndex = 0;
    std::vector<mcvr::hitgroups::ResolvedLayout> hitGroupLayouts;
};

RtPassPipelineInstance buildRtPassPipeline(const std::shared_ptr<Framework> &framework,
                                           const RtPassPipelineConfig &config);

void uploadStaticSbtBatch(const std::shared_ptr<Framework> &framework,
                          const std::vector<std::shared_ptr<vk::SBT>> &sbts);

// Records an RT pass GPU timestamp scope if GPU audit recording is active.
class GpuStageScope {
  public:
    GpuStageScope(const StageFrameContext &frame, std::string_view passName);
    ~GpuStageScope();

    GpuStageScope(const GpuStageScope &) = delete;
    GpuStageScope &operator=(const GpuStageScope &) = delete;

  private:
    mcvr::profile::GpuFrame *auditGpu_ = nullptr;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    int stamp_ = -1;
};

} // namespace mcvr::world
