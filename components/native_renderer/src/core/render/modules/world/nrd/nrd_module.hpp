#pragma once

#include "core/render/modules/world/nrd/nrd_wrapper.hpp"
#include "core/render/modules/world/world_module.hpp"
#include "core/render/renderer.hpp"
#include "core/render/view_frame.hpp"
#include <array>
#include <map>
#include <memory>
#include <vector>

struct NrdModuleContext;

class NrdModule : public WorldModule, public SharedObject<NrdModule> {
    friend class NrdModuleContext;

  public:
    static constexpr auto NAME = "render_pipeline.module.nrd.name";
    static constexpr uint32_t inputImageNum = 19;
    static constexpr uint32_t outputImageNum = 1;

    NrdModule();

    ~NrdModule();

    void init(std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline);

    bool setOrCreateInputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                std::vector<VkFormat> &formats,
                                uint32_t frameIndex) override;

    bool setOrCreateOutputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                 std::vector<VkFormat> &formats,
                                 uint32_t frameIndex) override;

    void build() override;

    void setAttributes(int attributeCount, std::vector<std::string> &attributeKVs) override;

    std::vector<std::shared_ptr<WorldModuleContext>> &contexts() override;

    void
    bindTexture(std::shared_ptr<vk::Sampler> sampler, std::shared_ptr<vk::DeviceLocalImage> image, int index) override;

    void onResourceReload() override;
    void releaseWorldScene() override;

    void preClose() override;


  private:
    static nrd::ReblurSettings makeDefaultReblurSettings();
    void updateReblurSettings();

    void initDescriptorTables();
    void initImages();
    void initPipeline();
    void ensureTransmissionSlot(uint32_t slot);

  private:
    // NRD Settings
    nrd::ReblurSettings reblurSettings_ = {};

    // Input
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> diffuseIndirectRadianceImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> specularIndirectRadianceImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> directRadianceImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> diffuseAlbedoMetallicImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> specularAlbedoImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> normalRoughnessImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> motionVectorImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> linearDepthImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> clearRadianceImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> baseEmissionImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> priorityCompositeImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> specularHitDepthImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> refractionRadianceImages_;

    std::array<std::vector<std::shared_ptr<vk::DeviceLocalImage>>, 6> opticalGuideImages_;
    struct TransmissionSlot {
        std::array<std::shared_ptr<vk::DeviceLocalImage>, 5> inputs;
        std::shared_ptr<vk::DeviceLocalBuffer> activity;
        std::shared_ptr<vk::HostVisibleBuffer> activityReadback;
        uint64_t countedSerial = 0;
        uint64_t observedSerial = 0;
        std::shared_ptr<vk::DeviceLocalImage> output;
        std::shared_ptr<vk::DescriptorTable> prepare;
        std::shared_ptr<std::array<std::shared_ptr<vk::DeviceLocalImage>, size_t(nrd::ResourceType::MAX_NUM)>> pool;
    };
    std::vector<TransmissionSlot> transmission_;
    std::unique_ptr<mcvr::nrd_activity::Gate> activityGate_;

    // NRD
    // prepare
    std::shared_ptr<vk::ComputePipeline> preparePipeline_;
    std::vector<std::shared_ptr<vk::DescriptorTable>> prepareDescriptorTables_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> nrdDiffuseRadianceImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> nrdSpecularRadianceImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> nrdMotionVectorImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> nrdNormalRoughnessImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> nrdLinearDepthImages_;

    // denoise
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> denoisedDiffuseRadianceImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> denoisedSpecularRadianceImages_;

    // composition
    std::shared_ptr<vk::ComputePipeline> composePipeline_;
    std::vector<std::shared_ptr<vk::DescriptorTable>> composeDescriptorTables_;


    // output
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> denoisedRadianceImages_;

    struct ViewHistory {
        std::shared_ptr<NrdWrapper> wrapper_;
        std::shared_ptr<NrdWrapper> transmissionWrapper_;
        uint32_t nrdFrameIndex_ = 0;
        uint32_t transmissionFrameIndex_ = 0;
        std::shared_ptr<vk::HostVisibleBuffer> transmissionActivity;
        glm::dvec3 reconstructionOrigin{0};
        mcvr::view::CameraHistory camera;

        uint32_t frameAt(const glm::dvec3 &position) const;
    };
    std::vector<ViewHistory> histories_;
    uint32_t width_, height_;


    std::vector<std::shared_ptr<std::array<std::shared_ptr<vk::DeviceLocalImage>, size_t(nrd::ResourceType::MAX_NUM)>>>
        userTexturePools_;

    std::vector<std::shared_ptr<WorldModuleContext>> contexts_;
};

struct NrdModuleContext : public WorldModuleContext, public SharedObject<NrdModuleContext> {
  public:
    NrdModuleContext(std::shared_ptr<FrameworkContext> frameworkContext,
                     std::shared_ptr<WorldPipelineContext> worldPipelineContext,
                     std::shared_ptr<NrdModule> nrdModule);

    void render() override;

  private:
    std::weak_ptr<NrdModule> nrdModule;

    // Input
    std::shared_ptr<vk::DeviceLocalImage> diffuseIndirectRadianceImage;
    std::shared_ptr<vk::DeviceLocalImage> specularIndirectRadianceImage;
    std::shared_ptr<vk::DeviceLocalImage> directRadianceImage;
    std::shared_ptr<vk::DeviceLocalImage> diffuseAlbedoMetallicImage;
    std::shared_ptr<vk::DeviceLocalImage> specularAlbedoImage;
    std::shared_ptr<vk::DeviceLocalImage> normalRoughnessImage;
    std::shared_ptr<vk::DeviceLocalImage> motionVectorImage;
    std::shared_ptr<vk::DeviceLocalImage> linearDepthImage;
    std::shared_ptr<vk::DeviceLocalImage> clearRadianceImage;
    std::shared_ptr<vk::DeviceLocalImage> baseEmissionImage;
    std::shared_ptr<vk::DeviceLocalImage> priorityCompositeImage;
    std::shared_ptr<vk::DeviceLocalImage> specularHitDepthImage;
    std::shared_ptr<vk::DeviceLocalImage> refractionRadianceImage;

    // NRD
    std::shared_ptr<vk::DeviceLocalImage> nrdDiffuseRadianceImage;
    std::shared_ptr<vk::DeviceLocalImage> nrdSpecularRadianceImage;
    std::shared_ptr<vk::DeviceLocalImage> nrdMotionVectorImage;
    std::shared_ptr<vk::DeviceLocalImage> nrdNormalRoughnessImage;
    std::shared_ptr<vk::DeviceLocalImage> nrdLinearDepthImage;

    std::shared_ptr<vk::DeviceLocalImage> denoisedDiffuseRadianceImage;
    std::shared_ptr<vk::DeviceLocalImage> denoisedSpecularRadianceImage;

    std::shared_ptr<vk::DescriptorTable> prepareDescriptorTable;
    std::shared_ptr<vk::DescriptorTable> composeDescriptorTable;

    std::shared_ptr<std::array<std::shared_ptr<vk::DeviceLocalImage>, size_t(nrd::ResourceType::MAX_NUM)>>
        userTexturePool;

    // output
    std::shared_ptr<vk::DeviceLocalImage> denoisedRadianceImage;
};
