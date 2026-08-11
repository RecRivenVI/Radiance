#include "com_radiance_api_render_internal_SpaceSceneNative.h"
#include "core/middleware/jni_exception.hpp"
#include "core/render/renderer.hpp"
#include "core/render/world.hpp"
#include "core/render/chunks.hpp"
#include <glm/gtc/type_ptr.hpp>

namespace {
struct SpacePoseRow {
    uint64_t id, parentId;
    double pose[16];
    float normal[9];
    uint32_t reserved;
};
static_assert(sizeof(SpacePoseRow) == 184 && offsetof(SpacePoseRow, normal) == 144);

void putSpacePoses(uint64_t address, int32_t count) {
    if (count < 0 || count > 65536 || (count && (!address || address % alignof(SpacePoseRow))))
        throw std::invalid_argument("Invalid scene-space batch");
    if (!count) return;
    auto world = Renderer::instance().inputWorld();
    if (!world) throw std::logic_error("Scene-space batch without world");
    const auto *bytes = reinterpret_cast<const std::byte *>(address);
    for (int32_t i = 0; i < count; ++i) {
        SpacePoseRow row;
        std::memcpy(&row, bytes + i * sizeof(row), sizeof(row));
        // Creation is synchronous. A batch can only mutate a still-live source.
        if (!row.id || !world->spaces().contains(row.id) || !world->spaces().contains(row.parentId)) continue;
        world->spaces().put(row.id, row.parentId, {glm::make_mat4(row.pose), glm::make_mat3(row.normal)});
    }
}
} // namespace


extern "C" JNIEXPORT void JNICALL Java_com_radiance_api_render_internal_SpaceSceneNative_putBatch(JNIEnv *env,
                                                                                                  jclass,
                                                                                                  jlong address,
                                                                                                  jint count) {
    jni::invokeVoid(
        env, "Submit scene-space poses", [&] { putSpacePoses(address, count); }, jni::BoundaryPolicy::producerWorld);
}

extern "C" JNIEXPORT void JNICALL
Java_com_radiance_api_render_internal_SpaceSceneNative_waterVolume(JNIEnv *env,
                                                                   jclass,
                                                                   jlong id,
                                                                   jlong parent,
                                                                   jdouble x,
                                                                   jdouble y,
                                                                   jdouble z,
                                                                   jint width,
                                                                   jint height,
                                                                   jint depth,
                                                                   jintArray occupancy) {
    jni::invokeVoid(
        env, "Update water occupancy volume",
        [&] {
            auto world = Renderer::instance().inputWorld();
            if (!occupancy) {
                if (world) world->spaces().removeWaterVolume(id);
                return;
            }
            if (!world) throw std::logic_error("Water occupancy without world");
            const uint64_t plane = uint64_t(width) * uint64_t(height);
            const auto size = env->GetArrayLength(occupancy);
            if (width <= 0 || height <= 0 || depth <= 0 || plane > UINT32_MAX / uint64_t(depth) ||
                uint64_t(size) != (plane * uint64_t(depth) + 31) / 32)
                throw std::invalid_argument("Invalid water occupancy dimensions");
            std::vector<jint> words(size);
            env->GetIntArrayRegion(occupancy, 0, size, words.data());
            if (env->ExceptionCheck()) return;
            world->spaces().putWaterVolume(id, {uint64_t(parent),
                                                {x, y, z},
                                                {uint32_t(width), uint32_t(height), uint32_t(depth)},
                                                {words.begin(), words.end()}});
        },
        jni::BoundaryPolicy::producerWorld);
}

extern "C" JNIEXPORT void JNICALL Java_com_radiance_api_render_internal_SpaceSceneNative_sectionColour(
    JNIEnv *env, jclass, jlong id, jfloatArray plane, jfloatArray target) {
    jni::invokeVoid(
        env, "Update section colour gradient",
        [&] {
            if (!plane || !target || env->GetArrayLength(plane) != 4 || env->GetArrayLength(target) != 4)
                throw std::invalid_argument("Invalid section colour span");
            float p[4], t[4];
            env->GetFloatArrayRegion(plane, 0, 4, p);
            env->GetFloatArrayRegion(target, 0, 4, t);
            if (env->ExceptionCheck()) return;
            auto world = Renderer::instance().inputWorld();
            if (!world) throw std::logic_error("Section colour without world");
            world->spaces().sectionColour(id, {glm::make_vec4(p), glm::make_vec4(t)});
        },
        jni::BoundaryPolicy::producerWorld);
}

