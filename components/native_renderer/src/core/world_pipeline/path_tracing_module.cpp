#include "core/world_pipeline/path_tracing_module.hpp"

#include "core/diagnostics/frame_profile.hpp"
#include "core/diagnostics/scene_replay.hpp"
#include "core/diagnostics/sharc_audit.hpp"
#include "core/failure_state.hpp"
#include "core/logging.hpp"
#include "core/world_pipeline/scene_service.hpp"
#include "core/render/buffers.hpp"
#include "core/render/chunks.hpp"
#include "core/render/geometry_policy.hpp"
#include "core/render/modules/world/nrd/nrd_module.hpp"
#include "core/render/modules/world/svgf/blue_noise.hpp"
#include "core/render/path_tracing_scene.hpp"
#include "core/world_pipeline/named_scene_adapter.hpp"
#include "core/render/pipeline.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/render/scene_release_policy.hpp"
#include "core/render/scene_scope.hpp"
#include "core/render/world.hpp"
#include "core/util/parallel.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <variant>

namespace mcvr::world {

namespace {

    struct BuiltInShaderCacheState : public WorldModuleRebuildState {
        std::shared_ptr<BuiltInShaderCache> cache;
    };

    std::unordered_map<std::string, std::string> buildBaseExtraDefines(uint32_t sharcAudit) {
        std::unordered_map<std::string, std::string> defs;
        defs["MCVR_WORLD_TWO_SIDED"] = mcvr::geometry::twoSided() ? "1" : "0";
        defs["MCVR_GEOMETRY_BACKFACES"] = mcvr::geometry::backfaceView() ? "1" : "0";
        defs["MCVR_SHARC_AUDIT"] = sharcAudit ? "1" : "0";
        return defs;
    }

    std::vector<ShaderPack::ShaderCreateInfo>
    collectWorldStageShaderRequests(const ShaderPack &shaderPack,
                                    const std::unordered_map<std::string, std::string> &extraDefines) {
        std::vector<ShaderPack::ShaderCreateInfo> requests;
        const uint32_t execSet = shaderPack.executionSet(5u);
        const auto &packCfg = shaderPack.shaderPack();
        const bool hasSharc = shaderPack.hasSharcRuntime() && packCfg.sharc.has_value();

        for (const auto &pass : packCfg.passes) {
            if (pass.stage != ShaderPackLoader::Stage::RayTracing) { continue; }
            auto mergeDefs = [&](const std::unordered_map<std::string, std::string> &local) {
                auto merged = local;
                for (const auto &[k, v] : extraDefines) { merged[k] = v; }
                return merged;
            };

            if (pass.type == ShaderPackLoader::PassConfig::Type::FullScreen) {
                auto defs = mergeDefs(pass.fullScreen.definitions);
                const auto texIt = std::find_if(packCfg.textures.begin(), packCfg.textures.end(),
                                                [&](const auto &tex) { return tex.name == pass.fullScreen.target; });
                const bool isCubeTarget =
                    texIt != packCfg.textures.end() && texIt->dimension == ShaderPackLoader::TextureDimension::Cube;
                if (isCubeTarget || pass.fullScreen.face.has_value()) {
                    defs["FACE"] = std::to_string(pass.fullScreen.face.value_or(0u));
                }
                requests.push_back({
                    .path = pass.fullScreen.fragmentShaderPath,
                    .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
                    .definitions = std::move(defs),
                    .executionStage = ShaderPackLoader::Stage::RayTracing,
                    .executionSet = execSet,
                });
            } else if (pass.type == ShaderPackLoader::PassConfig::Type::Compute) {
                requests.push_back({
                    .path = pass.compute.computeShaderPath,
                    .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                    .definitions = mergeDefs(pass.compute.definitions),
                    .executionStage = ShaderPackLoader::Stage::RayTracing,
                    .executionSet = execSet,
                });
            } else if (pass.type == ShaderPackLoader::PassConfig::Type::RayTracing) {
                const auto baseDefs = mergeDefs(pass.rayTracing.definitions);
                const bool querySharc = hasSharc && pass.rayTracing.querySharc;
                const bool isSharcUpdate = hasSharc && packCfg.sharc->updatePassName == pass.rayTracing.name;
                auto hitDefs = baseDefs;
                hitDefs["RADIANCE_SHARC_HIT_QUERY"] = querySharc ? "1" : "0";
                for (const auto &miss : pass.rayTracing.missShaders) {
                    requests.push_back({
                        .path = miss.shaderPath,
                        .stage = VK_SHADER_STAGE_MISS_BIT_KHR,
                        .definitions = baseDefs,
                        .executionStage = ShaderPackLoader::Stage::RayTracing,
                        .executionSet = execSet,
                    });
                }
                for (const auto &group : pass.rayTracing.hitGroups) {
                    auto groupDefs = hitDefs;
                    for (const auto &[k, v] : group.definitions) { groupDefs[k] = v; }
                    if (group.closestHit) {
                        requests.push_back({.path = *group.closestHit,
                                            .stage = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                                            .definitions = groupDefs,
                                            .executionStage = ShaderPackLoader::Stage::RayTracing,
                                            .executionSet = execSet});
                    }
                    if (group.anyHit) {
                        requests.push_back({.path = *group.anyHit,
                                            .stage = VK_SHADER_STAGE_ANY_HIT_BIT_KHR,
                                            .definitions = groupDefs,
                                            .executionStage = ShaderPackLoader::Stage::RayTracing,
                                            .executionSet = execSet});
                    }
                    if (group.intersection) {
                        requests.push_back({.path = *group.intersection,
                                            .stage = VK_SHADER_STAGE_INTERSECTION_BIT_KHR,
                                            .definitions = groupDefs,
                                            .executionStage = ShaderPackLoader::Stage::RayTracing,
                                            .executionSet = execSet});
                    }
                }
                auto queryRgenDefs = baseDefs;
                if (querySharc) {
                    queryRgenDefs["USE_SHARC"] = "1";
                    queryRgenDefs["SHARC_QUERY"] = "1";
                }
                requests.push_back({
                    .path = pass.rayTracing.rayGenShaderPath,
                    .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                    .definitions = std::move(queryRgenDefs),
                    .executionStage = ShaderPackLoader::Stage::RayTracing,
                    .executionSet = execSet,
                });
                if (isSharcUpdate) {
                    auto updateRgenDefs = baseDefs;
                    updateRgenDefs["USE_SHARC"] = "1";
                    updateRgenDefs["SHARC_UPDATE"] = "1";
                    requests.push_back({
                        .path = pass.rayTracing.rayGenShaderPath,
                        .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                        .definitions = std::move(updateRgenDefs),
                        .executionStage = ShaderPackLoader::Stage::RayTracing,
                        .executionSet = execSet,
                    });
                }
            }
        }

        if (hasSharc) {
            auto sharcDefs = extraDefines;
            sharcDefs["USE_SHARC"] = "1";
            sharcDefs["SHARC_UPDATE"] = "1";
            requests.push_back({
                .path = packCfg.sharc->resolveCompShaderPath,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                .definitions = std::move(sharcDefs),
                .executionStage = ShaderPackLoader::Stage::RayTracing,
                .executionSet = execSet,
            });
        }
        return requests;
    }

} // namespace

// Adapter executing contract-validated external world algorithm packs over PublishedSceneSnapshot.
class PathTracingModule::ExternalAdapter {
  public:
    using PassVariant =
        std::variant<std::shared_ptr<FullScreenPass>, std::shared_ptr<RayTracingPass>, std::shared_ptr<ComputePass>>;

    void init(const std::shared_ptr<Framework> &framework, const std::shared_ptr<WorldPipeline> &worldPipeline) {
        framework_ = framework;
        worldPipeline_ = worldPipeline;
        worldPipeline->needsNamedTraversal = true;
        const uint32_t frameCount = framework->recordingContextCount();
        for (auto &vec : outputs_) { vec.resize(frameCount); }
        coverageNoise_ = std::make_shared<BlueNoise>(framework->device(), framework->vma());
        coverageNoisePending_ = true;
    }

