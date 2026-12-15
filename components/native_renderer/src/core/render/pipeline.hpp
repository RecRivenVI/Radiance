#pragma once
#include "core/render/view_frame.hpp"
#include "core/render/texture_binding_snapshots.hpp"

#include "common/shared.hpp"
#include "common/singleton.hpp"
#include "core/all_extern.hpp"
#include "core/vulkan/all_core_vulkan.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>

struct WorldPipelineBuildParams {
    int moduleCount;
    int padding;
    char **moduleNames;
    int *imageFormats;
    int **inputIndices;
    int **outputIndices;
    int *attributeCounts;
    char ***attributeKVs;
};

class Framework;
class FrameworkContext;
class WorldModule;
struct WorldModuleContext;
struct WorldModuleRebuildState;
namespace mcvr::world {
class SceneService;
struct PublishedSceneSnapshot;
} // namespace mcvr::world
class UIModule;
class UIModuleContext;


class WorldPipeline;
struct WorldPipelineContext;

class Pipeline;
struct PipelineContext;

class WorldPipelineBlueprint : public SharedObject<WorldPipelineBlueprint> {
    friend WorldPipeline;
    friend Pipeline;

  public:
    WorldPipelineBlueprint(WorldPipelineBuildParams *params);
#ifdef MCVR_BUILD_SCENE_REPLAY
    std::string replayDescription() const;
#endif

  private:
    std::vector<std::string> moduleNames_;
    std::vector<std::vector<uint32_t>> modulesInputIndices_;
    std::vector<std::vector<uint32_t>> modulesOutputIndices_;
    std::vector<VkFormat> imageFormats_;
    std::vector<uint32_t> attributeCounts_;
    std::vector<std::vector<std::string>> attributeKVs_;
};

class WorldPipeline : public SharedObject<WorldPipeline> {
    friend Pipeline;
    friend WorldPipelineContext;
    friend WorldPipelineBlueprint;

  public:
    WorldPipeline();

    void init(std::shared_ptr<Framework> framework,
              std::shared_ptr<Pipeline> pipeline,
              std::vector<std::shared_ptr<WorldModuleRebuildState>> rebuildStates = {},
              VkExtent2D renderExtent = {},
              std::shared_ptr<mcvr::world::SceneService> reusableScene = nullptr);

    bool needsNamedTraversal = false;
    std::vector<std::shared_ptr<WorldModule>> &worldModules();
    std::vector<std::shared_ptr<WorldPipelineContext>> &contexts();
    static std::filesystem::path builtInShader(const std::filesystem::path &path);
    static VkDescriptorSetLayoutBinding sceneTextureBinding();
    std::shared_ptr<vk::DescriptorTable> textureSnapshot(const std::shared_ptr<vk::Device> &device);
    VkExtent2D renderExtent() const {
        return renderExtent_;
    }
    uint32_t viewCount() const {
        return viewCount_;
    }
    uint32_t framesPerView() const {
        return static_cast<uint32_t>(contexts_.size()) / viewCount_;
    }
    uint32_t viewForSlot(uint32_t slot) const {
        return mcvr::view::viewForSlot(slot, framesPerView());
    }
    size_t uniqueDispatchImageCount() const;

    void bindTexture(std::shared_ptr<vk::Sampler> sampler, std::shared_ptr<vk::DeviceLocalImage> image, int index);
    void onResourceReload();
    void releaseWorldScene();

  private:
    void dumpSharedImages(const char *label) const;

    std::vector<uint32_t> worldOutputs_;
    std::vector<std::string> auditModuleNames_;
    std::vector<std::shared_ptr<WorldModule>> worldModules_;
    std::vector<std::vector<std::shared_ptr<vk::DeviceLocalImage>>> sharedImages_;
    mcvr::TextureBindingSnapshots<std::pair<std::shared_ptr<vk::Sampler>, std::shared_ptr<vk::Image>>,
                                  vk::DescriptorTable>
        textureBindings_;
    std::shared_ptr<mcvr::world::SceneService> sceneService_;
    VkExtent2D renderExtent_{};
    uint32_t viewCount_ = 1;

