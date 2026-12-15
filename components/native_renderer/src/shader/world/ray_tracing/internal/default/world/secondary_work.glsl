#ifndef RADIANCE_SECONDARY_WORK_GLSL
#define RADIANCE_SECONDARY_WORK_GLSL

// Coordinates, optical coefficients, the first scatter position, and its PDF
// stay FP32. Only the transport weight and dielectric roughness use binary16.
struct SecondaryWorkEntry {
    vec4 originCone;
    vec4 opticalOrScatter;
    uvec4 metadata;
    uvec4 sampleWords;
};

struct SecondaryWorkCommand {
    uint count;
    uint width;
    uint height;
    uint depth;
};

const uint secondaryDispatchWidth = 64u;
const uint secondaryPixelMask = 0x0fffffffu;
const uint secondaryHandBit = 1u << 28u;
const uint secondaryDiffuseBit = 1u << 29u;
const uint secondaryRefractionBit = 1u << 30u;
const uint secondaryCoverageBit = 1u << 31u;
const uint secondarySpecularBit = 1u << 10u;
const uint secondarySparseDiffuseBit = 1u << 11u;
const uint secondaryReflectionDistanceBit = 1u << 12u;
// A single path stores nonnegative roughness here, so the sign bit is free.
const uint secondaryPairBit = 1u << 31u;

bool needsIncidentMedium(uint depth, bool opaqueScatter) {
    return depth > 1u || (opaqueScatter && depth != 0u);
}

layout(set = 5, binding = 42, std430) buffer SecondaryWork {
    SecondaryWorkCommand command;
    SecondaryWorkEntry entries[];
} secondaryWork;

#if VPT_PRIMARY_ONLY

vec2 secondaryDirectionCoordinates(vec3 direction) {
    vec3 normal = direction / dot(abs(direction), vec3(1.0));
    vec2 signXY = mix(vec2(-1.0), vec2(1.0), greaterThanEqual(normal.xy, vec2(0.0)));
    return normal.z < 0.0 ? (1.0 - abs(normal.yx)) * signXY : normal.xy;
}

SecondaryWorkEntry encodeSecondaryWork(uint pixelAndFlags, MainRay ray, MediumHistory history,
    bool specular, bool sparseDiffuse, float coverageAlpha) {
    uint path = rayLobeType(ray) | (uint(rayDirectImage(ray)) << 2u) |
        (uint(rayReceiveOnlyReceiver(ray)) << 3u) | (uint(rayUseIndirectVolumetricCloud(ray)) << 4u) |
        (rayReflectionCount(ray) << 5u) | (rayRefractionCount(ray) << 6u) |
        (rayMediumDepth(ray) << 7u) | (history.topRepetitions << 9u) |
        (specular ? secondarySpecularBit : 0u) | (sparseDiffuse ? secondarySparseDiffuseBit : 0u) |
        (packHalf2x16(vec2(abs(ray.scatterRoughness), 0.0)) << 16u);
    // An opaque first scatter can only be inside the original camera medium.
    // Its MIS origin is exact, including when parallax moved the departure point.
    vec4 opticalOrScatter = ray.previousBsdfPdf > 0.0 ?
        vec4(ray.lastScatterOrigin, ray.scatterRoughness) : ray.currentMedium;
    return SecondaryWorkEntry(
        vec4(ray.origin, ray.coneWidth), opticalOrScatter,
        uvec4(pixelAndFlags, ray.seed, path, floatBitsToUint(ray.previousBsdfPdf)),
        uvec4(floatBitsToUint(secondaryDirectionCoordinates(ray.direction)),
            packHalf2x16(ray.throughput.xy), packHalf2x16(vec2(ray.throughput.z, coverageAlpha))));
}

SecondaryWorkEntry encodePairedWork(uint pixelAndFlags, MainRay ray, float roughness) {
    return SecondaryWorkEntry(vec4(ray.normal, roughness), vec4(ray.geometricNormal, 0.0),
        uvec4(pixelAndFlags, ray.seed, ray.mediumState | secondaryPairBit, ray.boundaryFlags),
        uvec4(floatBitsToUint(ray.surfaceThroughput), 0u));
}

