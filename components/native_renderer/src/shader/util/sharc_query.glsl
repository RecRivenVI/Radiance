#ifndef SHARC_QUERY_GLSL
#define SHARC_QUERY_GLSL
#include "util/sharc_query_math.glsl"
#if RADIANCE_SHARC_HIT_QUERY
#include "util/sharc_config.glsl"
bool finishCachedSurface(inout MainRay ray, vec3 position, dvec3 camera, float transmission) {
    if ((ray.stateBits & rayCacheQueryBit) == 0u) return false;
    if (rayReceiveOnlyReceiver(ray) || transmission > 1e-6) {
        observeTransportCounter(RADIANCE_AUDIT_CACHE_MATERIAL_REJECTS);
        observeTransportCounter(RADIANCE_AUDIT_CACHE_MATERIAL_BOUNCES+min(rayBounce(ray),uint(RADIANCE_AUDIT_BOUNCES-1)));
        return false;
    }
    SharcParameters parameters = makeSharcParameters();
    vec3 worldPosition = sharcConfig.cameraPosition.w != 0.0 ?
        position + sharcConfig.cameraPosition.xyz : vec3(dvec3(position) + camera);
    uint level = HashGridGetLevel(worldPosition, parameters.gridParameters);
    float voxelSize = HashGridGetVoxelSize(level, parameters.gridParameters);
    // Thin-wall continuation has no sampled lobe footprint. At its opaque
    // endpoint, distance still gates the terminal lookup.
    uint cacheLobe = rayThinWall(ray) ? 0u : rayLobeType(ray);
    if (!sharcSegmentEligible(ray.hitT, voxelSize, ray.scatterRoughness, cacheLobe)) {
        observeTransportCounter(RADIANCE_AUDIT_CACHE_FOOTPRINT_REJECTS);
        observeTransportCounter(RADIANCE_AUDIT_CACHE_FOOTPRINT_BOUNCES+min(rayBounce(ray),uint(RADIANCE_AUDIT_BOUNCES-1)));
        return false;
    }
    ray.stateBits |= rayCacheAttemptBit;
    SharcHitData hit;
    hit.positionWorld = worldPosition;
    hit.normalWorld = ray.normal;
    vec3 cached;
    if (!SharcGetCachedRadiance(parameters, hit, cached, false)) return false;
    // Cache includes this vertex's emission and direct light. Use the arriving
    // segment weight (including medium absorption), before evaluating its BSDF.
    rayAcceptCachedRadiance(ray, cached);
    return true;
}
#else
bool finishCachedSurface(inout MainRay ray, vec3 position, dvec3 camera, float transmission) { return false; }
#endif
#endif
