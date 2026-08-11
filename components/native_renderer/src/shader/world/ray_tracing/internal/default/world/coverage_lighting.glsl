#if RADIANCE_COVERAGE_MODE == 2
void captureCoverageGuide(MainRay hit, vec3 origin, vec3 direction,
    inout ReconstructionSurface coverageGuide, inout vec4 coverageFactor) {
    if (rayShouldContinue(hit)) return;
    ReconstructionSurface guide;
    vec2 pixelCenter = vec2(RADIANCE_PIXEL.xy) + 0.5 + worldUBO.cameraJitter;
    vec3 cameraDelta = vec3(worldUBO.cameraPos.xyz - lastWorldUBO.cameraPos.xyz);
    if (hit.hitT == INF_DISTANCE) {
        guide = reconstructionSurfaceFromSky(origin + direction * 32000.0, direction,
            mat3(1), vec3(0), mat3(1), pixelCenter);
    } else {
        MaterialInfo material = rayLoadMaterial(hit);
        if (!reconstructionReusableSurface(hit.normal, material.transmission, material.roughness)) return;
        guide = reconstructionSurfaceFromHit(hit, material, origin + direction * hit.hitT, direction,
            mat3(1), vec3(0), mat3(1), vec3(0), pixelCenter, cameraDelta);
    }
    coverageGuide = guide;
    coverageFactor = vec4(reconstructionLayerFactor(guide.diffuse, guide.specular), 0.75);
}
#if !VPT_COVERAGE_BACKGROUND_READER
void captureCoverageGuide(MainRay hit, vec3 origin, vec3 direction) {
    ReconstructionSurface guide = emptyReconstructionSurface();
    vec4 factor = vec4(0);
    captureCoverageGuide(hit, origin, direction, guide, factor);
    if (!reconstructionGuideValid(guide.normalRoughness)) return;
    ivec2 pixel = ivec2(RADIANCE_PIXEL.xy);
    imageStore(transmissionGuideImage, pixel, guide.normalRoughness);
    imageStore(transmissionMotionDepthImage, pixel, guide.motionDepth);
    imageStore(reflectionGuideImage, pixel, vec4(guide.diffuse, 0));
    imageStore(reflectionMotionDepthImage, pixel, vec4(guide.specular, 0));
    imageStore(transmissionMaterialFactorImage, pixel, factor);
}
#define COVERAGE_CAPTURE_GUIDE(hit, origin, direction) captureCoverageGuide(hit, origin, direction)
#endif
#endif
#if RADIANCE_COVERAGE_MODE != 0 && !VPT_COVERAGE_BACKGROUND_READER
float completeCoverageLighting(inout MainRay rayState, inout MediumHistory mediumHistory, int isHand) {
#if SHARC_QUERY && USE_SHARC
    int debugBounceCount = 0;
    bool cacheHit = false;
#endif
    bool hasHit;
    float hitDistance, resolvedDistance;
    traceSecondary(rayState, mediumHistory, 1, isHand,
#if SHARC_QUERY && USE_SHARC
                   debugBounceCount, cacheHit,
#endif
                   hasHit, hitDistance, resolvedDistance);
    return hitDistance;
}
#include "util/coverage_raygen.glsl"
#endif
