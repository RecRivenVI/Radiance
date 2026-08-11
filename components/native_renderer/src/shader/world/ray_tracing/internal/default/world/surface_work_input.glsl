#include "util/optical_guide_work.glsl"

#include "surface_seed.glsl"

uint surfaceSeedIndex(ivec2 pixel) {
    return uint(pixel.x) + uint(pixel.y) * RADIANCE_IMAGE_SIZE.x;
}

uint packSurfaceNormal(vec3 normal) {
    vec3 n = normal / max(dot(abs(normal), vec3(1)), 1e-20);
    vec2 folded = (1.0 - abs(n.yx)) * mix(vec2(-1), vec2(1), greaterThanEqual(n.xy, vec2(0)));
    return packSnorm2x16(n.z < 0 ? folded : n.xy);
}

vec3 unpackSurfaceNormal(uint bits) {
    vec2 n = unpackSnorm2x16(bits);
    vec3 normal = vec3(n, 1.0 - abs(n.x) - abs(n.y));
    normal.xy -= clamp(-normal.z, 0.0, 1.0) *
        mix(vec2(-1), vec2(1), greaterThanEqual(n, vec2(0)));
    return normalize(normal);
}

#if MCVR_SHARC_AUDIT && (USE_SHARC || VPT_SPARSE_GUIDE_READER)
layout(std430, buffer_reference, buffer_reference_align = 4) buffer SurfaceWorkAudit { uint values[]; };
void observeSurfaceWork(uint event, uint value) {
    uint64_t address = uint64_t(sharcConfig.auditAddress.x) | (uint64_t(sharcConfig.auditAddress.y) << 32);
    if (address != uint64_t(0) && value != 0u) atomicAdd(SurfaceWorkAudit(address).values[25u + event], value);
}
#else
#define observeSurfaceWork(event, value)
#endif

#if VPT_SPARSE_GUIDE_WRITER
void enqueueSurfaceWork(uint queue, uint seedIndex, MainRay source, uint value, int hand) {
    uint index = atomicAdd(surfaceWork.commands[queue].count, 1u);
    // The storage buffer range bounds the pixel index to 28 bits. Completed
    // primary hits use only three history flags and a one-bit hand selector.
    uint pixelAndFlags = seedIndex | (uint(hand) << 28) | ((source.hasPrevScenePos & 7u) << 29);
    surfacePixels.entries[surfaceQueueSlot(queue, index)] = SurfaceWorkEntry(pixelAndFlags, source.mediumState, value);
    observeSurfaceWork(queue, 1u);
}

void writeOpticalSeed(ivec2 pixel, MainRay source, MaterialInfo material, vec3 position,
    vec3 incident, vec3 previousNormal, int hand) {
    uint index = surfaceSeedIndex(pixel);
    surfaceSeeds.entries[index] = SurfaceSeed(
        vec4(position, source.coneWidth), vec4(incident, source.coneSpread),
        vec4(source.prevScenePos, source.boundaryEta), source.currentMedium, source.boundaryMedium,
        vec4(material.albedoValue.rgb, material.transmission),
        uvec4(packSurfaceNormal(source.normal), packSurfaceNormal(source.geometricNormal),
            packSurfaceNormal(previousNormal), source.stateBits));
    enqueueSurfaceWork(opticalWork, index, source, source.boundaryFlags, hand);
}

#if VPT_STAGED_COVERAGE_BACKGROUND
void writeCoverageSeed(ivec2 pixel, MainRay source, vec3 position, vec3 incident, float viewDepth,
    float alpha, int hand) {
    uint index = surfaceSeedIndex(pixel);
    surfaceSeeds.entries[index] = SurfaceSeed(
        vec4(position, source.coneWidth), vec4(incident, source.coneSpread),
        vec4(source.prevScenePos, viewDepth), source.currentMedium,
        vec4(source.lastScatterOrigin, source.previousBsdfPdf), vec4(0),
        uvec4(packSurfaceNormal(source.normal), packSurfaceNormal(source.geometricNormal),
            source.seed, source.stateBits));
    enqueueSurfaceWork(coverageWork, index, source, floatBitsToUint(alpha), hand);
}

void finishCoverageSeed(ivec2 pixel, MaterialInfo material, vec3 foreground, float reflectionDistance) {
    uint index = surfaceSeedIndex(pixel);
    surfaceSeeds.entries[index].albedoOrForeground = vec4(foreground, reflectionDistance);
    imageStore(rayMaterialStateImage, ivec3(pixel, 0), material.albedoValue);
    imageStore(rayMaterialStateImage, ivec3(pixel, 1), vec4(material.f0, material.roughness));
    imageStore(rayMaterialStateImage, ivec3(pixel, 2),
        vec4(material.metallic, material.transmission, material.ior, material.emission));
}
#endif
#else
SurfaceWorkEntry currentSurfaceWork() {
    return surfacePixels.entries[surfaceQueueSlot(surfaceReadQueue, surfaceWorkIndex())];
}

int surfaceWorkHand(SurfaceWorkEntry work) {
    return int((work.pixelAndFlags >> 28) & 1u);
}

MainRay unpackSurfaceSeed(SurfaceSeed seed, SurfaceWorkEntry work) {
    MainRay ray;
    ray.origin = seed.positionCone.xyz;
    ray.hitT = 0.0;
    ray.direction = seed.incidentSpread.xyz;
    ray.seed = 0u;
    ray.radiance = vec3(0);
    ray.coneWidth = seed.positionCone.w;
    ray.throughput = vec3(1);
    ray.coneSpread = seed.incidentSpread.w;
    ray.prevScenePos = seed.previous.xyz;
    ray.hasPrevScenePos = work.pixelAndFlags >> 29;
    ray.normal = unpackSurfaceNormal(seed.normalsAndFlags.x);
    ray.stateBits = seed.normalsAndFlags.w;
    ray.geometricNormal = unpackSurfaceNormal(seed.normalsAndFlags.y);
    ray.directLightRadiance = vec3(0);
    ray.pad0 = 0u;
    ray.currentMedium = seed.currentMedium;
    // The selected primary surface can infer a camera medium but has not
    // committed a boundary. Its enclosing medium is air.
    ray.enclosingMedium = vec4(0, 0, 0, 1);
    ray.boundaryMedium = vec4(0, 0, 0, 1);
    ray.surfaceThroughput = vec3(1);
    ray.boundaryEta = 1.0;
    ray.mediumState = work.mediumState;
    ray.boundaryFlags = 0u;
    ray.previousBsdfPdf = 0.0;
    ray.lastScatterOrigin = ray.origin;
    ray.scatterRoughness = 0.0;
    return ray;
}
#endif
