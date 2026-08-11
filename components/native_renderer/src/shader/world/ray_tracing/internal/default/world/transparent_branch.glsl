bool initTransparent(MainRay rayState,
                     MaterialInfo mat,
                     vec3 incomingDirection,
                     vec3 normal,
                     vec3 worldPos,
                     uint branchSalt,
                     bool isReflection,
                     out MainRay branchRay) {
    vec3 incident = normalize(incomingDirection);
    uint branchSeed = xxhash32(uvec3(rayState.seed, branchSalt, worldUBO.seed));
    LabPBRMat dielectric;
    dielectric.roughness = mat.roughness;
    vec3 branchDirection, branchThroughput;
    float directionPdf, fresnel;
    if (!sampleDielectricBranch(dielectric, incident, normal, rayState.geometricNormal, rayState.boundaryEta,
        isReflection, branchSeed, branchDirection, branchThroughput, directionPdf, fresnel)) return false;
    branchThroughput *= rayState.surfaceThroughput;
    branchRay = rayState;
    branchRay.origin = offsetQueryOrigin(worldPos, rayState.geometricNormal, branchDirection);
    branchRay.direction = branchDirection;
    branchRay.radiance = vec3(0.0);
    branchRay.previousBsdfPdf = -1.0;
    branchRay.throughput = branchThroughput;
    branchRay.hitT = 0.0;
    branchRay.seed = xxhash32(uvec3(rayState.seed, branchSalt, worldUBO.seed));
    raySetStop(branchRay, false);
    raySetContinue(branchRay, false);
    raySetNoisy(branchRay, false);
    branchRay.prevScenePos = vec3(0.0);
    branchRay.hasPrevScenePos = 0u;
    branchRay.normal = vec3(0.0);
    raySetLobeType(branchRay, isReflection ? 1u : 2u);

    raySetIndirectVolumetricCloud(
        branchRay, vptShouldCaptureIndirectVolumetricCloud(isReflection ? 1u : 2u, mat.roughness));
    branchRay.directLightRadiance = vec3(0.0);
    return true;
}