extern "C" JNIEXPORT void JNICALL Java_com_radiance_api_render_internal_SpaceSceneNative_put(
    JNIEnv *env, jclass, jlong id, jlong parent, jdoubleArray matrix, jfloatArray normal) {
    jni::invokeVoid(
        env, "Update source-owned scene space",
        [&] {
            if (!matrix || !normal || env->GetArrayLength(matrix) != 16 || env->GetArrayLength(normal) != 9)
                throw std::invalid_argument("Invalid scene space matrix span");
            double poseData[16];
            float normalData[9];
            env->GetDoubleArrayRegion(matrix, 0, 16, poseData);
            env->GetFloatArrayRegion(normal, 0, 9, normalData);
            if (env->ExceptionCheck()) return;
            auto world = Renderer::instance().inputWorld();
            if (!world) throw std::logic_error("Scene space update without world");
            world->spaces().put(id, parent, {glm::make_mat4(poseData), glm::make_mat3(normalData)});
        },
        jni::BoundaryPolicy::producerWorld);
}

extern "C" JNIEXPORT void JNICALL Java_com_radiance_api_render_internal_SpaceSceneNative_remove(JNIEnv *env,
                                                                                                jclass,
                                                                                                jlong id) {
    jni::invokeVoid(env, "Retire source-owned scene space", [&] {
        if (auto world = Renderer::instance().world()) {
            std::optional<mcvr::scene::SpacePose> pose;
            if (id && world->spaces().contains(id)) pose = world->spaces().at(id);
            world->spaces().remove(id);
            if (pose) world->chunks()->retireHeldSpace(id, *pose);
        }
    });
}

extern "C" JNIEXPORT void JNICALL Java_com_radiance_api_render_internal_SpaceSceneNative_motion(JNIEnv *env,
                                                                                                jclass,
                                                                                                jlong id,
                                                                                                jlong parent,
                                                                                                jdoubleArray before,
                                                                                                jdoubleArray after,
                                                                                                jdouble start,
                                                                                                jdouble end,
                                                                                                jdouble time) {
    jni::invokeVoid(
        env, "Set source pose endpoints",
        [&] {
            if (!before || !after || env->GetArrayLength(before) != 10 || env->GetArrayLength(after) != 10)
                throw std::invalid_argument("Invalid source endpoint spans");
            double first[10], last[10];
            env->GetDoubleArrayRegion(before, 0, 10, first);
            env->GetDoubleArrayRegion(after, 0, 10, last);
            if (env->ExceptionCheck()) return;
            auto world = Renderer::instance().inputWorld();
            if (!world) throw std::logic_error("Source pose without world");
            world->spaces().motion(
                id, parent,
                {mcvr::scene::PoseEndpoint::decode(first), mcvr::scene::PoseEndpoint::decode(last), start, end}, time);
        },
        jni::BoundaryPolicy::producerWorld);
}

extern "C" JNIEXPORT void JNICALL Java_com_radiance_api_render_internal_SpaceSceneNative_sample(JNIEnv *env,
                                                                                                jclass,
                                                                                                jlong id,
                                                                                                jdouble time) {
    jni::invokeVoid(
        env, "Sample source pose",
        [&] {
            auto world = Renderer::instance().inputWorld();
            if (!world) throw std::logic_error("Source pose without world");
            world->spaces().sample(id, time);
        },
        jni::BoundaryPolicy::producerWorld);
}

extern "C" JNIEXPORT void JNICALL Java_com_radiance_api_render_internal_SpaceSceneNative_lighting(
    JNIEnv *env, jclass, jlong id, jint scene, jfloat sky, jdoubleArray matrix) {
    jni::invokeVoid(
        env, "Update spatial lighting inheritance",
        [&] {
            if (!matrix || env->GetArrayLength(matrix) != 16) throw std::invalid_argument("Invalid lighting pose span");
            double data[16];
            env->GetDoubleArrayRegion(matrix, 0, 16, data);
            if (env->ExceptionCheck()) return;
            auto world = Renderer::instance().inputWorld();
            if (!world) throw std::logic_error("Lighting space without world");
            world->spaces().lighting(id, {true, scene, sky, glm::make_mat4(data)});
        },
        jni::BoundaryPolicy::producerWorld);
}
