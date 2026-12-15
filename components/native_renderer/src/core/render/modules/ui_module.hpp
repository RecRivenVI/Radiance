#pragma once

#include "common/shared.hpp"
#include "common/singleton.hpp"
#include "core/all_extern.hpp"
#include "core/vulkan/all_core_vulkan.hpp"
#include "core/render/framebuffers.hpp"
#include "core/render/effect_plan.hpp"

#include <array>
#include <map>
#include <mutex>
#include <unordered_map>
#include <optional>
#include <tuple>

class Framework;
class FrameworkContext;
struct WorldPipelineContext;

struct GraphicsPipelineShaderInfo {
    std::string vertexShaderFile;
    std::string fragmentShaderFile;
    VkPrimitiveTopology topology;
};

struct GraphicsPipelineShaders {
    std::shared_ptr<vk::Shader> vertexShader;
    std::shared_ptr<vk::Shader> tessellationControlShader;
    std::shared_ptr<vk::Shader> tessellationEvaluationShader;
    std::shared_ptr<vk::Shader> fragmentShader;
};

struct OverlayDynamicDrawShaderInfo {
    std::string key;
    uint32_t vertexFormatType;
    uint32_t drawMode;
    uint32_t uniformSize;
    std::string vertexShaderPath;
    std::string tessellationControlShaderPath;
    std::string tessellationEvaluationShaderPath;
    std::string fragmentShaderPath;
    uint32_t patchControlPoints = 0;
    std::unordered_map<std::string, std::string> definitions;
    VkPrimitiveTopology topology;
    GraphicsPipelineShaders shaders;
    vk::VertexLayoutInfo vertexLayout;
    bool customVertexLayout = false;
    std::shared_ptr<vk::DynamicGraphicsPipeline> pipeline, mrtPipeline;
    std::shared_ptr<vk::Shader> mrtFragmentShader;
};

struct OverlayTextureBinding {
    enum class FrameAlias : uint8_t { None, MainColor, MainDepth };

    std::shared_ptr<vk::Sampler> sampler;
    std::shared_ptr<vk::DeviceLocalImage> image;
    FrameAlias frameAlias = FrameAlias::None;
};

struct CustomVertexBufferBinding {
    uint32_t binding;
    VkDeviceSize offset;
    std::shared_ptr<vk::DeviceLocalBuffer> buffer;
};


enum OverlayMode {
    NONE,
    DRAW,
    FRAMEBUFFER_DRAW,
    POST,
};

class UIModuleContext;

struct EffectScratchImage {
    std::shared_ptr<vk::DeviceLocalImage> image;
    std::shared_ptr<vk::Framebuffer> framebuffer;
};

class UIModule : public SharedObject<UIModule> {
    friend UIModuleContext;

  public:
    UIModule();
    ~UIModule();
    uint64_t effectGeneration;
    void init(std::shared_ptr<Framework> framework);
    void resize(std::shared_ptr<Framework> framework);
    std::vector<std::shared_ptr<UIModuleContext>> &contexts();
    const auto &producerViewport() const {
        return producerViewport_;
    }
    const auto &producerStencil() const {
        return producerStencil_;
    }
    std::optional<VkExtent2D> defaultFramebufferExtent() const;
    std::vector<std::shared_ptr<vk::DescriptorTable>> &overlayDescriptorTables();
    const std::vector<OverlayDynamicDrawShaderInfo> &overlayDynamicDrawShaders() const;
    uint32_t registerOverlayDrawShader(const std::string &key,
                                       uint32_t vertexFormatType,
                                       uint32_t drawMode,
                                       uint32_t uniformSize,
                                       const std::string &vertexShaderPath,
                                       const std::string &fragmentShaderPath,
                                       const std::string &tessellationControlShaderPath,
                                       const std::string &tessellationEvaluationShaderPath,
                                       uint32_t patchControlPoints,
                                       const std::optional<vk::VertexLayoutInfo> &customVertexLayout,
                                       const std::unordered_map<std::string, std::string> &definitions);
    const OverlayDynamicDrawShaderInfo &overlayDrawShaderInfo(uint32_t shaderId) const;
    std::shared_ptr<vk::DynamicGraphicsPipeline> overlayDrawPipeline(uint32_t shaderId, bool mrt);

    // Temporary performance diagnostics: resource generation counters after rebuilds.
    std::string resourceDiagnostics() const;

    void bindTexture(std::shared_ptr<vk::Sampler> sampler, std::shared_ptr<vk::DeviceLocalImage> image, int index);
    void bindFrameAlias(int index, bool depth, std::shared_ptr<vk::Sampler> sampler);
    void unbindTexture(int index);
    void prepareOverlayDescriptorTable(uint32_t frameIndex);
    bool defaultStencilAvailable() const;
    void refreshOverlayDescriptorTable(uint32_t frameIndex);

