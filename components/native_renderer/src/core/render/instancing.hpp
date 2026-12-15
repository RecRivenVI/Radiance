#pragma once

#include "core/core_export.hpp"
#include "core/render/entities.hpp"
#include "core/render/instance_parameters.hpp"

#include <cstdint>
#include <array>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class Framework;

using InstancingAppearance = vk::VertexFormat::InstanceAppearance;

struct InstancingModel {
    int id = 0;
    int expectedMeshes = 0;
    std::vector<std::vector<vk::VertexFormat::PBRVertex>> vertices;
    std::vector<std::vector<uint32_t>> indices;
    std::vector<World::GeometryTypes> geometryTypes;
    std::vector<std::string> groupNames;
    std::vector<std::string> materialKeys;
    std::vector<uint32_t> materialFlags;
    std::vector<mcvr::hitgroups::Id> groupIds; // resolved once from groupNames at finishModel
    std::shared_ptr<Entity> geometry;
};

struct InstancingInstance {
    uint64_t space = 0;
    uint64_t id = 0;
    int model = 0;
    int bias = 0;
    bool visible = true;
    bool embedded = false;
    mcvr::scene::InstanceParameters parameters{};
    glm::mat4 embeddingPose{1.0f};
    glm::mat3 embeddingNormal{1.0f};
    glm::mat4 decodedTransform{1.0f};
    InstancingAppearance decodedAppearance{};
};

struct PreparedInstance {
    std::shared_ptr<InstancingModel> model;
    uint64_t id;
    int bias;
    glm::mat4 transform;
    glm::ivec3 renderOrigin;
    InstancingAppearance appearance;
    bool crumbling = false;
    uint64_t engine = 0;
    uint64_t space = 0;
};

class Instancing : public SharedObject<Instancing> {
  public:
    MCVR_CORE_API explicit Instancing(std::shared_ptr<Framework> framework);
    uint64_t createEngine();
    std::shared_ptr<Instancing> engine(uint64_t id);
    void deleteEngine(uint64_t id);
    MCVR_CORE_API int createModel(int meshCount);
    void uploadModelMesh(int model,
                         int meshIndex,
                         const void *vertices,
                         int vertexCount,
                         const uint32_t *indices,
                         int indexCount,
                         int textureId,
                         int alphaMode,
                         int materialFlags,
                         const char *materialKey);
    void finishModel(int model);
    // Requires that no instance uses the model; in-flight frames keep its resources until retired.
    void deleteModel(int model);
    MCVR_CORE_API void updateInstance(uint64_t id,
                                      int model,
                                      int adapter,
                                      int bias,
                                      bool visible,
                                      const void *data,
                                      int dataSize,
                                      const float *embeddingPose,
                                      const float *embeddingNormal,
                                      bool embedded);
    void deleteInstance(uint64_t id);
    void bindSpace(uint64_t id, uint64_t space) {
        auto instance = instances_.at(id);
        instance.space = space;
        instances_.put(id, std::move(instance), false);
    }
    MCVR_CORE_API void beginFrame(glm::ivec3 renderOrigin, double renderTicks);
    MCVR_CORE_API void renderCrumbling(const uint64_t *instances,
                                       const int64_t *positions,
                                       const int32_t *progress,
                                       const int32_t *textures,
                                       int count);
    bool hasCrumbling(uint64_t id) const {
        return crumbling_.contains(id);
    }
    std::vector<std::shared_ptr<vk::BLASBatchBuilder>> drainPendingBlasBuilders();
    std::span<const PreparedInstance> preparedInstances();
    size_t residentModelCount() const;
    void close();

  private:
    std::shared_ptr<Framework> framework_;
    uint64_t engineId_ = 0;
    std::map<uint64_t, std::shared_ptr<Instancing>> engines_;
    int nextModelId_ = 1;
    glm::ivec3 renderOrigin_{0};
    double renderTicks_ = 0.0;
    std::unordered_map<int, std::shared_ptr<InstancingModel>> models_;
    mcvr::scene::PersistentInstanceEngine<InstancingInstance> instances_;
    struct Source {
        const Instancing *engine;
        const InstancingInstance *instance;
    };
    std::vector<std::pair<uint64_t, uint64_t>> signatureScratch_, acceptedSignature_;
    std::vector<Source> preparedOrder_;
    std::vector<PreparedInstance> preparedScratch_;
    void collectOrder(std::vector<std::pair<uint64_t, uint64_t>> &signature, std::vector<Source> *sources) const;
    std::vector<std::shared_ptr<vk::BLASBatchBuilder>> pendingBlasBuilders_;
    struct Crumbling {
        int64_t position;
        int progress;
        int texture;
    };
    std::unordered_map<uint64_t, Crumbling> crumbling_;
};
