#if RADIANCE_SER_MODE >= 3
#extension GL_EXT_shader_invocation_reorder : require
#elif RADIANCE_SER_MODE > 0
#extension GL_NV_shader_invocation_reorder : require
#endif
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_control_flow_attributes : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#ifndef USE_SHARC
#    define USE_SHARC 0
#endif

#if USE_SHARC
#    extension GL_EXT_shader_atomic_int64 : require
#    extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#    extension GL_EXT_shader_16bit_storage : enable
#endif

#ifndef SHARC_UPDATE
#    define SHARC_UPDATE 0
#endif
#ifndef SHARC_QUERY
#    define SHARC_QUERY 0
#endif
#ifndef VPT_CLOUD_MODE
#    define VPT_CLOUD_MODE 1u
#endif
#ifndef VPT_CAPTURE_VOLUMETRIC_CLOUD_INDIRECT
#    define VPT_CAPTURE_VOLUMETRIC_CLOUD_INDIRECT 1
#endif
#if USE_SHARC
#    define SHARC_ENABLE_GLSL 1
#    define SHARC_ENABLE_64_BIT_ATOMICS 1
#endif

#include "common/shared.hpp"
#include "util/disney.glsl"
#include "util/dielectric.glsl"
#include "util/camera_ray.glsl"
#include "util/reconstruction_material.glsl"
#include "util/reconstruction_guides.glsl"
#include "util/labpbr.glsl"
#include "util/random.glsl"
#include "util/ray_cone.glsl"
#include "util/ray.glsl"
#include "util/util.glsl"
#include "common/constants.glsl"
#include "util/sharc_config.glsl"

layout(set = 5, binding = 0) uniform sampler2D transLUT;
layout(set = 5, binding = 2) uniform samplerCube skyFull;

layout(set = 1, binding = 0) uniform accelerationStructureEXT topLevelAS;

layout(set = 1, binding = 1) readonly buffer BLASOffsets {
    uint offsets[];
}
blasOffsets;

layout(set = 2, binding = 0) uniform WorldUniform {
    WorldUBO worldUBO;
};

layout(set = 2, binding = 1) uniform LastWorldUniform {
    WorldUBO lastWorldUBO;
};

layout(set = 2, binding = 2) uniform SkyUniform {
    SkyUBO skyUBO;
};

#include "common/celestial.glsl"
#include "common/volumetric_cloud.glsl"

layout(set = 3, binding = 0, rgba16f) uniform image2D outputImage;
layout(set = 3, binding = 1, rgba8) uniform image2D diffuseAlbedoImage;
layout(set = 3, binding = 2, rgba8) uniform image2D specularAlbedoImage;
layout(set = 3, binding = 3, rgba16f) uniform image2D normalRoughnessImage;
layout(set = 3, binding = 4, rg16f) uniform image2D motionVectorImage;
layout(set = 3, binding = 5, r16f) uniform image2D linearDepthImage;
layout(set = 3, binding = 6, r16f) uniform image2D specularHitDepthImage;
layout(set = 3, binding = 7, r16f) uniform image2D firstHitDepthImage;
layout(set = 3, binding = 8, rgba16f) uniform image2D firstHitDiffuseDirectLightImage;
layout(set = 3, binding = 9, rgba16f) uniform image2D firstHitDiffuseIndirectLightImage;
layout(set = 3, binding = 10, rgba16f) uniform image2D firstHitSpecularImage;
layout(set = 3, binding = 11, rgba16f) uniform image2D firstHitClearImage;
layout(set = 3, binding = 12, rgba16f) uniform image2D firstHitBaseEmissionImage;
layout(set = 3, binding = 13, rgba16f) uniform image2D fogImage;
layout(set = 3, binding = 14, rgba16f) uniform image2D firstHitRefractionImage;
layout(set = 3, binding = 15, rgba16f) uniform image2D reflectionGuideImage;
layout(set = 3, binding = 16, rgba16f) uniform image2D reflectionMotionDepthImage;
layout(set = 3, binding = 17, rgba16f) uniform image2D transmissionGuideImage;
layout(set = 3, binding = 18, rgba16f) uniform image2D transmissionMotionDepthImage;
layout(set = 3, binding = 19, rgba8) uniform image2D reflectionMaterialFactorImage;
layout(set = 3, binding = 20, rgba8) uniform image2D transmissionMaterialFactorImage;
layout(set = 5, binding = 32, r16f) uniform image2D postStarCloudTransmittanceImage;



layout(location = 0) rayPayloadEXT MainRay mainRay;
layout(location = 1) rayPayloadEXT ShadowRay shadowRay;
layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(set=1,binding=2) readonly buffer IndexBufferAddr { uint64_t addrs[]; } indexBufferAddrs;
layout(std430,buffer_reference,buffer_reference_align=8) readonly buffer IndexBuffer { uint indices[]; } indexBuffer;
layout(set=1,binding=7) readonly buffer TextureMappingBuffer { TextureMapping mapping; };
#include "util/medium_boundary_trace.glsl"

#ifndef VPT_OUTPUT_WRITE_MASK
#define VPT_OUTPUT_WRITE_MASK 0
#endif
#if VPT_OUTPUT_WRITE_MASK
layout(push_constant) uniform WorldOutputWriteMask { uint outputWriteMask; };
#endif

