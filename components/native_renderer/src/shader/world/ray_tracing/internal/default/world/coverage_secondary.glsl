#include "surface_work_input.glsl"
#include "coverage_secondary_work.glsl"
#include "world_secondary.glsl"

void main() {
    if (!surfaceWorkActive()) return;
    SurfaceWorkEntry work = currentSurfaceWork();
    uint pixelIndex = work.pixelAndFlags & surfacePixelMask;
    coveragePixel = surfaceWorkImagePixel(pixelIndex);
    ivec2 pixel = ivec2(coveragePixel.xy);
    SurfaceSeed seed = surfaceSeeds.entries[pixelIndex];
    observeTransportCounter(RADIANCE_AUDIT_COVERAGE_JOBS);
    if ((seed.normalsAndFlags.y & coverageContinuationBit) == 0u) return;
    observeTransportCounter(RADIANCE_AUDIT_COVERAGE_CONTINUATIONS);

    MediumHistory history;
    MainRay ray = decodeCoverageContinuation(seed, history);
    bool hasHit;
    float hitDistance, resolvedDistance;
#if SHARC_QUERY && USE_SHARC
    int debugBounceCount = 0;
    bool cacheHit = false;
#endif
    traceSecondary(ray, history, 1, surfaceWorkHand(work),
#if SHARC_QUERY && USE_SHARC
        debugBounceCount, cacheHit,
#endif
        hasHit, hitDistance, resolvedDistance);

    vec3 lighting = seed.albedoOrForeground.w * ray.radiance;
    vec4 refraction = imageLoad(firstHitRefractionImage, pixel);
    imageStore(firstHitRefractionImage, pixel, vec4(refraction.rgb + lighting, refraction.w));
    vec3 radiance = imageLoad(outputImage, pixel).rgb + lighting;
    bvec3 invalid = bvec3(isnan(radiance.x) || isinf(radiance.x),
        isnan(radiance.y) || isinf(radiance.y), isnan(radiance.z) || isinf(radiance.z));
    imageStore(outputImage, pixel, vec4(mix(radiance, vec3(0), invalid), 1.0));
    if (exportOutput(18u)) {
        vec4 motionDepth = imageLoad(transmissionMotionDepthImage, pixel);
        imageStore(transmissionMotionDepthImage, pixel, vec4(motionDepth.xyz, hitDistance));
    }
}
