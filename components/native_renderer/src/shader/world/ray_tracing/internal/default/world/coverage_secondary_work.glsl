// The coverage queue keeps its pixel owner while the first-layer data is
// replaced by the continuation. The ordinary optical queue never reads it.
const uint coverageContinuationBit = 1u << 31u;

SurfaceSeed encodeCoverageContinuation(MainRay ray, MediumHistory history, float weight) {
    return SurfaceSeed(vec4(ray.origin, ray.coneWidth), vec4(ray.direction, ray.coneSpread),
        vec4(ray.lastScatterOrigin, ray.previousBsdfPdf), ray.currentMedium, ray.enclosingMedium,
        vec4(ray.throughput, weight), uvec4(ray.seed, ray.stateBits | coverageContinuationBit,
            ray.mediumState | (history.topRepetitions << 31u), floatBitsToUint(ray.scatterRoughness)));
}

MainRay decodeCoverageContinuation(SurfaceSeed seed, out MediumHistory history) {
    MainRay ray;
    ray.origin = seed.positionCone.xyz;
    ray.coneWidth = seed.positionCone.w;
    ray.direction = seed.incidentSpread.xyz;
    ray.coneSpread = seed.incidentSpread.w;
    ray.lastScatterOrigin = seed.previous.xyz;
    ray.previousBsdfPdf = seed.previous.w;
    ray.radiance = vec3(0.0);
    ray.throughput = seed.albedoOrForeground.xyz;
    ray.surfaceThroughput = ray.throughput;
    ray.currentMedium = seed.currentMedium;
    ray.enclosingMedium = seed.opticalBoundaryOrScatter;
    ray.boundaryMedium = vec4(0, 0, 0, 1);
    ray.boundaryEta = 1.0;
    ray.boundaryFlags = 0u;
    ray.seed = seed.normalsAndFlags.x;
    ray.stateBits = seed.normalsAndFlags.y & ~coverageContinuationBit;
    ray.mediumState = seed.normalsAndFlags.z & ~coverageContinuationBit;
    ray.scatterRoughness = uintBitsToFloat(seed.normalsAndFlags.w);
    ray.hitT = 0.0;
    ray.prevScenePos = vec3(0.0);
    ray.hasPrevScenePos = 0u;
    ray.normal = vec3(0.0);
    ray.geometricNormal = vec3(0.0);
    ray.directLightRadiance = vec3(0.0);
    ray.pad0 = 0u;
    history = MediumHistory(2u, seed.normalsAndFlags.z >> 31u);
    if (rayMediumDepth(ray) > 1u) mediumAncestors[history.bank][0] = MediumAncestor(ray.enclosingMedium, 0u);
    return ray;
}
