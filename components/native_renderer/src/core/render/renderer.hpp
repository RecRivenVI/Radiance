#pragma once

#include "common/singleton.hpp"
#include "core/all_extern.hpp"
#include "core/vulkan/all_core_vulkan.hpp"

#include <filesystem>

class Textures;
class Framebuffers;
class Framework;
class FrameworkContext;
class Buffers;
class World;
class Chunks;

struct Options {
    uint32_t maxFps = 1e6;
    uint32_t inactivityFpsLimit = 1e6;
    bool vsync = true;
    uint32_t dlssMode = 1;
    int dlssSrModel = 0;
    int dlssRrModel = 4; // Preserve the accepted Ponder baseline globally.
    int dlssFgModel = 0;
    bool dlssFrameGeneration = false;
    int reflexMode = 1;
    uint32_t upscalerType = 1;
    uint32_t upscalerQuality = 0;
    uint32_t denoiserMode = 1;
    uint32_t rayBounces = 4;
    uint32_t debugMode = 0;
    bool needRecreate = false;
    bool presentationChanged = false;
    bool hdrEnabled = false;
    float displayWhiteNits = 200.f;
    float uiWhiteNits = 0.f;
    float displayPeakNits = 0.f;
    bool bloomEnabled = true;
    float bloomStrength = 0.03f;

    uint32_t chunkBuildingBatchSize = 2;
    uint32_t chunkBuildingTotalBatches = 4;
    bool collectChunkEmission = false;
};

class Renderer : public Singleton<Renderer> {
    friend class Singleton<Renderer>;

  public:
    static std::filesystem::path folderPath;
    static Options options;

    ~Renderer();

    std::shared_ptr<Framework> framework();
    bool tessellationSupported() const noexcept;
    std::shared_ptr<Textures> textures(const FrameworkContext *overlay = nullptr);
    std::shared_ptr<Framebuffers> framebuffers(const FrameworkContext *overlay = nullptr);
    bool defaultDrawFramebufferBound() const;
    uint64_t producerFramebufferBindings() const;
    bool producerFramebufferTexture(uint32_t id) const;
    std::shared_ptr<Buffers> buffers(const FrameworkContext *overlay = nullptr);
    uint32_t allocatePersistentBufferName();
    void releasePersistentBufferName(uint32_t id);
    std::shared_ptr<World> world(const FrameworkContext *input = nullptr);
    std::shared_ptr<World> inputWorld();
    std::shared_ptr<Chunks> sectionInput() const;

    void close();

  private:
    Renderer(GLFWwindow *window);
    std::shared_ptr<Buffers> bufferStore();

    std::shared_ptr<Framework> framework_;
    std::shared_ptr<Textures> textures_;
    std::shared_ptr<Framebuffers> framebuffers_;
    std::shared_ptr<Buffers> buffers_;
    std::shared_ptr<World> world_;
    std::atomic<std::shared_ptr<Chunks>> sectionInput_;
    std::atomic_bool tessellationSupported_{false};
};