  private:
    std::shared_ptr<vk::DescriptorTable> createOverlayDescriptorTable();
    void bindOverlayDescriptorTableResources(std::shared_ptr<vk::DescriptorTable> descriptorTable, uint32_t frameIndex);
    void initOverlayDescriptorTablesAndFrameSamplers();

    void initOverlayDrawImages();
    void initMainAliasImages();
    void initMainDepthPass();
    void initOverlayDrawRenderPass();
    std::shared_ptr<vk::DynamicGraphicsPipeline> buildOverlayDrawPipeline(OverlayDynamicDrawShaderInfo &, bool mrt);
    void initOverlayDrawFrameBuffers();

    void initSpiderLargeBlurImages();

    void initOverlayPostImages();
    void initSpiderBlurImages();
    void initOverlayPostRenderPass();
    void initOverlayPostFrameBuffers();
    void initSpiderBlurFrameBuffers();
    void initOverlayPostPipelineTypes();
    void initOverlayPostPipelines();

  private:
    std::weak_ptr<Framework> framework_;
    std::vector<std::shared_ptr<vk::DescriptorTable>> overlayDescriptorTables_;

    std::vector<std::shared_ptr<vk::DeviceLocalImage>> overlayDrawColorImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> overlayDrawDepthStencilImages_;
    std::vector<uint32_t> overlayDrawDepthStencilViewIndices_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> mainColorAliasImages_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> mainDepthAliasImages_;
    std::shared_ptr<vk::RenderPass> overlayDrawRenderPass_, overlayMrtRenderPass_;
    std::vector<std::shared_ptr<vk::Framebuffer>> overlayDrawFramebuffers_;
    std::unordered_map<std::string, uint32_t> overlayDynamicDrawShaderIds_;
    std::vector<OverlayDynamicDrawShaderInfo> overlayDynamicDrawShaders_;
    std::unordered_map<int, OverlayTextureBinding> overlayTextureBindings_;
    std::vector<bool> overlayDescriptorTableDirty_;
    mutable std::recursive_mutex overlayDescriptorMutex_;
    bool defaultStencilAvailable_ = false;
    std::shared_ptr<vk::RenderPass> mainDepthRenderPass_;
    std::vector<std::shared_ptr<vk::Framebuffer>> mainDepthFramebuffers_;
    std::vector<std::shared_ptr<vk::DescriptorTable>> mainDepthDescriptorTables_;
    std::vector<std::shared_ptr<vk::Sampler>> mainDepthSourceSamplers_;
    std::shared_ptr<vk::DynamicGraphicsPipeline> mainDepthPipeline_;
    std::map<std::string, std::shared_ptr<vk::RenderPass>> framebufferRenderPasses_;
    std::map<std::pair<uint32_t, std::string>, std::shared_ptr<vk::DynamicGraphicsPipeline>> framebufferPipelines_;
    std::map<std::string, std::shared_ptr<vk::DynamicGraphicsPipeline>> framebufferClearPipelines_;
    std::map<std::string, std::shared_ptr<vk::DynamicGraphicsPipeline>> framebufferBlitPipelines_;

    std::vector<std::shared_ptr<vk::DeviceLocalImage>> spiderLargeBlurImages_;
    std::vector<std::shared_ptr<vk::Sampler>> spiderLargeBlurSamplers_;

    std::vector<std::shared_ptr<vk::DeviceLocalImage>> overlayPostColorImages_;
    std::vector<std::shared_ptr<vk::Sampler>> overlayDrawColorImageSamplers_;
    std::vector<std::shared_ptr<vk::Sampler>> overlayPostColorImageSamplers_;
    std::vector<std::shared_ptr<vk::DeviceLocalImage>> spiderSmallBlurImages_;
    std::vector<std::shared_ptr<vk::Sampler>> spiderSmallBlurSamplers_;
    std::shared_ptr<vk::RenderPass> overlayPostRenderPass_, overlayPostUnormRenderPass_;
    std::vector<std::shared_ptr<vk::Framebuffer>> overlayPostFramebuffers_;
    std::vector<std::shared_ptr<vk::Framebuffer>> spiderLargeBlurFramebuffers_;
    std::vector<std::shared_ptr<vk::Framebuffer>> spiderSmallBlurFramebuffers_;
    std::map<OverlayPostPipelineType, GraphicsPipelineShaderInfo> overlayPostPipelineInfos_;
    std::map<OverlayPostPipelineType, GraphicsPipelineShaders> overlayPostPipelineShaders_;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t, VkFormat>, std::shared_ptr<vk::GraphicsPipeline>>
        effectPipelines_;
    std::shared_ptr<vk::Sampler> effectNearestSampler_;