    bool setOrCreateOutputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                 std::vector<VkFormat> &formats,
                                 uint32_t frameIndex) {
        if (images.size() != PathTracingModule::outputImageNum || formats.size() != PathTracingModule::outputImageNum) {
            return false;
        }
        uint32_t width = 0;
        uint32_t height = 0;
        bool foundSize = false;
        for (const auto &image : images) {
            if (image == nullptr) { continue; }
            if (!foundSize) {
                width = image->width();
                height = image->height();
                foundSize = true;
            } else if (image->width() != width || image->height() != height) {
                return false;
            }
        }
        if (!foundSize) { return false; }

        auto framework = framework_.lock();
        for (uint32_t i = 0; i < images.size(); ++i) {
            if (images[i] == nullptr) {
                images[i] = vk::DeviceLocalImage::create(
                    framework->device(), framework->vma(), false, width, height, 1, formats[i],
                    VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                        VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            }
            outputs_[i][frameIndex] = images[i];
        }
        return true;
    }

    void build(const ShaderPack::BuildConfig &config) {
        auto framework = framework_.lock();
        const auto device = framework->device();
        const auto vma = framework->vma();
        const uint32_t frameCount = framework->recordingContextCount();

        namedScene_.clear();
        namedScene_.palette = hitgroups::Palette{};
        shaderPack_ = std::make_shared<ShaderPack>(framework);
        std::string error;
        if (!shaderPack_->initialize(config, error, false)) {
            throw std::runtime_error("External algorithm pack init failed: " + error);
        }
        if (!ShaderPackLoader::validateAlgorithmContract(shaderPack_->shaderPack(), error)) {
            throw std::runtime_error("External algorithm pack contract rejected: " + error);
        }

        shaderPack_->copyStageExecutionState(ShaderPackLoader::Stage::RayTracing, executionVariableConfigs_,
                                             globalVariables_);
        hasSharcRuntime_ = shaderPack_->hasSharcRuntime();
        isSharcEnabled_ = config.shouldUseSharc && hasSharcRuntime_;

        fullScreenVertexShader_ =
            vk::Shader::create(device, (Renderer::folderPath / "shaders/full_screen_vert.spv").string());

        const auto textureBinding = WorldPipeline::sceneTextureBinding();
        const auto stageFlags = textureBinding.stageFlags;
        descriptorTables_.resize(frameCount);
        for (uint32_t f = 0; f < frameCount; ++f) {
            vk::DescriptorTableBuilder builder;
            builder.beginDescriptorLayoutSet()
                .beginDescriptorLayoutSetBinding()
                .defineDescriptorLayoutSetBinding(textureBinding)
                .endDescriptorLayoutSetBinding()
                .endDescriptorLayoutSet();

            auto &set1 = builder.beginDescriptorLayoutSet();
            auto &s1 = set1.beginDescriptorLayoutSetBinding();
            s1.defineDescriptorLayoutSetBinding(
                {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1,
                 VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT});
            for (uint32_t b = 1; b <= 16; ++b) {
                if (b == 11) {
                    s1.defineDescriptorLayoutSetBinding({b, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                                         VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
                                                             VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                                                             VK_SHADER_STAGE_COMPUTE_BIT});
                } else {
                    s1.defineDescriptorLayoutSetBinding({b, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stageFlags});
                }
            }
            s1.endDescriptorLayoutSetBinding();
            set1.endDescriptorLayoutSet();

            auto &set2 = builder.beginDescriptorLayoutSet();
            auto &s2 = set2.beginDescriptorLayoutSetBinding();
            for (uint32_t b : {0u, 1u, 2u}) {
                s2.defineDescriptorLayoutSetBinding({b, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, stageFlags});
            }
            s2.endDescriptorLayoutSetBinding();
            set2.endDescriptorLayoutSet();

            auto &set3 = builder.beginDescriptorLayoutSet();
            auto &s3 = set3.beginDescriptorLayoutSetBinding();
            for (uint32_t b = 0; b < PathTracingModule::outputImageNum; ++b) {
                s3.defineDescriptorLayoutSetBinding({b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
                                                     VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                                                         VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
                                                         VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                                                         VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT});
            }
            s3.endDescriptorLayoutSetBinding();
            set3.endDescriptorLayoutSet();

            auto &set4 = builder.beginDescriptorLayoutSet();
            auto &s4 = set4.beginDescriptorLayoutSetBinding();
            for (uint32_t b = 0; b < 5; ++b) {
                s4.defineDescriptorLayoutSetBinding({b, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                                     VK_SHADER_STAGE_RAYGEN_BIT_KHR |
                                                         VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
                                                         VK_SHADER_STAGE_COMPUTE_BIT});
            }
            s4.endDescriptorLayoutSetBinding();
            set4.endDescriptorLayoutSet();

            shaderPack_->defineRuntimeResourceDescriptorSet(builder, stageFlags, stageFlags, stageFlags);
            shaderPack_->defineExecutionDescriptorSet(builder, ShaderPackLoader::Stage::RayTracing,
                                                      stageFlags | VK_SHADER_STAGE_COMPUTE_BIT);

            auto table = builder.build(device);
            for (uint32_t i = 0; i < PathTracingModule::outputImageNum; ++i) {
                table->bindImage(outputs_[i][f], VK_IMAGE_LAYOUT_GENERAL, 3, i);
            }
            table->bindBuffer(coverageNoise_->sobolBuffer(), 1, 13);
            table->bindBuffer(coverageNoise_->scramblingBuffer(), 1, 14);
            descriptorTables_[f] = std::move(table);
        }

        shaderPack_->setRuntimeResourceExpressionVariables(expressionVariables());
        shaderPack_->ensureRuntimeResources(outputs_[0][0]->width(), outputs_[0][0]->height());
        for (uint32_t f = 0; f < frameCount; ++f) { shaderPack_->bindRuntimeResources(descriptorTables_[f], 5, f); }

        if (hasSharcRuntime_) {
            sharcConfigBuffers_.resize(frameCount);
            const VkBufferUsageFlags usage =
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
            sharcHashEntries_ = vk::DeviceLocalBuffer::create(
                vma, device, false, static_cast<size_t>(SharcStage::kCapacity) * sizeof(uint64_t), usage, 0,
                VMA_MEMORY_USAGE_GPU_ONLY);
            sharcLock_ = vk::DeviceLocalBuffer::create(vma, device, false,
                                                       static_cast<size_t>(SharcStage::kCapacity) * sizeof(uint32_t),
                                                       usage, 0, VMA_MEMORY_USAGE_GPU_ONLY);
            sharcAccum_ = vk::DeviceLocalBuffer::create(
                vma, device, false, static_cast<size_t>(SharcStage::kCapacity) * sizeof(uint32_t) * 4, usage, 0,
                VMA_MEMORY_USAGE_GPU_ONLY);
            sharcResolved_ = vk::DeviceLocalBuffer::create(
                vma, device, false, static_cast<size_t>(SharcStage::kCapacity) * sizeof(uint32_t) * 4, usage, 0,
                VMA_MEMORY_USAGE_GPU_ONLY);
            clearSharc();
            for (uint32_t f = 0; f < frameCount; ++f) {
                sharcConfigBuffers_[f] = vk::HostVisibleBuffer::create(vma, device, sizeof(SharcStage::SharcConfigData),
                                                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                descriptorTables_[f]->bindBuffer(sharcConfigBuffers_[f], 4, 0);
                descriptorTables_[f]->bindBuffer(sharcHashEntries_, 4, 1);
                descriptorTables_[f]->bindBuffer(sharcAccum_, 4, 2);
                descriptorTables_[f]->bindBuffer(sharcResolved_, 4, 3);
                descriptorTables_[f]->bindBuffer(sharcLock_, 4, 4);
            }
        }

        const size_t executionBufferSize =
            shaderPack_->execution(ShaderPackLoader::Stage::RayTracing).variables.size() * sizeof(float);
        const uint32_t execSet = shaderPack_->executionSet(5u);

        std::vector<ShaderPack::ShaderCreateInfo> allRequests;
        const auto &packCfg = shaderPack_->shaderPack();
        for (const auto &pass : packCfg.passes)
            if (pass.type == ShaderPackLoader::PassConfig::Type::RayTracing)
                for (const auto &group : pass.rayTracing.hitGroups) namedScene_.palette.add(group.name);
        for (const auto &passCfg : packCfg.passes) {
            if (passCfg.stage != ShaderPackLoader::Stage::RayTracing) { continue; }
            if (passCfg.type == ShaderPackLoader::PassConfig::Type::FullScreen) {
                auto p = std::make_shared<FullScreenPass>();
                p->config = passCfg.fullScreen;
                p->executionBuffer = ShaderPack::createPassExecutionBuffer(device, vma, executionBufferSize);
                passes_.push_back(p);
                passMap_[p->config.name] = p;
                const auto target = findTargetImage(p->config.target, 0);
                if (!target) { throw std::runtime_error("Unknown FullScreen pass target: " + p->config.target); }
                const bool isCube = target->layer() == 6 && !p->config.face.has_value() && !p->config.layer.has_value();
                const uint32_t count = isCube ? 6u : 1u;
                for (uint32_t pi = 0; pi < count; ++pi) {
                    auto defs = p->config.definitions;
                    defs["MCVR_WORLD_TWO_SIDED"] = mcvr::geometry::twoSided() ? "1" : "0";
                    defs["MCVR_GEOMETRY_BACKFACES"] = mcvr::geometry::backfaceView() ? "1" : "0";
                    if (target->layer() == 6) { defs["FACE"] = std::to_string(p->config.face.value_or(pi)); }
                    allRequests.push_back({.path = p->config.fragmentShaderPath,
                                           .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
                                           .definitions = std::move(defs),
                                           .executionStage = ShaderPackLoader::Stage::RayTracing,
                                           .executionSet = execSet});
                }
            } else if (passCfg.type == ShaderPackLoader::PassConfig::Type::Compute) {
                auto p = std::make_shared<ComputePass>();
                p->config = passCfg.compute;
                p->executionBuffer = ShaderPack::createPassExecutionBuffer(device, vma, executionBufferSize);
                passes_.push_back(p);
                passMap_[p->config.name] = p;
                auto defs = p->config.definitions;
                defs["MCVR_WORLD_TWO_SIDED"] = mcvr::geometry::twoSided() ? "1" : "0";
                defs["MCVR_GEOMETRY_BACKFACES"] = mcvr::geometry::backfaceView() ? "1" : "0";
                allRequests.push_back({.path = p->config.computeShaderPath,
                                       .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                       .definitions = std::move(defs),
                                       .executionStage = ShaderPackLoader::Stage::RayTracing,
                                       .executionSet = execSet});
            } else if (passCfg.type == ShaderPackLoader::PassConfig::Type::RayTracing) {
                auto p = std::make_shared<RayTracingPass>();
                p->config = passCfg.rayTracing;
                p->executionBuffer = ShaderPack::createPassExecutionBuffer(device, vma, executionBufferSize);
                p->isSharcUpdatePass =
                    hasSharcRuntime_ && packCfg.sharc.has_value() && packCfg.sharc->updatePassName == p->config.name;
                p->querySharcEnabled = isSharcEnabled_ && p->config.querySharc;
                if (p->isSharcUpdatePass) { sharcUpdatePass_ = p; }
                passes_.push_back(p);
                passMap_[p->config.name] = p;

                auto baseDefs = p->config.definitions;
                baseDefs["MCVR_WORLD_TWO_SIDED"] = mcvr::geometry::twoSided() ? "1" : "0";
                baseDefs["MCVR_GEOMETRY_BACKFACES"] = mcvr::geometry::backfaceView() ? "1" : "0";
                baseDefs["MCVR_SHARC_AUDIT"] = "0";
                p->missRequestCount_ = p->config.missShaders.size();
                for (const auto &m : p->config.missShaders) {
                    allRequests.push_back({.path = m.shaderPath,
                                           .stage = VK_SHADER_STAGE_MISS_BIT_KHR,
                                           .definitions = baseDefs,
                                           .executionStage = ShaderPackLoader::Stage::RayTracing,
                                           .executionSet = execSet});
                }
                p->hitShaderGroups.resize(p->config.hitGroups.size());
                p->hitAssignments_.clear();
                for (size_t gi = 0; gi < p->config.hitGroups.size(); ++gi) {
                    const auto &gc = p->config.hitGroups[gi];
                    p->hitShaderGroups[gi].name = gc.name;
                    p->hitShaderGroups[gi].type = gc.type;
                    p->hitGroupNameToIndex[gc.name] = static_cast<uint32_t>(gi);
                    if (gc.name == p->config.defaultHitGroupName) {
                        p->fallbackHitGroupIndex = static_cast<uint32_t>(gi);
                    }
                    if (gc.name == "shadow") { p->shadowHitGroupIndex = static_cast<uint32_t>(gi); }
                    auto gDefs = baseDefs;
                    gDefs["RADIANCE_SHARC_HIT_QUERY"] = p->querySharcEnabled ? "1" : "0";
                    for (const auto &[k, v] : gc.definitions) { gDefs[k] = v; }
                    if (gc.closestHit) {
                        allRequests.push_back({.path = *gc.closestHit,
                                               .stage = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                                               .definitions = gDefs,
                                               .executionStage = ShaderPackLoader::Stage::RayTracing,
                                               .executionSet = execSet});
                        p->hitAssignments_.push_back({gi, 0});
                    }
                    if (gc.anyHit) {
                        allRequests.push_back({.path = *gc.anyHit,
                                               .stage = VK_SHADER_STAGE_ANY_HIT_BIT_KHR,
                                               .definitions = gDefs,
                                               .executionStage = ShaderPackLoader::Stage::RayTracing,
                                               .executionSet = execSet});
                        p->hitAssignments_.push_back({gi, 1});
                    }
                    if (gc.intersection) {
                        allRequests.push_back({.path = *gc.intersection,
                                               .stage = VK_SHADER_STAGE_INTERSECTION_BIT_KHR,
                                               .definitions = gDefs,
                                               .executionStage = ShaderPackLoader::Stage::RayTracing,
                                               .executionSet = execSet});
                        p->hitAssignments_.push_back({gi, 2});
                    }
                }
                p->hitRequestCount_ = p->hitAssignments_.size();
                if (!p->hitGroupNameToIndex.contains("shadow")) { p->shadowHitGroupIndex = p->fallbackHitGroupIndex; }

                auto qDefs = baseDefs;
                if (p->querySharcEnabled) {
                    qDefs["USE_SHARC"] = "1";
                    qDefs["SHARC_QUERY"] = "1";
                }
                allRequests.push_back({.path = p->config.rayGenShaderPath,
                                       .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                       .definitions = qDefs,
                                       .executionStage = ShaderPackLoader::Stage::RayTracing,
                                       .executionSet = execSet});
                p->rayGenRequestCount_ = 1;
                p->sharcRequestCount_ = 0;
                if (p->isSharcUpdatePass) {
                    auto uDefs = baseDefs;
                    uDefs["USE_SHARC"] = "1";
                    uDefs["SHARC_UPDATE"] = "1";
                    allRequests.push_back({.path = p->config.rayGenShaderPath,
                                           .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                           .definitions = uDefs,
                                           .executionStage = ShaderPackLoader::Stage::RayTracing,
                                           .executionSet = execSet});
                    p->rayGenRequestCount_ = 2;
                    allRequests.push_back({.path = packCfg.sharc->resolveCompShaderPath,
                                           .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                           .definitions = uDefs,
                                           .executionStage = ShaderPackLoader::Stage::RayTracing,
                                           .executionSet = execSet});
                    p->sharcRequestCount_ = 1;
                }
            }
        }

        const auto compiled = shaderPack_->createShaders(device, allRequests);
        size_t offset = 0;
        std::vector<std::shared_ptr<vk::SBT>> allSbts;
        for (auto &variant : passes_) {
            if (auto fs = std::get_if<std::shared_ptr<FullScreenPass>>(&variant)) {
                auto &p = **fs;
                const auto target0 = findTargetImage(p.config.target, 0);
                if (!target0) { throw std::runtime_error("Unknown FullScreen pass target: " + p.config.target); }
                p.renderPass = vk::RenderPassBuilder{}
                                   .beginAttachmentDescription()
                                   .defineAttachmentDescription({
                                       .format = target0->vkFormat(),
                                       .samples = VK_SAMPLE_COUNT_1_BIT,
                                       .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                       .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                       .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                       .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                       .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                       .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                   })
                                   .endAttachmentDescription()
                                   .beginAttachmentReference()
                                   .defineAttachmentReference({0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL})
                                   .endAttachmentReference()
                                   .beginSubpassDescription()
                                   .defineSubpassDescription({.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
                                                              .colorAttachmentIndices = {0}})
                                   .endSubpassDescription()
                                   .build(device);
                p.framebuffers.resize(frameCount);
                for (uint32_t f = 0; f < frameCount; ++f) {
                    const auto img = findTargetImage(p.config.target, f);
                    if (img->layer() == 1) {
                        p.framebuffers[f].push_back(
                            vk::FramebufferBuilder{}.beginAttachment().defineAttachment(img).endAttachment().build(
                                device, p.renderPass));
                    } else {
                        for (uint32_t l = 0; l < img->layer(); ++l) {
                            p.framebuffers[f].push_back(vk::FramebufferBuilder{}
                                                            .beginAttachment()
                                                            .defineAttachment(img, l + 1)
                                                            .endAttachment()
                                                            .build(device, p.renderPass));
                        }
                    }
                }
                const uint32_t count = (target0->layer() == 6 && !p.config.face && !p.config.layer) ? 6u : 1u;
                p.pipelines.resize(count);
                for (uint32_t pi = 0; pi < count; ++pi) {
                    p.pipelines[pi] = vk::GraphicsPipelineBuilder{}
                                          .defineRenderPass(p.renderPass, 0)
                                          .beginShaderStage()
                                          .defineShaderStage(fullScreenVertexShader_, VK_SHADER_STAGE_VERTEX_BIT)
                                          .defineShaderStage(compiled[offset++], VK_SHADER_STAGE_FRAGMENT_BIT)
                                          .endShaderStage()
                                          .defineVertexInputState<void>()
                                          .defineViewportScissorState({
                                              .viewport = {0.0f, 0.0f, static_cast<float>(target0->width()),
                                                           static_cast<float>(target0->height()), 0.0f, 1.0f},
                                              .scissor = {{0, 0}, {target0->width(), target0->height()}},
                                          })
                                          .beginColorBlendAttachmentState()
                                          .defineDefaultColorBlendAttachmentState()
                                          .endColorBlendAttachmentState()
                                          .definePipelineLayout(descriptorTables_[0])
                                          .build(device);
                }
            } else if (auto cp = std::get_if<std::shared_ptr<ComputePass>>(&variant)) {
                auto &p = **cp;
                p.computeShader = compiled[offset++];
                p.pipeline = vk::ComputePipelineBuilder{}
                                 .defineShader(p.computeShader)
                                 .definePipelineLayout(descriptorTables_[0])
                                 .build(device);
            } else if (auto rt = std::get_if<std::shared_ptr<RayTracingPass>>(&variant)) {
                auto &p = **rt;
                for (size_t i = 0; i < p.missRequestCount_; ++i) {
                    p.missShaders.push_back(
                        {p.config.missShaders[i].name, static_cast<uint32_t>(i), compiled[offset + i]});
                }
                offset += p.missRequestCount_;
                for (size_t i = 0; i < p.hitRequestCount_; ++i) {
                    auto &g = p.hitShaderGroups[p.hitAssignments_[i].groupIndex];
                    if (p.hitAssignments_[i].shaderType == 0)
                        g.closestHitShader = compiled[offset + i];
                    else if (p.hitAssignments_[i].shaderType == 1)
                        g.anyHitShader = compiled[offset + i];
                    else
                        g.intersectionShader = compiled[offset + i];
                }
                offset += p.hitRequestCount_;
                p.missGroupCount = static_cast<uint32_t>(p.missShaders.size());
                p.hitGroupCount = static_cast<uint32_t>(p.hitShaderGroups.size());
                p.rayGenQueryShader = compiled[offset];
                p.rayGenUpdateShader =
                    (p.isSharcUpdatePass && p.rayGenRequestCount_ > 1) ? compiled[offset + 1] : p.rayGenQueryShader;
                offset += p.rayGenRequestCount_;

                auto buildPipelineFrom = [&](const std::shared_ptr<vk::Shader> &rgen) {
                    RtPassPipelineConfig cfg;
                    cfg.passName = p.config.name;
                    cfg.layoutTable = descriptorTables_[0];
                    cfg.rayGenShader = rgen;
                    cfg.defaultHitGroupName = p.config.defaultHitGroupName;
                    cfg.frameCount = frameCount;
                    cfg.hitPalette = namedScene_.palette.names();
                    cfg.isSharcUpdate = (rgen == p.rayGenUpdateShader && p.isSharcUpdatePass);
                    for (const auto &m : p.missShaders) { cfg.missShaders.emplace_back(m.name, m.shader); }
                    for (const auto &hg : p.hitShaderGroups) {
                        cfg.hitGroups.push_back(
                            {hg.name, hg.type, hg.closestHitShader, hg.anyHitShader, hg.intersectionShader});
                    }
                    return buildRtPassPipeline(framework, cfg);
                };
                auto queryBuilt = buildPipelineFrom(p.rayGenQueryShader);
                p.queryPipeline = queryBuilt.pipeline;
                p.querySbts = queryBuilt.sbts;
                allSbts.insert(allSbts.end(), p.querySbts.begin(), p.querySbts.end());
                if (p.isSharcUpdatePass) {
                    auto updateBuilt = buildPipelineFrom(p.rayGenUpdateShader);
                    p.updatePipeline = updateBuilt.pipeline;
                    p.updateSbts = updateBuilt.sbts;
                    allSbts.insert(allSbts.end(), p.updateSbts.begin(), p.updateSbts.end());
                } else {
                    p.updatePipeline = p.queryPipeline;
                }
                if (p.isSharcUpdatePass && p.sharcRequestCount_ > 0) {
                    p.sharcResolveCompShader = compiled[offset++];
                    p.sharcResolvePipeline = vk::ComputePipelineBuilder{}
                                                 .defineShader(p.sharcResolveCompShader)
                                                 .definePipelineLayout(descriptorTables_[0])
                                                 .build(device);
                }
            }
        }
        uploadStaticSbtBatch(framework, allSbts);
    }

    void renderFrame(const std::shared_ptr<FrameworkContext> &frameCtx,
                     const std::shared_ptr<WorldPipelineContext> &worldCtx,
                     const ShaderPack::BuildConfig &config) {
        auto framework = framework_.lock();
        auto cmd = frameCtx->worldCommandBuffer;
        const uint32_t f = frameCtx->frameIndex;
        const uint32_t queueIndex = framework->physicalDevice()->mainQueueIndex();
        const auto snapshot = worldCtx ? worldCtx->sceneForRecording(*frameCtx) : nullptr;
        if (!snapshot) { mcvr::failure::invariant("Record external pack", "SceneService did not publish a snapshot"); }

        // External v1 traversal is camera-relative. Adapt a private uniform copy;
        // the published recording parameters remain immutable for other consumers.
        auto worldUniform = vk::HostVisibleBuffer::create(
            framework->vma(), framework->device(), sizeof(vk::Data::WorldUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        auto adapted = *static_cast<const vk::Data::WorldUBO *>(snapshot->worldUniform->mappedPtr());
        adapted.sceneCameraOffset = glm::vec4(0);
        adapted.sceneReserved = glm::vec4(0);
        worldUniform->uploadToBuffer(&adapted);
        framework->frameResourceRetainer().retain(worldUniform);
        auto *ubo = static_cast<vk::Data::WorldUBO *>(worldUniform->mappedPtr());
        ubo->chunkStorageSectionPos.w = 0;
        ubo->cameraEffectTextureIDs.w = 0;
        worldUniform->flush();

        auto table = descriptorTables_[f];
        table->useExternalSet(0, snapshot->textures, 0);
        framework->frameResourceRetainer().retain(snapshot->textures);

        shaderPack_->setRuntimeResourceExpressionVariables(expressionVariables());
        shaderPack_->refreshRuntimeBuffers();
        shaderPack_->bindRuntimeResources(table, 5, f);

        table->bindBuffer(worldUniform, 2, 0);
        auto previousUniform = vk::HostVisibleBuffer::create(
            framework->vma(), framework->device(), sizeof(vk::Data::WorldUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        auto previousParameters = *static_cast<const vk::Data::WorldUBO *>(snapshot->previousWorldUniform->mappedPtr());
        previousParameters.sceneCameraOffset = glm::vec4(0);
        previousParameters.sceneReserved = glm::vec4(0);
        previousUniform->uploadToBuffer(&previousParameters);
        framework->frameResourceRetainer().retain(previousUniform);
        table->bindBuffer(previousUniform, 2, 1);
        table->bindBuffer(snapshot->skyUniform, 2, 2);

        if (coverageNoisePending_) {
            coverageNoise_->uploadToBuffer(cmd);
            std::vector<vk::CommandBuffer::BufferMemoryBarrier> barriers;
            for (const auto &buf : {coverageNoise_->sobolBuffer(), coverageNoise_->scramblingBuffer()}) {
                barriers.push_back({.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                    .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
                                    .srcQueueFamilyIndex = queueIndex,
                                    .dstQueueFamilyIndex = queueIndex,
                                    .buffer = buf});
            }
            cmd->barriersBufferImage(barriers, {});
            coverageNoisePending_ = false;
        }

        const auto scene = namedScene_.prepare(snapshot->pathTracing, framework, cmd);
        auto buffers = Renderer::instance().buffers();
        if (Renderer::options.collectChunkEmission && snapshot->sectionLights) {
            table->bindBuffer(snapshot->sectionLights, 1, 9);
            framework->frameResourceRetainer().retain(snapshot->sectionLights);
        }
        if (scene && scene->tlas) {
            scene->bind(table);
            table->bindBuffer(snapshot->textureMapping ? snapshot->textureMapping : buffers->textureMappingBuffer(), 1,
                              7);
        }

        ShaderPack::ExecutionVariables variables;
        for (const auto &[name, value] : globalVariables_) {
            auto cfgIt = executionVariableConfigs_.find(name);
            variables.emplace(name, ShaderPack::ExecutionVariable{
                                        .name = name,
                                        .value = value,
                                        .type = cfgIt != executionVariableConfigs_.end() ? cfgIt->second.type : "",
                                    });
        }

        auto addBarriers = [&](const std::vector<std::string> &inImgs, const std::vector<std::string> &inBufs,
                               const std::vector<std::string> &outImgs, const std::vector<std::string> &outBufs,
                               std::optional<std::string_view> fsTarget = std::nullopt) {
            std::vector<vk::CommandBuffer::BufferMemoryBarrier> bBarriers;
            std::vector<vk::CommandBuffer::ImageMemoryBarrier> iBarriers;
            auto pushImg = [&](const std::shared_ptr<vk::DeviceLocalImage> &img, VkImageLayout newLayout) {
                if (!img) { return; }
                VkPipelineStageFlags2 dstStage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                                 VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                VkAccessFlags2 dstAccess = VK_ACCESS_2_SHADER_READ_BIT;
                if (newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
                    dstStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                    dstAccess = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                } else if (newLayout == VK_IMAGE_LAYOUT_GENERAL) {
                    dstStage |= VK_PIPELINE_STAGE_2_TRANSFER_BIT;
                    dstAccess = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
                }
                iBarriers.push_back({
                    .srcStageMask = img->imageLayout() == VK_IMAGE_LAYOUT_UNDEFINED ?
                                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT :
                                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                                            VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    .srcAccessMask = img->imageLayout() == VK_IMAGE_LAYOUT_UNDEFINED ?
                                         0 :
                                         VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    .dstStageMask = dstStage,
                    .dstAccessMask = dstAccess,
                    .oldLayout = img->imageLayout(),
                    .newLayout = newLayout,
                    .srcQueueFamilyIndex = queueIndex,
                    .dstQueueFamilyIndex = queueIndex,
                    .image = img,
                    .subresourceRange = img->fullSubresourceRange(),
                });
                img->imageLayout() = newLayout;
            };
            std::unordered_map<std::string, VkImageLayout> layouts;
            for (const auto &n : inImgs) {
                auto rt = shaderPack_->findRuntimeTexture(n);
                const bool ro = rt && (rt->get().config.imported ||
                                       (!rt->get().config.storageBinding && rt->get().config.sampledBinding));
                layouts.emplace(n, ro ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL);
            }
            for (const auto &n : outImgs) { layouts[n] = VK_IMAGE_LAYOUT_GENERAL; }
            if (fsTarget) { layouts[std::string(*fsTarget)] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; }
            for (const auto &[n, l] : layouts) {
                auto rt = shaderPack_->findRuntimeTexture(n);
                if (rt && rt->get().config.imported) {
                    pushImg(rt->get().importedImage, l);
                } else {
                    pushImg(findTargetImage(n, f), l);
                }
            }
            std::unordered_map<std::string, bool> bufs;
            for (const auto &n : inBufs) bufs[n] = false;
            for (const auto &n : outBufs) bufs[n] = true;
            for (const auto &[n, w] : bufs) {
                auto rb = shaderPack_->findRuntimeBuffer(n);
                if (rb) {
                    bBarriers.push_back({
                        .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                        VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                        .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                        VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .dstAccessMask = w ? (VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT) :
                                             VK_ACCESS_2_SHADER_READ_BIT,
                        .srcQueueFamilyIndex = queueIndex,
                        .dstQueueFamilyIndex = queueIndex,
                        .buffer = shaderPack_->findRuntimeVKBuffer(rb->get(), f),
                    });
                }
            }
            if (!bBarriers.empty() || !iBarriers.empty()) { cmd->barriersBufferImage(bBarriers, iBarriers); }
        };

        bool sharcPending = hasSharcRuntime_ && isSharcEnabled_ && sharcUpdatePass_ != nullptr;
        shaderPack_->executeCommands(
            ShaderPackLoader::Stage::RayTracing, shaderPack_->execution(ShaderPackLoader::Stage::RayTracing).commands,
            variables, expressionVariables(), true, 1u << 16,
            [&](const std::string &passName, ShaderPack::ExecutionVariables &passVars) {
                auto it = passMap_.find(passName);
                if (it == passMap_.end()) { throw std::runtime_error("Unknown pass: " + passName); }

                if (sharcPending) {
                    if (auto rtp = std::get_if<std::shared_ptr<RayTracingPass>>(&it->second);
                        rtp && ((*rtp)->querySharcEnabled || (*rtp)->isSharcUpdatePass)) {
                        if ((*rtp)->executionBuffer) {
                            shaderPack_->uploadExecutionBuffer(ShaderPackLoader::Stage::RayTracing,
                                                               sharcUpdatePass_->executionBuffer, passVars, cmd, table,
                                                               shaderPack_->executionSet(5u), queueIndex,
                                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                                                   VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                                                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
                        }
                        if (scene && scene->tlas) {
                            auto &sp = *sharcUpdatePass_;
                            scene->observeStaticHitSbt();
                            updateSharcConfig(f, config);
                            table->bindBuffer(sharcConfigBuffers_[f], 4, 0);
                            addBarriers(sp.config.inputs.images, sp.config.inputs.buffers, sp.config.outputs.images,
                                        sp.config.outputs.buffers);
                            cmd->bindDescriptorTable(table, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR)
                                ->bindRTPipeline(sp.updatePipeline)
                                ->raytracing(sp.updateSbts.at(f), (outputs_[0][0]->width() + 4) / 5,
                                             (outputs_[0][0]->height() + 4) / 5, 1);
                            cmd->barriersMemory(
                                {{.srcStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                                  .srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                                  .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                  .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT}});
                            cmd->bindDescriptorTable(table, VK_PIPELINE_BIND_POINT_COMPUTE)
                                ->bindComputePipeline(sp.sharcResolvePipeline);
                            vkCmdDispatch(cmd->vkCommandBuffer(), SharcStage::kResolveGroups, 1, 1);
                        }
                        sharcPending = false;
                    }
                }

                std::visit(
                    [&](auto &pass) {
                        using T = std::decay_t<decltype(pass)>;
                        if (pass->executionBuffer) {
                            shaderPack_->uploadExecutionBuffer(ShaderPackLoader::Stage::RayTracing,
                                                               pass->executionBuffer, passVars, cmd, table,
                                                               shaderPack_->executionSet(5u), queueIndex,
                                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                                                   VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                                                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
                        }
                        if constexpr (std::is_same_v<T, std::shared_ptr<FullScreenPass>>) {
                            addBarriers(pass->config.inputs.images, pass->config.inputs.buffers,
                                        pass->config.outputs.images, pass->config.outputs.buffers, pass->config.target);
                            const auto targetImg = findTargetImage(pass->config.target, f);
                            if (!targetImg) {
                                throw std::runtime_error("Missing FullScreen pass target at frame: " +
                                                         pass->config.target);
                            }
                            const int count = static_cast<int>(pass->framebuffers[f].size());
                            const int start = pass->config.face  ? static_cast<int>(*pass->config.face) :
                                              pass->config.layer ? static_cast<int>(*pass->config.layer) :
                                                                   0;
                            const int end = (pass->config.face || pass->config.layer) ? start + 1 : count;
                            for (int fi = start; fi < end; ++fi) {
                                cmd->beginRenderPass({
                                    .renderPass = pass->renderPass,
                                    .framebuffer = pass->framebuffers[f][fi],
                                    .renderAreaExtent = {targetImg->width(), targetImg->height()},
                                    .clearValues = {},
                                });
                                cmd->bindGraphicsPipeline(
                                       pass->pipelines[pass->pipelines.size() == 1 ? 0 : static_cast<size_t>(fi)])
                                    ->bindDescriptorTable(table, VK_PIPELINE_BIND_POINT_GRAPHICS)
                                    ->draw(3, 1)
                                    ->endRenderPass();
                            }
                        } else if constexpr (std::is_same_v<T, std::shared_ptr<RayTracingPass>>) {
                            if (!scene || !scene->tlas) { return; }
                            scene->observeStaticHitSbt();
                            addBarriers(pass->config.inputs.images, pass->config.inputs.buffers,
                                        pass->config.outputs.images, pass->config.outputs.buffers);
                            if (pass->querySharcEnabled) {
                                cmd->barriersMemory(
                                    {{.srcStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                                      .dstStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                                      .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT}});
                            }
                            const uint32_t w = static_cast<uint32_t>(
                                std::max(1.0, std::ceil(shaderPack_->evaluateNumericExpression(
                                                  ShaderPackLoader::Stage::RayTracing, pass->config.width, passVars,
                                                  expressionVariables(), true))));
                            const uint32_t h = static_cast<uint32_t>(
                                std::max(1.0, std::ceil(shaderPack_->evaluateNumericExpression(
                                                  ShaderPackLoader::Stage::RayTracing, pass->config.height, passVars,
                                                  expressionVariables(), true))));
                            const uint32_t d = static_cast<uint32_t>(
                                std::max(1.0, std::ceil(shaderPack_->evaluateNumericExpression(
                                                  ShaderPackLoader::Stage::RayTracing, pass->config.depth, passVars,
                                                  expressionVariables(), true))));
                            cmd->bindDescriptorTable(table, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR)
                                ->bindRTPipeline(pass->queryPipeline)
                                ->raytracing(pass->querySbts.at(f), w, h, d);
                        } else if constexpr (std::is_same_v<T, std::shared_ptr<ComputePass>>) {
                            if (pass->config.requiresTlas && (!scene || !scene->tlas)) { return; }
                            addBarriers(pass->config.inputs.images, pass->config.inputs.buffers,
                                        pass->config.outputs.images, pass->config.outputs.buffers);
                            const uint32_t gx = static_cast<uint32_t>(
                                std::max(1.0, std::ceil(shaderPack_->evaluateNumericExpression(
                                                  ShaderPackLoader::Stage::RayTracing, pass->config.gx, passVars,
                                                  expressionVariables(), true))));
                            const uint32_t gy = static_cast<uint32_t>(
                                std::max(1.0, std::ceil(shaderPack_->evaluateNumericExpression(
                                                  ShaderPackLoader::Stage::RayTracing, pass->config.gy, passVars,
                                                  expressionVariables(), true))));
                            const uint32_t gz = static_cast<uint32_t>(
                                std::max(1.0, std::ceil(shaderPack_->evaluateNumericExpression(
                                                  ShaderPackLoader::Stage::RayTracing, pass->config.gz, passVars,
                                                  expressionVariables(), true))));
                            cmd->bindDescriptorTable(table, VK_PIPELINE_BIND_POINT_COMPUTE)
                                ->bindComputePipeline(pass->pipeline);
                            vkCmdDispatch(cmd->vkCommandBuffer(), gx, gy, gz);
                        }
                    },
                    it->second);
            });

        for (auto &[name, value] : globalVariables_) {
            if (auto it = variables.find(name); it != variables.end()) { value = it->second.value; }
        }
    }

    void releaseWorldScene() {
        if (mcvr::configuredSceneReleasePolicy().descriptors) {
            for (const auto &t : descriptorTables_) {
                if (t) {
                    t->resetSetAfterGpuIdle(1);
                    if (shaderPack_ && shaderPack_->hasRuntimeResources()) { t->resetSetAfterGpuIdle(5); }
                }
            }
        }
        namedScene_.clear();
        if (shaderPack_) {
            shaderPack_->setRuntimeResourceExpressionVariables(expressionVariables());
            shaderPack_->refreshRuntimeBuffers();
        }
        clearSharc();
        sharcFrameIndex_ = 0;
        isFirstSharcFrame_ = true;
    }

    void onResourceReload() {
        clearSharc();
        sharcFrameIndex_ = 0;
        isFirstSharcFrame_ = true;
    }

    void preClose() {
        passes_.clear();
        passMap_.clear();
        sharcUpdatePass_.reset();
        descriptorTables_.clear();
        sharcConfigBuffers_.clear();
        sharcHashEntries_.reset();
        sharcLock_.reset();
        sharcAccum_.reset();
        sharcResolved_.reset();
        for (auto &v : outputs_) { v.clear(); }
        coverageNoise_.reset();
        fullScreenVertexShader_.reset();
        shaderPack_.reset();
    }

  private:
    std::shared_ptr<vk::DeviceLocalImage> findTargetImage(const std::string &target, uint32_t frameIndex) const {
        for (size_t i = 0; i < WorldResources::kOutputNames.size(); ++i) {
            if (target == WorldResources::kOutputNames[i]) { return outputs_[i][frameIndex]; }
        }
        if (auto rt = shaderPack_->findRuntimeTexture(target); rt && !rt->get().config.imported) {
            return shaderPack_->findRuntimeVKTexture(rt->get(), frameIndex);
        }
        return nullptr;
    }

    std::vector<ExpressionEvaluator::Variable> expressionVariables() const {
        std::vector<ExpressionEvaluator::Variable> vars;
        const uint32_t w = outputs_[0].empty() || outputs_[0][0] == nullptr ? 0u : outputs_[0][0]->width();
        const uint32_t h = outputs_[0].empty() || outputs_[0][0] == nullptr ? 0u : outputs_[0][0]->height();
        vars.push_back({"RENDER_WIDTH", static_cast<double>(w)});
        vars.push_back({"RENDER_HEIGHT", static_cast<double>(h)});
        auto world = Renderer::instance().world();
        auto chunks = world ? world->chunks() : nullptr;
        if (chunks) {
            const glm::ivec4 grid = chunks->chunkGridInfo();
            vars.push_back({"CHUNK_SIZE_X", static_cast<double>(grid.x)});
            vars.push_back({"CHUNK_SIZE_Y", static_cast<double>(grid.y)});
            vars.push_back({"CHUNK_SIZE_Z", static_cast<double>(grid.z)});
            vars.push_back({"CHUNK_BOTTOM_SECTION_COORD", static_cast<double>(grid.w)});
            vars.push_back({"CHUNK_NUM", static_cast<double>(chunks->chunks().size())});
        }
        return vars;
    }

    void clearSharc() {
        if (!hasSharcRuntime_ || !sharcHashEntries_ || !sharcLock_ || !sharcAccum_ || !sharcResolved_) { return; }
        auto framework = framework_.lock();
        auto device = framework->device();
        auto pool = vk::CommandPool::create(framework->physicalDevice(), device);
        auto cmd = vk::CommandBuffer::create(device, pool);
        cmd->begin(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        constexpr auto st = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR;
        cmd->barriersMemory({{.srcStageMask = st,
                              .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                              .dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                              .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT}});
        vkCmdFillBuffer(cmd->vkCommandBuffer(), sharcHashEntries_->vkBuffer(), 0, VK_WHOLE_SIZE, 0);
        vkCmdFillBuffer(cmd->vkCommandBuffer(), sharcLock_->vkBuffer(), 0, VK_WHOLE_SIZE, 0);
        vkCmdFillBuffer(cmd->vkCommandBuffer(), sharcAccum_->vkBuffer(), 0, VK_WHOLE_SIZE, 0);
        vkCmdFillBuffer(cmd->vkCommandBuffer(), sharcResolved_->vkBuffer(), 0, VK_WHOLE_SIZE, 0);
        cmd->barriersMemory(
            {{.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
              .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
              .dstStageMask = st,
              .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT}});
        cmd->end();
        if (cmd->submitMainQueueIndividual(device) == VK_SUCCESS) { framework->waitRenderQueueIdle(); }
    }

    void updateSharcConfig(uint32_t frameIndex, const ShaderPack::BuildConfig &) {
        auto buffers = Renderer::instance().buffers();
        auto worldUbo = reinterpret_cast<vk::Data::WorldUBO *>(buffers->worldUniformBuffer()->mappedPtr());
        if (!worldUbo) { return; }
        const glm::dvec3 pos(worldUbo->cameraPos.x, worldUbo->cameraPos.y, worldUbo->cameraPos.z);
        if (isFirstSharcFrame_) {
            sharcPrevCam_ = pos;
            isFirstSharcFrame_ = false;
        }
        auto split = [](VkDeviceAddress addr) {
            return std::array<uint32_t, 2>{static_cast<uint32_t>(addr & 0xFFFFFFFFu),
                                           static_cast<uint32_t>((addr >> 32) & 0xFFFFFFFFu)};
        };
        SharcStage::SharcConfigData cfg{};
        const auto h = split(sharcHashEntries_->bufferAddress());
        const auto l = split(sharcLock_->bufferAddress());
        const auto a = split(sharcAccum_->bufferAddress());
        const auto r = split(sharcResolved_->bufferAddress());
        cfg.hashEntriesAddress[0] = h[0];
        cfg.hashEntriesAddress[1] = h[1];
        cfg.lockAddress[0] = l[0];
        cfg.lockAddress[1] = l[1];
        cfg.accumulationAddress[0] = a[0];
        cfg.accumulationAddress[1] = a[1];
        cfg.resolvedAddress[0] = r[0];
        cfg.resolvedAddress[1] = r[1];
        cfg.cameraPosition =
            glm::vec4(static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(pos.z), 0.0f);
        cfg.cameraPositionPrev = glm::vec4(static_cast<float>(sharcPrevCam_.x), static_cast<float>(sharcPrevCam_.y),
                                           static_cast<float>(sharcPrevCam_.z), 0.0f);
        cfg.sceneScale = 64.0f;
        cfg.radianceScale = 1000.0f;
        cfg.accumulationFrameNum = 64;
        cfg.staleFrameNumMax = 256;
        cfg.capacity = SharcStage::kCapacity;
        cfg.frameIndex = sharcFrameIndex_++;
        cfg.enableAntiFireflyFilter = 1;
        cfg.updateDownsampleFactor = 5;
        sharcConfigBuffers_[frameIndex]->uploadToBuffer(&cfg);
        sharcPrevCam_ = pos;
    }

    NamedSceneAdapter namedScene_;
    std::weak_ptr<Framework> framework_;
    std::weak_ptr<WorldPipeline> worldPipeline_;
    std::shared_ptr<ShaderPack> shaderPack_;
    std::shared_ptr<vk::Shader> fullScreenVertexShader_;
    std::array<std::vector<std::shared_ptr<vk::DeviceLocalImage>>, PathTracingModule::outputImageNum> outputs_;
    std::vector<std::shared_ptr<vk::DescriptorTable>> descriptorTables_;
    std::shared_ptr<BlueNoise> coverageNoise_;
    bool coverageNoisePending_ = true;

    std::vector<PassVariant> passes_;
    std::unordered_map<std::string, PassVariant> passMap_;
    std::shared_ptr<RayTracingPass> sharcUpdatePass_;
    std::unordered_map<std::string, ShaderPackLoader::VariableConfig> executionVariableConfigs_;
    std::unordered_map<std::string, std::string> globalVariables_;

    bool hasSharcRuntime_ = false;
    bool isSharcEnabled_ = false;
    std::shared_ptr<vk::DeviceLocalBuffer> sharcHashEntries_;
    std::shared_ptr<vk::DeviceLocalBuffer> sharcLock_;
    std::shared_ptr<vk::DeviceLocalBuffer> sharcAccum_;
    std::shared_ptr<vk::DeviceLocalBuffer> sharcResolved_;
    std::vector<std::shared_ptr<vk::HostVisibleBuffer>> sharcConfigBuffers_;
    glm::dvec3 sharcPrevCam_{0.0};
    uint32_t sharcFrameIndex_ = 0;
    bool isFirstSharcFrame_ = true;
};

struct PathTracingModule::Context : public WorldModuleContext, SharedObject<Context> {
    std::weak_ptr<PathTracingModule> owner;

    Context(std::shared_ptr<FrameworkContext> frameworkContext,
            std::shared_ptr<WorldPipelineContext> worldPipelineContext,
            std::shared_ptr<PathTracingModule> module)
        : WorldModuleContext(std::move(frameworkContext), std::move(worldPipelineContext)), owner(std::move(module)) {}

    void render() override {
        auto module = owner.lock();
        auto fCtx = frameworkContext.lock();
        auto wCtx = worldPipelineContext.lock();
        if (!module || !fCtx || !wCtx) { return; }

        if (module->useExternalAdapter_) {
            module->externalAdapter_->renderFrame(fCtx, wCtx, module->externalConfig_);
            return;
        }

        mcvr::profile::Phases profile("pt.bind-frame-inputs");
        module->sharcStage_.resetAuditSlot(fCtx->frameIndex);

        const auto snapshot = wCtx->sceneForRecording(*fCtx);
        if (!snapshot) {
            mcvr::failure::invariant("Record path tracing", "SceneService did not publish a recording snapshot");
        }

        StageFrameContext frame{
            .framework = fCtx->framework.lock(),
            .frameworkContext = fCtx,
            .commandBuffer = fCtx->worldCommandBuffer,
            .snapshot = snapshot,
            .frameIndex = fCtx->frameIndex,
            .mainQueueIndex = fCtx->framework.lock()->physicalDevice()->mainQueueIndex(),
            .renderWidth = module->resources_.renderWidth(),
            .renderHeight = module->resources_.renderHeight(),
            .gpuProfiling = !SceneRecordingScope::active() && fCtx->auditGpu.recording,
            .auditGpu = &fCtx->auditGpu,
        };

        module->resources_.bindFrameInputs(frame, module->options_, false);
        profile.next("pt.execution-program");

        module->atmosphereStage_.recordSky(frame, module->resources_);
        module->sharcStage_.recordUpdateAndResolve(frame, module->resources_, module->options_);
        module->primaryHitStage_.record(frame, module->resources_, module->options_);
        module->secondaryPathStage_.record(frame, module->resources_);
        module->opticalGuidesStage_.record(frame, module->resources_, module->options_);
        module->atmosphereStage_.recordClouds(frame, module->resources_, module->options_);
        module->priorityStage_.record(frame, module->resources_);
        module->resources_.captureReplayOutputsIfNeeded(frame);

        profile.next("pt.execution-finish");
        module->sharcStage_.sealAudit(frame);
    }
};

PathTracingModule::PathTracingModule() = default;

void PathTracingModule::init(std::shared_ptr<Framework> framework, std::shared_ptr<WorldPipeline> worldPipeline) {
    WorldModule::init(framework, worldPipeline);
    resources_.init(framework, worldPipeline);
}

void PathTracingModule::setUnusedOutputMask(uint32_t mask) {
    resources_.setUnusedOutputMask(mask);
}

bool PathTracingModule::setOrCreateInputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &,
                                               std::vector<VkFormat> &,
                                               uint32_t) {
    return true;
}

bool PathTracingModule::setOrCreateOutputImages(std::vector<std::shared_ptr<vk::DeviceLocalImage>> &images,
                                                std::vector<VkFormat> &formats,
                                                uint32_t frameIndex) {
    if (useExternalAdapter_) {
        if (!externalAdapter_) {
            externalAdapter_ = std::make_shared<ExternalAdapter>();
            externalAdapter_->init(framework_.lock(), worldPipeline_.lock());
        }
        return externalAdapter_->setOrCreateOutputImages(images, formats, frameIndex);
    }
    return resources_.setOrCreateOutputImages(images, formats, frameIndex, options_);
}

void PathTracingModule::setAttributes(int attributeCount, std::vector<std::string> &attributeKVs) {
    rawAttributeKVs_.clear();
    const size_t pairCount = static_cast<size_t>(std::max(0, attributeCount)) * 2u;
    const size_t usableCount = std::min(pairCount, attributeKVs.size() - (attributeKVs.size() % 2u));
    rawAttributeKVs_.assign(attributeKVs.begin(), attributeKVs.begin() + static_cast<ptrdiff_t>(usableCount));

    useExternalAdapter_ = !BuiltInWorldOptions::isBuiltInDefaultSelected(rawAttributeKVs_);
    if (useExternalAdapter_) {
        externalConfig_ = ShaderPack::buildConfigFromRayTracingAttributes(rawAttributeKVs_);
        externalConfig_.language = language_;
        const auto jitterIter =
            externalConfig_.staticAttributes.find("render_pipeline.module.ray_tracing.attribute.use_jitter");
        Renderer::instance().buffers()->setUseJitter(jitterIter == externalConfig_.staticAttributes.end() ||
                                                     jitterIter->second != "render_pipeline.false");
    } else {
        options_ = BuiltInWorldOptions::fromAttributes(rawAttributeKVs_, language_);
        Renderer::instance().buffers()->setUseJitter(options_.useJitter);
    }
}

void PathTracingModule::build() {
    if (useExternalAdapter_) {
        buildExternalAdapter();
    } else {
        buildBuiltInDefault();
    }
}

void PathTracingModule::buildBuiltInDefault() {
    const uint64_t evalsBefore = ExpressionEvaluator::evaluationCount();
    auto framework = framework_.lock();
    auto worldPipeline = worldPipeline_.lock();
    const auto device = framework->device();

    resources_.buildDescriptorTables();
    resources_.initRuntimeResources(options_);
    resources_.uploadStaticResources();
    resources_.bindRuntimeDescriptorsForAllFrames();
    sharcStage_.init(framework, resources_, options_);

    const uint32_t sharcAudit = mcvr::diagnostics::SharcAudit::enabled() ? 1u : 0u;
    auto stageExtra = buildBaseExtraDefines(sharcAudit);
    // All fixed stages share the same material scratch image, including the hit shaders that write it.
    stageExtra["VPT_MATERIAL_STATE_BINDING"] = std::to_string(WorldResources::kMaterialStateBinding);
    auto worldExtra = buildBaseExtraDefines(sharcAudit);
    worldExtra["RADIANCE_SHARC_HIT_QUERY"] = options_.useSharc ? "1" : "0";

    std::vector<CompiledShaderRequest> requests;
    sharcStage_.appendShaderRequests(options_, worldExtra, requests);
    atmosphereStage_.appendShaderRequests(options_, stageExtra, requests);
    primaryHitStage_.appendShaderRequests(framework, options_, worldExtra, requests);
    secondaryPathStage_.appendShaderRequests(framework, options_, worldExtra, requests);
    opticalGuidesStage_.appendShaderRequests(framework, options_, worldExtra, requests);
    priorityStage_.appendShaderRequests(options_, stageExtra, requests);

    const auto compiled = WorldResources::compileShaders(device, options_, requests, stageExtra, shaderCache_);

    size_t offset = 0;
    sharcStage_.buildPipelines(framework, resources_, options_, compiled, offset);
    atmosphereStage_.buildPipelines(framework, resources_, compiled, offset);
    primaryHitStage_.buildPipelines(framework, resources_, options_, compiled, offset);
    secondaryPathStage_.buildPipelines(framework, resources_, options_, compiled, offset);
    opticalGuidesStage_.buildPipelines(framework, resources_, options_, compiled, offset);
    priorityStage_.buildPipelines(framework, resources_, options_, compiled, offset);
    if (offset != compiled.size()) { throw std::runtime_error("stage shader offset mismatch during build"); }

    std::vector<std::shared_ptr<vk::SBT>> allSbts;
    auto appendSbts = [&](const std::vector<std::shared_ptr<vk::SBT>> &sbts) {
        allSbts.insert(allSbts.end(), sbts.begin(), sbts.end());
    };
    appendSbts(sharcStage_.sbts());
    appendSbts(primaryHitStage_.sbts());
    appendSbts(secondaryPathStage_.sbts());
    appendSbts(opticalGuidesStage_.sbts());
    appendSbts(opticalGuidesStage_.coverageSurfaceSbts());
    appendSbts(opticalGuidesStage_.coverageSbts());
    appendSbts(priorityStage_.allSbts());
    uploadStaticSbtBatch(framework, allSbts);

    const uint32_t frameCount = framework->recordingContextCount();
    contexts_.resize(frameCount);
    for (uint32_t i = 0; i < frameCount; ++i) {
        contexts_[i] = Context::create(framework->contexts()[i], worldPipeline->contexts()[i], shared_from_this());
    }

    const uint64_t evalsAfter = ExpressionEvaluator::evaluationCount();
    mcvr::log::info("PathTracingModule") << "Default world pipeline: " << resources_.renderWidth() << "x"
                                         << resources_.renderHeight() << ", "
                                         << std::popcount(resources_.outputWriteMask()) << "/" << outputImageNum
                                         << " full-size output images, imaging="
                                         << (options_.splitSecondaryPaths ? "primary-secondary" : "unified")
                                         << std::endl;
    mcvr::log::info("PathTracingModule") << "Default world pipeline initialized (pack_expression_evals="
                                         << (evalsAfter - evalsBefore) << " total=" << evalsAfter << ")" << std::endl;
}

void PathTracingModule::buildExternalAdapter() {
    auto framework = framework_.lock();
    auto worldPipeline = worldPipeline_.lock();
    if (!externalAdapter_) {
        externalAdapter_ = std::make_shared<ExternalAdapter>();
        externalAdapter_->init(framework, worldPipeline);
    }
    externalAdapter_->build(externalConfig_);

    const uint32_t frameCount = framework->recordingContextCount();
    contexts_.resize(frameCount);
    for (uint32_t i = 0; i < frameCount; ++i) {
        contexts_[i] = Context::create(framework->contexts()[i], worldPipeline->contexts()[i], shared_from_this());
    }
    mcvr::log::info("PathTracingModule") << "external algorithm pack initialized: " << externalConfig_.shaderPackPath
                                         << std::endl;
}

std::vector<std::shared_ptr<WorldModuleContext>> &PathTracingModule::contexts() {
    return contexts_;
}

void PathTracingModule::onResourceReload() {
    if (useExternalAdapter_) {
        if (externalAdapter_) { externalAdapter_->onResourceReload(); }
        return;
    }
    resources_.onResourceReload();
    sharcStage_.onResourceReload();
}

void PathTracingModule::releaseWorldScene() {
    if (useExternalAdapter_) {
        if (externalAdapter_) { externalAdapter_->releaseWorldScene(); }
        return;
    }
    resources_.resetSceneDescriptorsAfterGpuIdle();
    sharcStage_.releaseWorldScene();
    primaryHitStage_.releaseWorldScene();
    secondaryPathStage_.releaseWorldScene();
    opticalGuidesStage_.releaseWorldScene();
    priorityStage_.releaseWorldScene();
}

std::shared_ptr<WorldModuleRebuildState> PathTracingModule::captureRebuildState() const {
    if (useExternalAdapter_ || shaderCache_ == nullptr) { return {}; }
    auto wrapped = std::make_shared<BuiltInShaderCacheState>();
    wrapped->cache = std::make_shared<BuiltInShaderCache>(*shaderCache_);
    return wrapped;
}

void PathTracingModule::restoreRebuildState(const std::shared_ptr<WorldModuleRebuildState> &state) {
    if (auto wrapped = std::dynamic_pointer_cast<BuiltInShaderCacheState>(state)) { shaderCache_ = wrapped->cache; }
}

void PathTracingModule::preClose() {
    contexts_.clear();
    if (externalAdapter_) {
        externalAdapter_->preClose();
        externalAdapter_.reset();
    }
    priorityStage_.preClose();
    opticalGuidesStage_.preClose();
    secondaryPathStage_.preClose();
    primaryHitStage_.preClose();
    atmosphereStage_.preClose();
    sharcStage_.preClose();
    resources_.preClose();
}

bool PathTracingModule::preflightExternalPack(const std::shared_ptr<Framework> &framework,
                                              const ShaderPack::BuildConfig &config,
                                              std::string &error) {
    try {
        auto pack = std::make_shared<ShaderPack>(framework);
        if (!pack->initialize(config, error, false)) { return false; }
        if (!ShaderPackLoader::validateAlgorithmContract(pack->shaderPack(), error)) { return false; }
        const auto extraDefs = buildBaseExtraDefines(0);
        const auto requests = collectWorldStageShaderRequests(*pack, extraDefs);
        if (requests.empty()) {
            error = "external pack contains no compilable world-stage shaders";
            return false;
        }
        (void)pack->createShaders(framework->device(), requests);
        return true;
    } catch (const std::exception &ex) {
        error = ex.what();
        return false;
    }
}

} // namespace mcvr::world
