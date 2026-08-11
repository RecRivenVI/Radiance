#include "com_radiance_client_proxy_world_NativeInstancingProxy.h"

#include "core/diagnostics/frame_profile.hpp"
#include "core/middleware/jni_exception.hpp"
#include "core/middleware/jni_string.hpp"
#include "core/render/instancing.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/renderer.hpp"
#include "core/render/scene_scope.hpp"
#include "core/render/world.hpp"

#include <cstring>
#include <type_traits>
#include <vector>

extern "C" JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_bindSpace(
    JNIEnv *env, jclass, jlong engineId, jlong instance, jlong space) {
    jni::invokeVoid(env, "Bind persistent instance space", [&] {
        auto world = Renderer::instance().world();
        if (!world || !world->spaces().contains(space)) throw std::invalid_argument("Unknown instance space");
        world->instancing()->engine(engineId)->bindSpace(instance, space);
    });
}

namespace {
struct BoundInstance {
    uint64_t id, space;
    int32_t model, bias;
    uint32_t flags, reserved;
    mcvr::scene::InstanceParameters parameters;
};
static_assert(std::is_trivially_copyable_v<BoundInstance>);
static_assert(offsetof(BoundInstance, parameters) == mcvr::abi::BOUND_INSTANCE_HEADER_BYTES);
static_assert(sizeof(BoundInstance) == mcvr::abi::BOUND_INSTANCE_HEADER_BYTES + mcvr::abi::CANONICAL_INSTANCE_BYTES);

bool canStageInstances() {
    return mcvr::FrameExecution::producerWorldActive() && mcvr::FrameExecution::producerOverlayDeferred() &&
           !SceneRecordingScope::active();
}

std::shared_ptr<Instancing> instancing(bool producerInput = false) {
    auto &renderer = Renderer::instance();
    auto world = producerInput ? renderer.inputWorld() : renderer.world();
    if (world == nullptr || world->instancing() == nullptr)
        throw std::runtime_error("Native world instancing is unavailable");
    return world->instancing();
}
} // namespace

JNIEXPORT jboolean JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_isSupported(JNIEnv *env, jclass) {
    return jni::invoke<jboolean>(env, "Query instance-scene instancing support", JNI_FALSE, []() -> jboolean {
        return Renderer::is_initialized() && Renderer::instance().world() != nullptr ? JNI_TRUE : JNI_FALSE;
    });
}
JNIEXPORT jlong JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_createEngine(JNIEnv *env, jclass) {
    jlong result = 0;
    jni::invokeVoid(env, "Create instance-scene engine",
                    [&] { result = static_cast<jlong>(instancing()->createEngine()); });
    return result;
}
JNIEXPORT jint JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_createModel(JNIEnv *env,
                                                                                              jclass,
                                                                                              jlong engine,
                                                                                              jint count) {
    jint result = 0;
    jni::invokeVoid(env, "Create instance-scene model",
                    [&] { result = instancing()->engine(static_cast<uint64_t>(engine))->createModel(count); });
    return result;
}
JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_uploadModelMesh(JNIEnv *env,
                                                                                                  jclass,
                                                                                                  jlong engine,
                                                                                                  jint model,
                                                                                                  jint mesh,
                                                                                                  jlong vertices,
                                                                                                  jint vertexCount,
                                                                                                  jlong indices,
                                                                                                  jint indexCount,
                                                                                                  jint texture,
                                                                                                  jint alpha,
                                                                                                  jint flags,
                                                                                                  jstring key) {
    jni::invokeVoid(env, "Upload instance-scene model mesh", [&] {
        const auto material = key == nullptr ? std::optional<std::string>(std::string{}) : jni::copyUtf8(env, key);
        if (!material) throw std::runtime_error("Cannot read instance-scene material key");
        instancing()
            ->engine(static_cast<uint64_t>(engine))
            ->uploadModelMesh(model, mesh, reinterpret_cast<const void *>(vertices), vertexCount,
                              reinterpret_cast<const uint32_t *>(indices), indexCount, texture, alpha, flags,
                              material->c_str());
    });
}
JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_finishModel(JNIEnv *env,
                                                                                              jclass,
                                                                                              jlong engine,
                                                                                              jint model) {
    jni::invokeVoid(env, "Finish instance-scene model",
                    [&] { instancing()->engine(static_cast<uint64_t>(engine))->finishModel(model); });
}
JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_deleteModel(JNIEnv *env,
                                                                                              jclass,
                                                                                              jlong engine,
                                                                                              jint model) {
    jni::invokeVoid(env, "Delete instance-scene model",
                    [&] { instancing()->engine(static_cast<uint64_t>(engine))->deleteModel(model); });
}
JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_updateInstance(JNIEnv *env,
                                                                                                 jclass,
                                                                                                 jlong engine,
                                                                                                 jlong id,
                                                                                                 jint model,
                                                                                                 jint adapter,
                                                                                                 jint bias,
                                                                                                 jboolean visible,
                                                                                                 jlong data,
                                                                                                 jint size,
                                                                                                 jlong pose,
                                                                                                 jlong normal,
                                                                                                 jboolean embedded) {
    jni::invokeVoid(env, "Update instance-scene instance", [&] {
        instancing()
            ->engine(static_cast<uint64_t>(engine))
            ->updateInstance(id, model, adapter, bias, visible, reinterpret_cast<const void *>(data), size,
                             reinterpret_cast<const float *>(pose), reinterpret_cast<const float *>(normal), embedded);
    });
}
JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_deleteInstance(JNIEnv *env,
                                                                                                 jclass,
                                                                                                 jlong engine,
                                                                                                 jlong id) {
    jni::invokeVoid(env, "Delete instance-scene instance",
                    [&] { instancing()->engine(static_cast<uint64_t>(engine))->deleteInstance(id); });
}