    std::vector<std::shared_ptr<UIModuleContext>> contexts_;
    std::weak_ptr<UIModuleContext> lastActiveContext_;
    std::array<int, 4> producerViewport_{};
    std::array<int, 14> producerStencil_{};
};

struct UIModuleContext : public SharedObject<UIModuleContext> {
    std::vector<EffectScratchImage> effectScratch;
    std::vector<std::shared_ptr<vk::DescriptorTable>> effectDescriptors;
    size_t effectDescriptorCursor = 0;
    std::weak_ptr<FrameworkContext> frameworkContext;
    std::weak_ptr<UIModule> uiModule;

    bool overlayScissorEnabled;
    VkRect2D overlayScissor;
    std::array<int, 4> overlayScissorGl{};
    VkViewport overlayViewport;
    std::array<int, 4> overlayViewportGl{};

    VkBool32 overlayBlendEnabled;
    VkColorBlendEquationEXT overlayColorBlendEquation;
    VkColorComponentFlags overlayColorWriteMask;
    bool overlayColorLogicOpEnable;
    VkLogicOp overlayColorLogicOp;
    std::array<float, 4> overlayBlendConstants;

    bool overlayDepthTestEnable;
    bool overlayDepthWriteEnable;
    VkCompareOp overlayDepthCompareOp;
    bool overlayStencilTestEnable;
    std::array<VkStencilOp, 2> overlayFailOp; // for front and back face
    std::array<VkStencilOp, 2> overlayPassOp;
    std::array<VkStencilOp, 2> overlayDepthFailOp;
    std::array<VkCompareOp, 2> overlayCompareOp;
    std::array<uint32_t, 2> overlayReference;
    std::array<uint32_t, 2> overlayCompareMask;
    std::array<uint32_t, 2> overlayWriteMask;

    VkCullModeFlags overlayCullMode;
    VkFrontFace overlayFrontFace;
    VkPolygonMode overlayPolygonMode;
    bool overlayDepthBiasEnable;
    std::array<float, 3> overlayDepthBiasConstantFactor; // for 3 types of polygon mode
    std::array<float, 3> overlayDepthBiasClamp;
    std::array<float, 3> overlayDepthBiasSlopeFactor;
    float overlayLineWidth;

    std::array<float, 4> overlayClearColors;
    float overlayClearDepth;
    uint32_t overlayClearStencil;

    OverlayMode overlayMode = NONE;
    Framebuffers::Snapshot activeFramebuffer;
    std::shared_ptr<vk::Framebuffer> activeFramebufferHandle;
    std::string activeFramebufferPassKey;

    std::shared_ptr<vk::DescriptorTable> overlayDescriptorTable;
    std::shared_ptr<vk::DeviceLocalImage> overlayDrawColorImage;
    std::shared_ptr<vk::DeviceLocalImage> overlayDrawDepthStencilImage;
    uint32_t overlayDrawDepthStencilViewIndex = 0;
    std::shared_ptr<vk::DeviceLocalImage> mainColorAliasImage;
    std::shared_ptr<vk::DeviceLocalImage> mainDepthAliasImage;
    std::shared_ptr<vk::Framebuffer> mainDepthFramebuffer;
    std::shared_ptr<vk::DescriptorTable> mainDepthDescriptorTable;
    std::shared_ptr<vk::Framebuffer> overlayDrawFramebuffer;
    std::shared_ptr<vk::DeviceLocalImage> hudlessColorImage;
    std::shared_ptr<vk::Framebuffer> overlayMrtFramebuffer;
    void ensureHudlessTarget();
    std::shared_ptr<vk::DynamicGraphicsPipeline> prepareRasterDraw(uint32_t shaderId, uint32_t uniformOffset);
    std::shared_ptr<vk::DeviceLocalImage> overlayPostColorImage;
    std::shared_ptr<vk::DeviceLocalImage> spiderSmallBlurImage;
    std::shared_ptr<vk::Sampler> overlayDrawColorImageSampler;
    std::shared_ptr<vk::Framebuffer> overlayPostFramebuffer;
    std::shared_ptr<vk::Framebuffer> spiderLargeBlurFramebuffer;
    std::shared_ptr<vk::Framebuffer> spiderSmallBlurFramebuffer;
    std::shared_ptr<vk::DeviceLocalImage> spiderLargeBlurImage;


    UIModuleContext(std::shared_ptr<FrameworkContext> context, std::shared_ptr<UIModule> uiModule);

