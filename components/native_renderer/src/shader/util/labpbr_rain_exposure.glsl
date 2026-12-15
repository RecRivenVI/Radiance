#ifndef LABPBR_RAIN_EXPOSURE_GLSL
#define LABPBR_RAIN_EXPOSURE_GLSL

float labPbrRainExposure(vec3 planePosition, vec3 outward) {
    if (worldUBO.skyType != 1u || skyUBO.rainGradient <= 0.0 || outward.y <= 0.0) return 0.0;

    vec3 origin = planePosition + vec3(0.0, 0.001, 0.0);
    float ceiling = float(double((worldUBO.chunkGridInfo.w + worldUBO.chunkGridInfo.y) * 16) -
                          worldUBO.cameraPos.y);
    float distanceToSky = ceiling - origin.y;
    if (distanceToSky > 0.001) {
        // A roof blocks precipitation regardless of its optical transmission.
        rayQueryEXT roof;
        rayQueryInitializeEXT(roof, topLevelAS, gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT,
                              WORLD_MASK,sceneTracePosition(origin, worldUBO), 0.0002, vec3(0.0, 1.0, 0.0), distanceToSky);
        while (rayQueryProceedEXT(roof)) {}
        if (rayQueryGetIntersectionTypeEXT(roof, true) != gl_RayQueryCommittedIntersectionNoneEXT) return 0.0;
    }

    return smoothstep(0.0, 0.8, skyUBO.rainGradient) * smoothstep(0.0, 0.6, outward.y);
}

#endif
