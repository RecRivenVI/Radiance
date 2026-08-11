#pragma once

#include "common/shared.hpp"
#include "common/singleton.hpp"
#include "core/all_extern.hpp"
#include "core/vulkan/all_core_vulkan.hpp"
#include <filesystem>
#include <nlohmann/json.hpp>

#include "core/render/modules/world/world_module.hpp"

class Framework;
class FrameworkContext;
class WorldPipeline;
struct WorldModuleContext;

struct PostRenderModuleContext;

class PostRenderModule : public WorldModule, public SharedObject<PostRenderModule> {
    friend PostRenderModuleContext;

  public:
    constexpr static std::string_view NAME = "render_pipeline.module.post_render.name";
    constexpr static uint32_t inputImageNum = 5;
    constexpr static uint32_t outputImageNum = 1;

    PostRenderModule();

    void init(std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline);

    bool setOrCreateInputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                std::vector<VkFormat> &formats,
                                uint32_t frameIndex) override;
    bool setOrCreateOutputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                 std::vector<VkFormat> &formats,
                                 uint32_t frameIndex) override;

    void setAttributes(int attributeCount, std::vector<std::string> &attributeKVs) override;

    void build() override;
    void preClose() override {}

    std::vector<std::shared_ptr<WorldModuleContext>> &contexts() override;

    void
    bindTexture(std::shared_ptr<vk::Sampler> sampler, std::shared_ptr<vk::DeviceLocalImage> image, int index) override;


  private:
    void initDescriptorTables();
    void initImages();
    void initBuffers();
    void initRenderPass();
    void initFrameBuffers();
    void initPipeline(const std::filesystem::path &builtInShaders);

  private:
    // input
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> ldrImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> firstHitDepthImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> hdrImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> motionVectorImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> normalRoughnessImages_;

    // post render
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> worldPostDepthImages_;
    std::vector<std::shared_ptr<vk::Sampler>> postPassColorSamplers_;
    std::vector<std::shared_ptr<vk::Sampler>> postPassDepthSamplers_;

    std::vector<std::shared_ptr<vk::Sampler>> samplers_;

    std::vector<std::shared_ptr<vk::DescriptorTable>> descriptorTables_;

    std::shared_ptr<vk::Shader> worldPostColorToDepthVertShader_;
    std::shared_ptr<vk::Shader> worldPostColorToDepthFragShader_;
    std::shared_ptr<vk::RenderPass> worldPostColorToDepthRenderPass_;
    std::vector<std::shared_ptr<vk::Framebuffer>> worldPostColorToDepthFramebuffers_;
    std::shared_ptr<vk::GraphicsPipeline> worldPostColorToDepthPipeline_;

    // output
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> postRenderedImages_;
    std::vector<uint8_t> postRenderedInitialized_;

    std::vector<std::shared_ptr<WorldModuleContext>> contexts_;

    uint32_t width_, height_;
};

struct PostRenderModuleContext : public WorldModuleContext, SharedObject<PostRenderModuleContext> {
    std::weak_ptr<PostRenderModule> postRenderModule;

    // input
    std::shared_ptr<vk::DeviceLocalImage> ldrImage;
    std::shared_ptr<vk::DeviceLocalImage> firstHitDepthImage;
    std::shared_ptr<vk::DeviceLocalImage> hdrImage;
    std::shared_ptr<vk::DeviceLocalImage> motionVectorImage;
    std::shared_ptr<vk::DeviceLocalImage> normalRoughnessImage;

    // post render
    std::shared_ptr<vk::DeviceLocalImage> worldPostDepthImage;
    std::shared_ptr<vk::DescriptorTable> descriptorTable;
    std::shared_ptr<vk::Framebuffer> worldPostColorToDepthFramebuffer;

    // output
    std::shared_ptr<vk::DeviceLocalImage> postRenderedImage;

    PostRenderModuleContext(std::shared_ptr<FrameworkContext> frameworkContext,
                            std::shared_ptr<WorldPipelineContext> worldPipelineContext,
                            std::shared_ptr<PostRenderModule> postRenderModule);

    void render() override;
};