    bool deferIdleStateWrite() const;
    void syncToCommandBuffer();
    void writeMainDepth(std::shared_ptr<WorldPipelineContext> worldContext);
    void captureMainAliases();
    Framebuffers::Snapshot framebufferSnapshot(uint32_t target) const;
    bool switchFramebufferDraw();
    void endFramebufferDraw();
    VkExtent2D drawExtent() const;
    std::array<int, 14> stencilState() const;
    void publishQueryState() const;
    uint32_t drawAttachmentCount() const;
    void syncColorAttachments();
    void clearMaskedFramebuffer(bool color, bool depth, bool stencil);
    std::shared_ptr<vk::DynamicGraphicsPipeline> framebufferPipeline(uint32_t shaderId);
    void blitFramebuffer(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1, int mask, int filter);
    void blitAttachment(const Framebuffers::ResolvedAttachment &source,
                        const Framebuffers::ResolvedAttachment &destination,
                        int sx0,
                        int sy0,
                        int sx1,
                        int sy1,
                        int dx0,
                        int dy0,
                        int dx1,
                        int dy1,
                        bool depth,
                        int filter);
    void syncFromContext(std::shared_ptr<UIModuleContext> other);
    void copyPersistentStateFrom(const UIModuleContext &other);

    void setOverlayScissorEnabled(bool enabled);
    void setOverlayScissor(int x, int y, int width, int height);
    void setOverlayViewport(int x, int y, int width, int height);

    void setOverlayBlendEnable(bool enable);
    void setOverlayColorBlendConstants(float const1, float const2, float const3, float const4);
    void setOverlayColorLogicOpEnable(bool enable);
    void setOverlayBlendFuncSeparate(int srcColorBlendFactor,
                                     int srcAlphaBlendFactor,
                                     int dstColorBlendFactor,
                                     int dstAlphaBlendFactor);
    void setOverlayBlendOpSeparate(int colorBlendOp, int alphaBlendOp);
    void setOverlayColorWriteMask(int colorWriteMask);
    void setOverlayColorLogicOp(int colorLogicOp);

    void setOverlayDepthTestEnable(bool enable);
    void setOverlayDepthWriteEnable(bool enable);
    void setOverlayStencilTestEnable(bool enable);
    void setOverlayDepthCompareOp(int depthCompareOp);
    void setOverlayStencilFrontFunc(int compareOp, int reference, int compareMask);
    void setOverlayStencilBackFunc(int compareOp, int reference, int compareMask);
    void setOverlayStencilFrontOp(int failOp, int depthFailOp, int passOp);
    void setOverlayStencilBackOp(int failOp, int depthFailOp, int passOp);
    void setOverlayStencilFrontWriteMask(int writeMask);
    void setOverlayStencilBackWriteMask(int writeMask);

    void setOverlayLineWidth(float lineWidth);
    void setOverlayPolygonMode(int polygonMode);
    void setOverlayCullMode(int cullMode);
    void setOverlayFrontFace(int frontFace);
    void setOverlayDepthBiasEnable(int polygonMode, bool enable);
    void setOverlayDepthBias(float depthBiasSlopeFactor, float depthBiasConstantFactor);

    void setOverlayClearColor(float red, float green, float blue, float alpha);
    void setOverlayClearDepth(double depth);
    void setOverlayClearStencil(int stencil);

    void switchOverlayDraw();
    void switchOverlayPost();

    void clearOverlayEntireColorAttachment();
    void clearOverlayEntireDepthStencilAttachment(int aspectMask);

    void drawIndexed(std::shared_ptr<vk::DeviceLocalBuffer> vertexBuffer,
                     std::shared_ptr<vk::DeviceLocalBuffer> indexBuffer,
                     std::shared_ptr<vk::DeviceLocalBuffer> patchIndexBuffer,
                     uint32_t shaderId,
                     uint32_t uniformOffset,
                     uint32_t indexCount,
                     uint32_t patchIndexCount,
                     VkIndexType indexType);
    void drawCustomVertexArray(const std::vector<CustomVertexBufferBinding> &vertexBuffers,
                               std::shared_ptr<vk::DeviceLocalBuffer> indexBuffer,
                               std::shared_ptr<vk::DeviceLocalBuffer> indirectBuffer,
                               uint32_t shaderId,
                               uint32_t uniformOffset,
                               uint32_t indexCount,
                               uint32_t instanceCount,
                               VkIndexType indexType,
                               VkDeviceSize indirectOffset,
                               uint32_t indirectDrawCount,
                               uint32_t indirectStride);

    void executeEffects(const mcvr::effects::Plan &plan);
    void refreshOverlayDescriptorTable();

    void begin(std::shared_ptr<UIModuleContext> lastContext, bool overlayOnly = false);
    void bindOverlayForFrame();
    void end();
};