extern "C" JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_updateBoundInstances(
    JNIEnv *env, jclass, jlong engine, jlong data, jint count) {
    const bool staged = canStageInstances();
    jni::invokeVoid(
        env, "Publish bound instance updates",
        [&] {
            if (!data || count <= 0 || uint32_t(count) > mcvr::abi::BOUND_INSTANCE_BATCH_LIMIT)
                throw std::invalid_argument("Invalid bound instance update span");
            auto &renderer = Renderer::instance();
            auto world = staged ? renderer.inputWorld() : renderer.world();
            if (!world || !world->instancing()) throw std::runtime_error("Native world instancing is unavailable");
            std::vector<BoundInstance> owned(count);
            std::memcpy(owned.data(), reinterpret_cast<const void *>(data), owned.size() * sizeof(owned.front()));
            auto apply = [world, engine, rows = std::move(owned)] {
                constexpr uint32_t visible = mcvr::abi::BOUND_INSTANCE_VISIBLE;
                constexpr uint32_t embedded = mcvr::abi::BOUND_INSTANCE_EMBEDDED;
                constexpr float identityPose[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                constexpr float identityNormal[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
                auto scene = world->instancing()->engine(static_cast<uint64_t>(engine));
                for (const auto &row : rows) {
                    if (row.reserved || (row.flags & ~(visible | embedded)) || !world->spaces().contains(row.space))
                        throw std::invalid_argument("Invalid bound instance state");
                    scene->updateInstance(row.id, row.model, mcvr::abi::CANONICAL_INSTANCE_VERSION, row.bias,
                                          (row.flags & visible) != 0, &row.parameters, sizeof(row.parameters),
                                          identityPose, identityNormal, (row.flags & embedded) != 0);
                    scene->bindSpace(row.id, row.space);
                }
            };
            if (staged) {
                if (!renderer.framework()->stageWorldUpdate(std::move(apply)))
                    throw std::logic_error("Bound instance updates lost their recording slot");
            } else {
                apply();
            }
            if (mcvr::profile::enabled())
                mcvr::profile::emit(mcvr::profile::frame, 5, "instancing.bound-batch", count, staged ? 1 : 0);
        },
        staged ? jni::BoundaryPolicy::producerWorld : jni::BoundaryPolicy::normal);
}

JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_beginFrame(
    JNIEnv *env, jclass, jlong engine, jint x, jint y, jint z, jdouble ticks) {
    const bool staged = canStageInstances();
    jni::invokeVoid(
        env, "Begin instance-scene frame",
        [&] {
            const glm::ivec3 origin{x, y, z};
            auto scene = instancing(staged)->engine(static_cast<uint64_t>(engine));
            if (staged) {
                // The slot orders the clock and crumbling reset before the
                // next synchronous update or consumption by the worker.
                const bool queued = Renderer::instance().framework()->stageWorldUpdate(
                    [scene, origin, ticks] { scene->beginFrame(origin, ticks); });
                if (!queued) throw std::logic_error("Instance-scene frame input lost its recording slot");
                if (mcvr::profile::enabled())
                    mcvr::profile::emit(mcvr::profile::frame, 5, "instancing.frame-staged", 1, 0);
                return;
            }
            scene->beginFrame(origin, ticks);
        },
        staged ? jni::BoundaryPolicy::producerWorld : jni::BoundaryPolicy::normal);
}
JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_renderCrumbling(
    JNIEnv *env, jclass, jlong engine, jlong instances, jlong positions, jlong progress, jlong textures, jint count) {
    const bool staged = canStageInstances();
    jni::invokeVoid(
        env, "Prepare instance-scene crumbling",
        [&] {
            if (count < 0 || (count > 0 && (!instances || !positions || !progress || !textures)))
                throw std::invalid_argument("Invalid instance-scene crumbling span");
            auto scene = instancing(staged)->engine(static_cast<uint64_t>(engine));
            if (staged) {
                const size_t n = static_cast<size_t>(count);
                std::vector<uint64_t> instanceVec(n);
                std::vector<int64_t> positionVec(n);
                std::vector<int32_t> progressVec(n);
                std::vector<int32_t> textureVec(n);
                if (n > 0) {
                    std::memcpy(instanceVec.data(), reinterpret_cast<const void *>(instances), n * sizeof(uint64_t));
                    std::memcpy(positionVec.data(), reinterpret_cast<const void *>(positions), n * sizeof(int64_t));
                    std::memcpy(progressVec.data(), reinterpret_cast<const void *>(progress), n * sizeof(int32_t));
                    std::memcpy(textureVec.data(), reinterpret_cast<const void *>(textures), n * sizeof(int32_t));
                }
                const bool queued = Renderer::instance().framework()->stageWorldUpdate(
                    [scene, inst = std::move(instanceVec), pos = std::move(positionVec), prog = std::move(progressVec),
                     tex = std::move(textureVec), count] {
                        scene->renderCrumbling(count > 0 ? inst.data() : nullptr, count > 0 ? pos.data() : nullptr,
                                               count > 0 ? prog.data() : nullptr, count > 0 ? tex.data() : nullptr,
                                               count);
                    });
                if (!queued) throw std::logic_error("Instance-scene crumbling lost its recording slot");
                if (mcvr::profile::enabled())
                    mcvr::profile::emit(mcvr::profile::frame, 5, "instancing.crumbling-staged", count, 0);
                return;
            }
            scene->renderCrumbling(
                reinterpret_cast<const uint64_t *>(instances), reinterpret_cast<const int64_t *>(positions),
                reinterpret_cast<const int32_t *>(progress), reinterpret_cast<const int32_t *>(textures), count);
        },
        staged ? jni::BoundaryPolicy::producerWorld : jni::BoundaryPolicy::normal);
}
JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_NativeInstancingProxy_deleteEngine(JNIEnv *env,
                                                                                               jclass,
                                                                                               jlong engine) {
    jni::invokeVoid(env, "Delete instance-scene engine",
                    [&] { instancing()->deleteEngine(static_cast<uint64_t>(engine)); });
}