void enqueueSecondaryWork(bool queued, SecondaryWorkEntry entry) {
    uvec4 lanes = subgroupBallot(queued);
    uint count = subgroupBallotBitCount(lanes);
    if (count == 0u) return;
    uint start = 0u;
    if (subgroupElect()) start = atomicAdd(secondaryWork.command.count, count);
    start = subgroupBroadcastFirst(start);
    if (queued) secondaryWork.entries[start + subgroupBallotExclusiveBitCount(lanes)] = entry;
}

#elif VPT_SECONDARY_RAYGEN

vec3 secondaryDirection(vec2 coordinates) {
    vec3 normal = vec3(coordinates, 1.0 - abs(coordinates.x) - abs(coordinates.y));
    vec2 signXY = mix(vec2(-1.0), vec2(1.0), greaterThanEqual(normal.xy, vec2(0.0)));
    normal.xy -= clamp(-normal.z, 0.0, 1.0) * signXY;
    return normalize(normal);
}

MainRay decodeSecondaryWork(SecondaryWorkEntry entry, vec2 extent, out MediumHistory history) {
    MainRay ray;
    ray.origin = entry.originCone.xyz;
    ray.hitT = 0.0;
    ray.direction = secondaryDirection(uintBitsToFloat(entry.sampleWords.xy));
    ray.seed = entry.metadata.y;
    ray.radiance = vec3(0);
    ray.coneWidth = entry.originCone.w;
    ray.throughput = vec3(unpackHalf2x16(entry.sampleWords.z), unpackHalf2x16(entry.sampleWords.w).x);
    float spread = coneSpreadFromFov(fovYFromProj(worldUBO.cameraProjMat), fovXFromProj(worldUBO.cameraProjMat), extent);
    ray.coneSpread = abs(worldUBO.cameraProjMat[3][3]) > 0.5 ? 0.0 : spread;
    ray.stateBits = rayMediumInitializedBit;
    uint path = entry.metadata.z;
    raySetLobeType(ray, path & 3u);
    raySetDirectImage(ray, (path & 4u) != 0u);
    raySetReceiveOnlyReceiver(ray, (path & 8u) != 0u);
    raySetIndirectVolumetricCloud(ray, (path & 16u) != 0u);
    uint depth = (path >> 7u) & 3u;
    uint repeat = (path >> 9u) & 1u;
    ray.mediumState = depth | (((path >> 5u) & 1u) << reflectionShift) |
        (((path >> 6u) & 1u) << refractionShift);
    ray.previousBsdfPdf = uintBitsToFloat(entry.metadata.w);
    bool opaqueScatter = ray.previousBsdfPdf > 0.0;
    if (VPT_TRANSPARENT_SPLIT_MODE == VPT_TRANSPARENT_SPLIT_MODE_BALANCED)
        rayTagFirstGlassReflection(ray);
    const vec4 air = vec4(0, 0, 0, 1);
    ray.currentMedium = opaqueScatter ? air : entry.opticalOrScatter;
    ray.enclosingMedium = repeat != 0u ? ray.currentMedium : air;
    ray.boundaryMedium = air;
    ray.boundaryEta = 1.0;
    ray.boundaryFlags = 0u;
    ray.scatterRoughness = opaqueScatter ? entry.opticalOrScatter.w : unpackHalf2x16(path >> 16u).x;
    ray.lastScatterOrigin = opaqueScatter ? entry.opticalOrScatter.xyz : ray.origin;
    ray.surfaceThroughput = ray.throughput;
    ray.prevScenePos = vec3(0);
    ray.normal = vec3(0);
    ray.geometricNormal = vec3(0);
    ray.hasPrevScenePos = 0u;
    ray.directLightRadiance = vec3(0);
    ray.pad0 = 0u;
    history = MediumHistory(0u, repeat);
    if (needsIncidentMedium(depth, opaqueScatter)) {
        // The first hit already resolved the incident medium, including contact
        // correction. A second query at the eye can choose a different boundary.
        vec4 incidentMedium = surfaceSeeds.entries[entry.metadata.x & secondaryPixelMask].currentMedium;
        if (opaqueScatter) ray.currentMedium = incidentMedium;
        else {
            mediumAncestors[history.bank][0] = MediumAncestor(incidentMedium, 0u);
            if (repeat == 0u) ray.enclosingMedium = incidentMedium;
        }
    }
    return ray;
}

#endif
#endif
