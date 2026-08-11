void publishSurfaceGuides(ivec2 pixel, ReconstructionSurface reflectedGuide,
    ReconstructionSurface transmittedGuide, vec3 firstAlbedo, float fresnel, float reflectionDistance, float transmissionDistance,
    vec4 coverageHitFactor) {
    bool reflectedValid = reconstructionGuideValid(reflectedGuide.normalRoughness);
    bool transmittedValid = reconstructionGuideValid(transmittedGuide.normalRoughness);
    bool preferTransmission = reconstructionDominantTransmission(fresnel, reflectedValid, transmittedValid);
    ReconstructionSurface dominant = preferTransmission ? transmittedGuide : reflectedGuide;
    if (reconstructionGuideValid(dominant.normalRoughness)) {
        vec2 weight = reconstructionLobeWeights(fresnel, reflectedValid, transmittedValid);
        float wr = weight.x, wt = weight.y;
        vec3 mixedNormal = reflectedGuide.normalRoughness.xyz * wr + transmittedGuide.normalRoughness.xyz * wt;
        vec3 normal = dot(mixedNormal, mixedNormal) > 1e-8 ? normalize(mixedNormal) : dominant.normalRoughness.xyz;
        imageStore(normalRoughnessImage, pixel, vec4(normal,
            reflectedGuide.normalRoughness.w * wr + transmittedGuide.normalRoughness.w * wt));
        imageStore(motionVectorImage, pixel, vec4(dominant.motionDepth.xy, 0, 0));
        imageStore(linearDepthImage, pixel, vec4(dominant.motionDepth.z));
        imageStore(diffuseAlbedoImage, pixel, vec4(clamp((reflectedGuide.diffuse * wr +
            transmittedGuide.diffuse * firstAlbedo * wt), vec3(0), vec3(1)), 0));
        imageStore(specularAlbedoImage, pixel, vec4(clamp((reflectedGuide.specular * wr +
            transmittedGuide.specular * wt), vec3(0), vec3(1)), 0));
    }

    if (exportOutput(15u)) imageStore(reflectionGuideImage, pixel, reflectedGuide.normalRoughness);
    if (exportOutput(16u)) imageStore(reflectionMotionDepthImage, pixel,
        vec4(reflectedGuide.motionDepth.xyz, reflectionDistance));
    if (exportOutput(17u)) imageStore(transmissionGuideImage, pixel, transmittedGuide.normalRoughness);
    if (exportOutput(18u)) imageStore(transmissionMotionDepthImage, pixel,
        vec4(transmittedGuide.motionDepth.xyz, transmissionDistance));
    if (exportOutput(19u)) imageStore(reflectionMaterialFactorImage, pixel,
        vec4(reconstructionLayerFactor(reflectedGuide.diffuse, reflectedGuide.specular), reflectedValid ? 1.0 : 0.0));
    if (exportOutput(20u)) imageStore(transmissionMaterialFactorImage, pixel,
        coverageHitFactor.a > 0.5 ? coverageHitFactor :
        vec4(reconstructionLayerFactor(transmittedGuide.diffuse, transmittedGuide.specular), transmittedValid ? 1.0 : 0.0));
}
