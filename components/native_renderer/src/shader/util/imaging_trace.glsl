#ifndef IMAGING_TRACE_GLSL
#define IMAGING_TRACE_GLSL
#include "util/rt_pixel.glsl"
#include "util/imaging_distance.glsl"
float imagingTraceLimitAt(uvec2 pixel, bool direct, vec3 origin, vec3 direction, float transportLimit) {
    if (worldUBO.uiPrimaryOwner != 0u) return transportLimit;
    uint sampleBits = xxhash32(uvec3(pixel, worldUBO.seed ^ 0x714f2a91u));
    float sampleValue = float(sampleBits >> 8u) * (1.0 / 16777216.0);
    return imagingDistanceLimit(direct, origin, direction,
        worldUBO.cameraViewMatInv[3].xyz, worldUBO.fadeStart, worldUBO.fadeEnd,
        sampleValue, transportLimit);
}
#ifndef RADIANCE_COMPUTE_PRIMARY
float imagingTraceLimit(MainRay ray, float transportLimit) {
    return imagingTraceLimitAt(RADIANCE_PIXEL.xy, rayDirectImage(ray), ray.origin, ray.direction, transportLimit);
}
#endif
#endif
