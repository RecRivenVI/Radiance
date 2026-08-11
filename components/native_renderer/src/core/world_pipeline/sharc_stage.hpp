#pragma once

#include "core/diagnostics/sharc_audit.hpp"
#include "core/world_pipeline/world_options.hpp"
#include "core/world_pipeline/world_resources.hpp"
#include "core/world_pipeline/world_stage_types.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace mcvr::world {

// Manages SHaRC GPU hash tables, active-page compaction/resolve compute passes, and update raytracing pass.
class SharcStage {
  public:
    static constexpr uint32_t kCapacity = 1u << 23;
    static constexpr uint32_t kResolveWorkgroupSize = 64;
    static constexpr uint32_t kResolveGroups = kCapacity / kResolveWorkgroupSize;
    static constexpr uint32_t kResolvePageWords = (kResolveGroups + 31u) / 32u;

    struct SharcConfigData {
        uint32_t hashEntriesAddress[2];
        uint32_t lockAddress[2];
        uint32_t accumulationAddress[2];
        uint32_t resolvedAddress[2];
        glm::vec4 cameraPosition;
        glm::vec4 cameraPositionPrev;
        float sceneScale;
        float radianceScale;
        uint32_t accumulationFrameNum;
        uint32_t staleFrameNumMax;
        uint32_t capacity;
        uint32_t frameIndex;
        uint32_t enableAntiFireflyFilter;
        uint32_t useLockBuffer;
        uint32_t debugMode;
        uint32_t updateDownsampleFactor;
        uint32_t auditAddress[2];
    };

    static StageIOContract ioContract();

    void init(const std::shared_ptr<Framework> &framework,
              const WorldResources &resources,
              const BuiltInWorldOptions &options);

    void appendShaderRequests(const BuiltInWorldOptions &options,
                              const std::unordered_map<std::string, std::string> &worldExtraDefines,
                              std::vector<CompiledShaderRequest> &outRequests) const;

    void buildPipelines(const std::shared_ptr<Framework> &framework,
                        const WorldResources &resources,
                        const BuiltInWorldOptions &options,
                        const std::vector<std::shared_ptr<vk::Shader>> &compiledShaders,
                        size_t &shaderOffset);

    void resetAuditSlot(uint32_t frameIndex);
    void recordUpdateAndResolve(const StageFrameContext &frame,
                                const WorldResources &resources,
                                const BuiltInWorldOptions &options);
    void sealAudit(const StageFrameContext &frame);

    void releaseWorldScene();
    void onResourceReload();
    void preClose();

    bool active() const {
        return enabled_;
    }
    const std::vector<std::shared_ptr<vk::SBT>> &sbts() const {
        return updatePass_.sbts;
    }

  private:
    static bool activeResolveEnabled();
    VkResult clearStorage();
    void recordClearStorage(const std::shared_ptr<vk::CommandBuffer> &cmd);
    void updateConfig(const StageFrameContext &frame, const BuiltInWorldOptions &options);

    std::weak_ptr<Framework> framework_;
    bool enabled_ = false;
    bool activeResolve_ = true;

    std::shared_ptr<vk::DeviceLocalBuffer> hashEntriesBuffer_;
    std::shared_ptr<vk::DeviceLocalBuffer> lockBuffer_;
    std::shared_ptr<vk::DeviceLocalBuffer> accumulationBuffer_;
    std::shared_ptr<vk::DeviceLocalBuffer> resolvedBuffer_;
    std::vector<std::shared_ptr<vk::HostVisibleBuffer>> configBuffers_;
    std::vector<std::shared_ptr<mcvr::diagnostics::SharcAudit>> audits_;

    RtPassPipelineInstance updatePass_;
    std::shared_ptr<vk::ComputePipeline> resolvePipeline_;
    std::shared_ptr<vk::ComputePipeline> compactPipeline_;

    glm::dvec3 prevCameraPos_{0.0};
    std::optional<glm::dvec3> gridOrigin_;
    uint32_t sharcFrameIndex_ = 0;
    bool isFirstFrame_ = true;
};

} // namespace mcvr::world