    std::vector<std::shared_ptr<WorldPipelineContext>> contexts_;
};

struct WorldPipelineContext : public SharedObject<WorldPipelineContext> {
    friend class WorldPipeline;
    std::weak_ptr<FrameworkContext> frameworkContext;
    std::weak_ptr<WorldPipeline> worldPipeline;

    std::shared_ptr<vk::DeviceLocalImage> outputImage;
    std::shared_ptr<vk::DeviceLocalImage> auxiliaryDepthImage;
    std::vector<std::shared_ptr<WorldModuleContext>> worldModuleContexts;

    WorldPipelineContext(std::shared_ptr<FrameworkContext> frameworkContext,
                         std::shared_ptr<WorldPipeline> worldPipeline);

    std::shared_ptr<vk::DeviceLocalImage> pathTracingOutput(size_t port) const;
    void render();
    std::shared_ptr<const mcvr::world::PublishedSceneSnapshot> sceneForRecording(const FrameworkContext &context) const;

  private:
    std::shared_ptr<const mcvr::world::PublishedSceneSnapshot> publishedScene_;
};

class Pipeline : public SharedObject<Pipeline> {
    friend PipelineContext;

  public:
    static std::map<
        std::string,
        std::function<std::shared_ptr<WorldModule>(std::shared_ptr<Framework>, std::shared_ptr<WorldPipeline>)>>
        worldModuleConstructors;
    static std::map<std::string, std::pair<uint32_t, uint32_t>> worldModuleInOutImageNums;
    static std::map<std::string, std::function<void()>> worldModuleStaticPreCloser;
    static void collectWorldModules();
    static void beginNativeRebuild();
    static void endNativeRebuild();
    static bool nativeRebuildActive();

  public:
    Pipeline();
    ~Pipeline();

    void init(std::shared_ptr<Framework> framework);
    bool buildWorldPipelineBlueprint(WorldPipelineBuildParams *params, bool runtimeOnly = false);
    void recreate(std::shared_ptr<Framework> framework, bool resizeTargets, bool rebuildWorld, bool deferWorld = false);
    void activatePreparedWorld(std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> prepared);
    void close();
    std::shared_ptr<PipelineContext> acquirePipelineContext(std::shared_ptr<FrameworkContext> context);
    std::vector<std::shared_ptr<PipelineContext>> &contexts();
    void bindTexture(std::shared_ptr<vk::Sampler> sampler, std::shared_ptr<vk::DeviceLocalImage> image, int index);
    void onResourceReload();
    void releaseWorldScene();

    std::shared_ptr<UIModule> uiModule();
    std::shared_ptr<WorldPipeline> worldPipeline();

    std::shared_ptr<WorldPipelineBlueprint> worldPipelineBlueprint();

    bool isRecreationNeeded = false;

  private:
    static std::atomic<bool> nativeRebuildActive_;

    std::weak_ptr<Framework> framework_;

    std::shared_ptr<UIModule> uiModule_;
    std::shared_ptr<WorldPipeline> worldPipeline_;

    std::shared_ptr<WorldPipelineBlueprint> worldPipelineBlueprint_;
    std::shared_ptr<WorldPipelineBlueprint> lastGoodBlueprint_;

    std::shared_ptr<std::vector<std::shared_ptr<PipelineContext>>> contexts_;
};

struct PipelineContext : public SharedObject<PipelineContext> {
    std::weak_ptr<FrameworkContext> frameworkContext;

    std::shared_ptr<UIModuleContext> uiModuleContext;
    std::shared_ptr<WorldPipelineContext> worldPipelineContext;

    PipelineContext(std::shared_ptr<FrameworkContext> context, std::shared_ptr<Pipeline> pipeline);

    void fuseWorld();
};
