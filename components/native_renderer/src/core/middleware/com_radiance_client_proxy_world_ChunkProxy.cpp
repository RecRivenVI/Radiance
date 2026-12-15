#include "core/render/primary_relocations.hpp"
#include "core/render/chunk_trace.hpp"
#include "core/world_pipeline/section_admission.hpp"
#include "com_radiance_client_proxy_world_ChunkProxy.h"
#include <glm/gtc/type_ptr.hpp>

#include "core/diagnostics/frame_profile.hpp"
#include "core/render/chunks.hpp"
#include "core/render/renderer.hpp"
#include "core/render/render_framework.hpp"
#include "core/middleware/jni_exception.hpp"

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {
std::shared_ptr<Chunks> handoffInput() {
    return Renderer::instance().sectionInput();
}

} // namespace

extern "C" JNIEXPORT jlong JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_beginHandoffNative(JNIEnv *env,
                                                                                                      jclass) {
    return jni::invoke<jlong>(
        env, "Begin section handoff", 0,
        [&]() -> jlong {
            auto chunks = handoffInput();
            if (!chunks) throw std::logic_error("Section handoff without a world");
            return chunks->beginHandoff();
        },
        jni::BoundaryPolicy::frameHandoff);
}
extern "C" JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_holdHandoffNative(JNIEnv *env,
                                                                                                    jclass,
                                                                                                    jlong token,
                                                                                                    jlong section) {
    jni::invokeVoid(
        env, "Hold section publication",
        [&] {
            if (auto chunks = handoffInput()) chunks->holdHandoff(token, section);
        },
        jni::BoundaryPolicy::frameHandoff);
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_holdChangedHandoffNative(
    JNIEnv *env, jclass, jlong token, jlong section, jlong removalVersion) {
    return jni::invoke<jboolean>(
        env, "Hold changed published section", false,
        [&]() -> jboolean {
            auto chunks = handoffInput();
            return chunks && chunks->holdChangedHandoff(token, section, removalVersion);
        },
        jni::BoundaryPolicy::frameHandoff);
}
extern "C" JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_sealHandoffNative(JNIEnv *env,
                                                                                                    jclass,
                                                                                                    jlong token) {
    jni::invokeVoid(
        env, "Seal section handoff",
        [&] {
            if (auto chunks = handoffInput()) chunks->sealHandoff(token);
        },
        jni::BoundaryPolicy::frameHandoff);
}
extern "C" JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_joinHandoffNative(JNIEnv *env,
                                                                                                    jclass,
                                                                                                    jlong token,
                                                                                                    jlong other) {
    jni::invokeVoid(
        env, "Join related section handoffs",
        [&] {
            if (auto chunks = handoffInput()) chunks->joinHandoff(token, other);
        },
        jni::BoundaryPolicy::frameHandoff);
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_commitHandoffNative(JNIEnv *env,
                                                                                                          jclass,
                                                                                                          jlong token) {
    const auto inspected = jni::invoke<std::optional<bool>>(
        env, "Inspect section handoff readiness", std::nullopt,
        [&]() -> std::optional<bool> {
            auto chunks = handoffInput();
            return chunks ? chunks->commitHandoffWithoutPublication(token) : std::optional(false);
        },
        jni::BoundaryPolicy::frameHandoff);
    if (env->ExceptionCheck()) return JNI_FALSE;
    if (inspected) {
        if (mcvr::profile::flowAuditEnabled())
            mcvr::profile::emit(mcvr::profile::frame, 5, "chunk.handoff-no-publication", 1, 0);
        return *inspected ? JNI_TRUE : JNI_FALSE;
    }

    return jni::invoke<jboolean>(env, "Commit ready section handoff", JNI_FALSE, [&]() -> jboolean {
        auto world = Renderer::instance().world();
        return world && world->chunks()->commitHandoff(token);
    });
}
extern "C" JNIEXPORT jstring JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_handoffStatusNative(JNIEnv *env,
                                                                                                         jclass,
                                                                                                         jlong token) {
    return jni::invoke<jstring>(
        env, "Inspect section handoff", nullptr,
        [&]() -> jstring {
            auto chunks = handoffInput();
            auto status = chunks ? chunks->handoffStatus(token) : "world-unloaded";
            return env->NewStringUTF(status.c_str());
        },
        jni::BoundaryPolicy::frameHandoff);
}
extern "C" JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_closeHandoffNative(JNIEnv *env,
                                                                                                     jclass,
                                                                                                     jlong token) {
    const bool closed = jni::invoke<bool>(
        env, "Close section handoff without publication", false,
        [&] {
            auto chunks = handoffInput();
            return !chunks || chunks->closeHandoffWithoutPublication(token);
        },
        jni::BoundaryPolicy::frameHandoff);
    if (closed || env->ExceptionCheck()) return;

    jni::invokeVoid(env, "Close section handoff", [&] {
        if (auto world = Renderer::instance().world()) world->chunks()->closeHandoff(token);
    });
}

extern "C" JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_bindExternalSectionNative(
    JNIEnv *env, jclass, jlong id, jlong space, jdoubleArray matrix) {
    jni::invokeVoid(env, "Bind section to source space", [&] {
        if (!matrix || env->GetArrayLength(matrix) != 16) throw std::invalid_argument("Invalid section pose span");
        double data[16];
        env->GetDoubleArrayRegion(matrix, 0, 16, data);
        if (env->ExceptionCheck()) return;
        auto world = Renderer::instance().world();
        if (!world || !world->spaces().contains(space)) throw std::invalid_argument("Unknown section space");
        auto local = glm::make_mat4(data);
        for (double v : data)
            if (!std::isfinite(v)) throw std::invalid_argument("Non-finite section pose");
        world->chunks()->bindExternalChunkSpace(id, space, local);
    });
}


JNIEXPORT jlong JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_advanceBuildsNative(JNIEnv *env, jclass) {
    return jni::invoke<jlong>(
        env, "Read published section admission budget", 0,
        [] { return static_cast<jlong>(mcvr::world::sectionBacklog()); }, jni::BoundaryPolicy::frameHandoff);
}

JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_initNative(
    JNIEnv *env, jclass, jint chunkNum, jint sizeX, jint sizeY, jint sizeZ, jint bottomSectionCoord) {
    jni::invokeVoid(env, "Initialize chunk storage", [&] {
        auto world = Renderer::instance().world();
        if (world != nullptr) {
            world->chunks()->reset(chunkNum, sizeX, sizeY, sizeZ, bottomSectionCoord);
            mcvr::world::publishSectionBacklog(0, 0);
        }
    });
}

JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_releaseSceneNative(JNIEnv *env, jclass) {
    jni::invokeVoid(env, "Release world scene", [&] {
        auto world = Renderer::instance().world();
        if (world != nullptr) world->releaseScene();
    });
}

JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_updateSectionPosNative(
    JNIEnv *env, jclass, jint sectionX, jint sectionY, jint sectionZ) {
    jni::invokeVoid(
        env, "Update section storage position",
        [&] {
            auto &renderer = Renderer::instance();

            if (auto chunks = renderer.sectionInput())
                chunks->setChunkStorageSectionPos(glm::ivec3(sectionX, sectionY, sectionZ));
        },
        jni::BoundaryPolicy::frameHandoff);
}

JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_rebuildSingle(JNIEnv *env,
                                                                                     jclass,
                                                                                     jint originX,
                                                                                     jint originY,
                                                                                     jint originZ,
                                                                                     jlong index,
                                                                                     jlong generation,
                                                                                     jint geometryCount,
                                                                                     jlong geometryTypes,
                                                                                     jlong geometryGroupNames,
                                                                                     jlong geometryMaterialFlags,
                                                                                     jlong geometryTextures,
                                                                                     jlong vertexFormats,
                                                                                     jlong vertexCounts,
                                                                                     jlong vertexAddrs,
                                                                                     jint priority,
                                                                                     jboolean collectEmission) {
    jni::invokeVoid(
        env, "Queue chunk rebuild",
        [&] {
            if (priority < 0 || priority > 1) throw std::invalid_argument("Chunk priority outside [0,1]");
            auto &renderer = Renderer::instance();
            auto chunks = renderer.sectionInput();
            if (!chunks) return;
            chunks->queueChunkBuild(ChunkBuildTask{
                .x = originX,
                .y = originY,
                .z = originZ,
                .id = index,
                .generation = generation,
                .geometryCount = geometryCount,
                .geometryTypes = reinterpret_cast<int *>(geometryTypes),
                .geometryGroupNames = reinterpret_cast<const char **>(geometryGroupNames),
                .geometryMaterialFlags = reinterpret_cast<int *>(geometryMaterialFlags),
                .geometryTextures = reinterpret_cast<int *>(geometryTextures),
                .vertexFormats = reinterpret_cast<int *>(vertexFormats),
                .vertexCounts = reinterpret_cast<int *>(vertexCounts),
                .vertices = reinterpret_cast<vk::VertexFormat::PBRVertex **>(vertexAddrs),
                .priority = priority,
                .collectEmission = static_cast<bool>(collectEmission),
            });
        },
        jni::BoundaryPolicy::frameHandoff);
}

JNIEXPORT jlong JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_allocateExternalChunkNative(JNIEnv *env,
                                                                                                    jclass) {
    return jni::invoke<jlong>(env, "JNI com.radiance.client.proxy.world.ChunkProxy.allocateExternalChunkNative", 0,
                              [&]() -> jlong {
                                  auto world = Renderer::instance().world();
                                  if (world == nullptr) return -1;
                                  return world->chunks()->allocateExternalChunk();
                              });
}

JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_releaseExternalChunkNative(JNIEnv *env,
                                                                                                  jclass,
                                                                                                  jlong index) {
    jni::invokeVoid(env, "JNI com.radiance.client.proxy.world.ChunkProxy.releaseExternalChunkNative", [&] {
        auto world = Renderer::instance().world();
        if (world == nullptr) return;
        world->chunks()->releaseExternalChunk(index);
    });
}

JNIEXPORT jboolean JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_isChunkReady(JNIEnv *env, jclass, jlong id) {
    return jni::invoke<jboolean>(
        env, "JNI com.radiance.client.proxy.world.ChunkProxy.isChunkReady", JNI_FALSE,
        [&]() -> jboolean {
            const auto chunks = handoffInput();
            return chunks && chunks->isChunkReady(id);
        },
        jni::BoundaryPolicy::frameHandoff);
}

JNIEXPORT jint JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_countReadyChunksNative(JNIEnv *env, jclass) {
    return jni::invoke<jint>(
        env, "JNI com.radiance.client.proxy.world.ChunkProxy.countReadyChunksNative", 0,
        [&]() -> jint {
            auto chunks = handoffInput();
            return chunks ? static_cast<jint>(chunks->countReadyPrimaryChunks()) : 0;
        },
        jni::BoundaryPolicy::frameHandoff);
}

JNIEXPORT jstring JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_performanceSnapshotNative(JNIEnv *env,
                                                                                                    jclass) {
    return jni::invoke<jstring>(
        env, "JNI com.radiance.client.proxy.world.ChunkProxy.performanceSnapshotNative", nullptr,
        [&]() -> jstring {
            auto chunks = handoffInput();
            return chunks ? env->NewStringUTF(chunks->performanceSnapshot().c_str()) : env->NewStringUTF("");
        },
        jni::BoundaryPolicy::frameHandoff);
}

JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_markChunkDirtyNative(JNIEnv *env,
                                                                                            jclass,
                                                                                            jlong index,
                                                                                            jlong generation) {
    jni::invokeVoid(
        env, "Invalidate pending section input",
        [&] {
            if (auto chunks = Renderer::instance().sectionInput()) chunks->markChunkDirty(index, generation);
        },
        jni::BoundaryPolicy::frameHandoff);
}

extern "C" JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_relocateBatch(JNIEnv *env,
                                                                                                jclass,
                                                                                                jlongArray records) {
    std::vector<mcvr::PrimaryRelocation> pending;
    jni::invokeVoid(
        env, "Stage primary section relocation batch",
        [&] {
            if (!records) throw std::invalid_argument("Null primary relocation records");
            std::vector<jlong> words(size_t(env->GetArrayLength(records)));
            if (words.empty()) return;
            env->GetLongArrayRegion(records, 0, jsize(words.size()), words.data());
            if (env->ExceptionCheck()) return;
            const auto decoded = mcvr::decodePrimaryRelocations(std::span(words));
            pending.reserve(decoded.size());
            auto &renderer = Renderer::instance();
            auto chunks = renderer.sectionInput();
            if (!chunks) return;
            auto *slot = renderer.framework() ? renderer.framework()->producerWorldInput() : nullptr;
            for (const auto &row : decoded) {
                const glm::ivec3 origin(row.origin[0], row.origin[1], row.origin[2]);
                if (chunks->settleUnpublishedPrimary(row.index, row.generation, origin)) continue;
                if (slot && chunks->stagePrimaryRelocation(*slot, row.index, row.generation, origin)) continue;
                pending.push_back(row);
            }
        },
        jni::BoundaryPolicy::frameHandoff);
    if (pending.empty() || env->ExceptionCheck()) return;
    jni::invokeVoid(env, "Publish primary section relocation batch", [&] {
        auto world = Renderer::instance().world();
        if (!world) return;
        for (const auto &row : pending)
            world->chunks()->relocateChunk(row.index, row.origin[0], row.origin[1], row.origin[2], row.generation);
    });
}

JNIEXPORT void JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_invalidateSingle(JNIEnv *env,
                                                                                        jclass,
                                                                                        jlong index,
                                                                                        jlong generation) {
    const auto handled = jni::invoke<bool>(
        env, "Settle unpublished primary section input", false,
        [&] {
            auto chunks = Renderer::instance().sectionInput();
            return !chunks || chunks->settleUnpublishedPrimary(index, generation);
        },
        jni::BoundaryPolicy::frameHandoff);
    if (handled || env->ExceptionCheck()) return;

    jni::invokeVoid(
        env, "JNI com.radiance.client.proxy.world.ChunkProxy.invalidateSingle",
        [&] {
            auto &renderer = Renderer::instance();
            auto world = renderer.inputWorld();
            if (!world) return;
            auto chunks = world->chunks();
            if (!renderer.framework()->stageWorldUpdate(
                    [chunks, index, generation] { chunks->invalidateChunk(index, generation); }))
                chunks->invalidateChunk(index, generation);
        },
        jni::BoundaryPolicy::producerWorld);
}

JNIEXPORT jstring JNICALL Java_com_radiance_client_proxy_world_ChunkProxy_drainUpdateTraceNative(JNIEnv *env, jclass) {
    return jni::invoke<jstring>(
        env, "Read chunk update trace", nullptr,
        [&]() -> jstring {
            auto data = mcvr::chunkTrace::drain();
            return env->NewStringUTF(data.c_str());
        },
        jni::BoundaryPolicy::allowAfterFatal);
}