bool exportOutput(uint index) {
#if VPT_OUTPUT_WRITE_MASK
    return (outputWriteMask & (1u << index)) != 0u;
#else
    // Legacy supplies an opt-out mask in the recording slot's world uniform data.
    return (uint(worldUBO.chunkStorageSectionPos.w) & (1u << index)) == 0u;
#endif
}

const uint VPT_WORLD_MISS_INDEX = 1u;
const uint VPT_HAND_MISS_INDEX = 2u;
const uint VPT_WORLD_NO_VOLUMETRIC_MISS_INDEX = 3u;

#include "util/imaging_trace.glsl"
#include "util/sharc_query_math.glsl"



#if (SHARC_QUERY || SHARC_UPDATE) && USE_SHARC && MCVR_SHARC_AUDIT
layout(std430, buffer_reference, buffer_reference_align = 4) buffer SharcAuditCounters { uint values[]; };
void observeSharc(uint index) {
    if ((gl_LaunchIDEXT.x & 15u) != 0u || (gl_LaunchIDEXT.y & 15u) != 0u) return;
    uint64_t address = uint64_t(sharcConfig.auditAddress.x) | (uint64_t(sharcConfig.auditAddress.y) << 32);
    if (address != uint64_t(0)) atomicAdd(SharcAuditCounters(address).values[index],1u);
}
#else
#define observeSharc(index)
#endif

struct FirstHitPayload {
    bool hitSky;
    float surfaceDepth;
    float viewDepth;
    float firstHitLinearDepth;
    float tracedDistance;
    int startBounce;
    vec3 incomingDirection;
    vec3 outgoingDirection;
    vec3 normal;
    vec3 worldPos;
    vec3 crumbling;
};

void initMainRay(vec3 origin, vec3 direction, uint seed, float coneSpread, vec2 samplingResolution, out MainRay ray) {
    ray.origin = origin;
    ray.hitT = 0.0;
    ray.direction = direction;
    ray.seed = xxhash32(uvec3(gl_LaunchIDEXT.x, gl_LaunchIDEXT.y, seed));
    ray.radiance = vec3(0.0);
    ray.coneWidth = 0.0;
    if (abs(worldUBO.cameraProjMat[3][3]) > 0.5) {
        // SHARC dispatch is downsampled; the ray still samples the full input image.
        ray.coneWidth = max(1.0 / (abs(worldUBO.cameraProjMat[0][0]) * samplingResolution.x),
                            1.0 / (abs(worldUBO.cameraProjMat[1][1]) * samplingResolution.y));
        coneSpread = 0.0;
    }
    ray.throughput = vec3(1.0);
    ray.coneSpread = coneSpread;
    ray.stateBits = 0u;
    ray.mediumState = 0u;
    raySetBounce(ray, 0u);
    raySetDirectImage(ray, true);
    raySetStop(ray, false);
    raySetContinue(ray, false);
    raySetNoisy(ray, false);
    raySetSkipFog(ray, false);
    ray.prevScenePos = vec3(0.0);
    ray.hasPrevScenePos = 0u;
    ray.normal = vec3(0.0);
    raySetLobeType(ray, 0u);
    ray.directLightRadiance = vec3(0.0);
    ray.pad0 = 0u;
    ray.scatterRoughness = 0.0;
    rayInitializeMedium(ray, skyUBO.cameraSubmersionType == 1u ? 1.333 : 1.0);
    initializeCameraMedium(ray, skyUBO);
}

void resetMainRay(inout MainRay ray, int bounce) {
    ray.stateBits &= ~(rayCoverageHitBit | rayCacheQueryBit | rayCacheAttemptBit | rayCacheHitBit | rayCacheTransparentBit | rayTerminalBit);
    raySetBounce(ray, uint(bounce));
    ray.hitT = 0.0;
    raySetStop(ray, false);
    raySetContinue(ray, false);
    raySetNoisy(ray, false);
    raySetSkipFog(ray, false);
    ray.prevScenePos = vec3(0.0);
    ray.hasPrevScenePos = 0u;
    ray.normal = vec3(0.0);
    raySetLobeType(ray, 0u);
    ray.directLightRadiance = vec3(0.0);
    ray.pad0 = 0u;
}

void preparePrimary(int step, int isHand, uint purpose, bool receiveOnlyReceiver, out float len, out uint mask, out uint missId) {
    len = isHand != 0 && step == 0 ? 10.0 : (step > 1 ? 384.0 : 1000.0);
    mask = receiverQueryMask(purpose, worldUBO.isFirstPerson > 0, receiveOnlyReceiver);
    if (step == 0) mask = isHand != 0 ? queryReceiveOnly : mask & ~queryReceiveOnly;
    missId = isHand != 0 && step == 0 ? VPT_HAND_MISS_INDEX :
        (step == 0 ? VPT_WORLD_MISS_INDEX : VPT_WORLD_NO_VOLUMETRIC_MISS_INDEX);
}

void prepareSecondary(int bounce, uint purpose, int isHand, bool receiveOnlyReceiver, out float len, out uint mask) {
    len = bounce > 1 ? 384.0 : 1000.0;
    mask = receiverQueryMask(purpose, worldUBO.isFirstPerson > 0, receiveOnlyReceiver);
}
