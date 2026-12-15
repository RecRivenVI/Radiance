#version 460
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_ray_query : require
#extension GL_GOOGLE_include_directive : require
#if RADIANCE_SHARC_HIT_QUERY
#extension GL_EXT_control_flow_attributes : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_shader_atomic_int64 : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : enable
#define USE_SHARC 1
#define SHARC_QUERY 1
#endif
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require

#include "util/surface_overlay.glsl"
#include "common/shared.hpp"
#include "util/disney.glsl"
#include "util/dielectric.glsl"
#include "util/reconstruction_guides.glsl"
#include "util/water_material.glsl"
#include "util/alpha_mode.glsl"
#include "common/fft_water.glsl"
#include "util/height_map.glsl"
#include "util/random.glsl"
#include "util/ray_cone.glsl"
#include "util/ray.glsl"
#include "util/sharc_query.glsl"
#include "util/material_faces.glsl"
#include "util/sampling_helpers.glsl"
#include "util/util.glsl"
#include "util/text_mode.glsl"

layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(set = 3, binding = 12, rgba16f) uniform image2D primaryEmissionImage;

#include "util/emissive_overlay.glsl"

layout(set = 1, binding = 0) uniform accelerationStructureEXT topLevelAS;

layout(set = 1, binding = 1) readonly buffer BLASOffsets {
    uint offsets[];
}
blasOffsets;

layout(set = 1, binding = 2) readonly buffer IndexBufferAddr {
    uint64_t addrs[];
}
indexBufferAddrs;

layout(set = 1, binding = 3) readonly buffer LastIndexBufferAddr {
    uint64_t addrs[];
}
lastIndexBufferAddrs;

layout(set = 1, binding = 8) readonly buffer LastObjToWorldMat {
    mat4 mat[];
}
lastObjToWorldMats;

layout(set = 1, binding = 7) readonly buffer TextureMappingBuffer {
    TextureMapping mapping;
};

layout(set = 1, binding = 6) readonly buffer LastPositionBufferAddr {
    uint64_t addrs[];
}
lastPositionBufferAddrs;

layout(set = 2, binding = 0) uniform WorldUniform {
    WorldUBO worldUBO;
};

layout(set = 2, binding = 2) uniform SkyUniform {
    SkyUBO skyUBO;
};

#include "common/celestial.glsl"
#include "util/celestial_profile.glsl"

layout(set = 5, binding = 0) uniform sampler2D transLUT;
layout(set = 5, binding = 2) uniform samplerCube skyFull;

#include "common/volumetric_cloud.glsl"

layout(std430, buffer_reference, buffer_reference_align = 8) readonly buffer IndexBuffer {
    uint indices[];
}
indexBuffer;

#include "util/vertex.glsl"
#include "util/source_material_maps.glsl"
#include "util/source_radiance.glsl"
#include "util/surface_layers.glsl"
#include "util/geometry_backface_debug.glsl"
#include "util/priority_surface.glsl"
#include "util/glint_material.glsl"
#include "common/constants.glsl"

layout(location = 0) rayPayloadInEXT MainRay mainRay;
layout(location = 1) rayPayloadEXT ShadowRay shadowRay;
hitAttributeEXT vec2 attribs;
#include "util/medium_boundary_state.glsl"

#include "util/labpbr_wetness.glsl"
#include "util/labpbr_rain_exposure.glsl"

struct SampledSurface {
    float coverageAlpha;
    vec2 uv;
    float depth;
    bool edgeWall;
    vec3 worldPos;
    vec3 geometricNormal;
    vec3 shadingNormal;
    vec4 albedoValue;
    vec4 specularValue;
    vec4 normalValue;
    vec3 tint;
    vec3 glintRadiance;
    LabPBRMat mat;
};

#include "util/surface_geometry.glsl"

#include "util/colour_field.glsl"
void resolveSurfaceNormals(vec3 mappedNormal, int normalTextureID, vec2 uv,
    vec2 atlasUvMin, vec2 atlasUvMax, vec3 dPduWorld, vec3 dPdvWorld,
    vec3 baseGeoNormal, vec3 sourceShadingNormal, bool useSourceShadingNormal,
    bool hasHeightMap, float maxDepthWorld, HeightMapHit localHit, vec3 viewDir,
    bool usePbr, bool useFlatEdgeBand, out vec3 geometricNormal, out vec3 shadingNormal) {
    geometricNormal = localHit.sideWall ? localHit.geometricNormal : baseGeoNormal;
    shadingNormal = localHit.sideWall ? geometricNormal : sourceShadingNormal;
    if (VPT_PBR_SAMPLING_MODE != 0u && hasHeightMap && !localHit.sideWall && normalTextureID >= 0 &&
        usePbr &&
        !useFlatEdgeBand) {
        geometricNormal = sampleNormal(textures[nonuniformEXT(normalTextureID)], uv, atlasUvMin, atlasUvMax,
                                       dPduWorld, dPdvWorld, baseGeoNormal, 0, VPT_PBR_SAMPLING_MODE,
                                       maxDepthWorld, viewDir);
    }

    if (!localHit.sideWall && usePbr) {
        if (!useSourceShadingNormal) shadingNormal = geometricNormal;
        else {
            if (dot(shadingNormal, geometricNormal) < 0.0) shadingNormal = -shadingNormal;
            if (dot(shadingNormal, geometricNormal) <= 1e-5) shadingNormal = geometricNormal;
        }
        vec3 tangent, bitangent;
        tangent = normalizeF(dPduWorld - shadingNormal * dot(shadingNormal, dPduWorld),
                             abs(shadingNormal.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0));
        bitangent = normalizeF(cross(shadingNormal, tangent), dPdvWorld);
        tangent = normalizeF(cross(bitangent, shadingNormal), tangent);
        shadingNormal = applyNormalMapToBasis(mappedNormal, tangent, bitangent, shadingNormal, geometricNormal, viewDir);
    }

}

bool sampleSurfaceState(MaterialVertex source, bool useTexture,
                        uint textureID,
                        TextureMapEntry textureMap,
                        vec2 atlasUvMin,
                        vec2 atlasUvMax,
                        vec2 uv,
                        float lod,
                        uint alphaMode,
                        vec4 drawColour,
                        uint sourceAlphaRule,
                        bool colorLayerMix,
                        vec4 colorLayerValue,
                        vec3 colorLayer,
                        vec3 glint,
                        bool useOverlay,
                        ivec2 overlayUV,
                        vec3 dPduWorld,
                        vec3 dPdvWorld,
                        vec3 baseGeoNormal,
                        vec3 sourceShadingNormal,
                        bool useSourceShadingNormal,
                        bool hasHeightMap,
                        float maxDepthWorld,
                        HeightMapHit localHit,
                        vec3 worldPos,
                        vec3 viewDir,
                        bool isWaterMaterial,
                        bool isFftWaterSurface,
                        bool mapsResolved,
                        bool tryOpaqueCache,
                        out SampledSurface surface) {
    surface.coverageAlpha = isCoverageAlphaMode(alphaMode) ?
        resolveSourceAlpha(1.0, colorLayerMix ? 1.0 : colorLayerValue.a, drawColour.a, alphaMode, sourceAlphaRule) : 1.0;
    vec4 albedoValue = vec4(1.0);
    vec4 specularValue = vec4(0.0);
    vec4 normalValue = vec4(0.5, 0.5, 1.0, 0.0);
    bool useFlatEdgeBand = false;
    bool textSurface = isTextMode(alphaMode);
    bool usePbr = !textSurface && !isLodMaterial(source);
    if (useTexture) {
        if (!mapsResolved) textureMap = sourceMaterialMaps(textureMap, uv, lod);
        if (textureMap.normal >= 0 && usePbr) {
            normalValue = samplePBRTexture(textures[nonuniformEXT(textureMap.normal)], uv, atlasUvMin, atlasUvMax, lod,
                VPT_PBR_SAMPLING_MODE);
            if (hasHeightMap) {
                ivec2 heightMapSize = textureSize(textures[nonuniformEXT(textureMap.normal)], 0);
                useFlatEdgeBand = isEdgeUV(uv, atlasUvMin, atlasUvMax, heightMapSize);
            }
        }
    }
    vec3 geometricNormal = localHit.sideWall ? localHit.geometricNormal : baseGeoNormal;
    vec3 shadingNormal = localHit.sideWall ? geometricNormal : sourceShadingNormal;
    if (!isFftWaterSurface) {
        vec3 mappedNormal = labPbrNormal(normalValue.xy);
        resolveSurfaceNormals(mappedNormal, textureMap.normal, uv, atlasUvMin, atlasUvMax,
            dPduWorld, dPdvWorld, baseGeoNormal, sourceShadingNormal, useSourceShadingNormal,
            hasHeightMap, maxDepthWorld, localHit, viewDir, usePbr, useFlatEdgeBand,
            geometricNormal, shadingNormal);
    }
    if (tryOpaqueCache) {
        // Acceptance, exact shading normal and arriving-medium attenuation precede the
        // same cache query. A miss restores the incoming weight for ordinary shading.
        vec3 incoming = mainRay.throughput, surfaceWeight = mainRay.surfaceThroughput;
        uint boundary = mainRay.boundaryFlags;
        mainRay.normal = shadingNormal;
        rayPrepareOpaque(mainRay, mainRay.hitT);
        if (finishCachedSurface(mainRay, worldPos, worldUBO.cameraPos.xyz, 0.0)) {
            mainRay.stateBits &= ~(rayCacheTransparentBit | rayCoverageHitBit);
            return true;
        }
        mainRay.throughput = incoming;
        mainRay.surfaceThroughput = surfaceWeight;
        mainRay.boundaryFlags = boundary;
    }
    if (useTexture) {
        albedoValue = sampleMaterialTexture(source, textures[nonuniformEXT(textureID)], uv, lod, false);
        if (textSurface) {
            albedoValue = resolveTextTextureColor(albedoValue, true, alphaMode);
            albedoValue.a = 1.0;
        } else {
            albedoValue.a = resolveSourceAlpha(albedoValue.a, colorLayerMix ? 1.0 : colorLayerValue.a,
                drawColour.a, alphaMode, sourceAlphaRule);
            if (isCoverageAlphaMode(alphaMode)) surface.coverageAlpha = albedoValue.a;
            if (isCoverageAlphaMode(alphaMode) || isAdditiveAlphaMode(alphaMode)) {
                albedoValue.a = 1.0;
            }
        }
        specularValue = textureMap.specular >= 0 && usePbr ?
                            sampleTexture(textures[nonuniformEXT(textureMap.specular)], uv, lod, false) :
                            vec4(0.0);

    }
    if (textSurface) {
        normalValue = vec4(0.5, 0.5, 1.0, 0.0);
    }

    vec4 overlayColour = useOverlay ? sampleTexture(textures[nonuniformEXT(worldUBO.overlayTextureID)], overlayUV, 0, false) : vec4(0.0);
    vec3 tint = applySurfaceMaterialColor(albedoValue.rgb, vec4(colorLayer, colorLayerValue.a),
        !textSurface && colorLayerMix, useOverlay, overlayColour, drawColour);

    tint = applyColourField(source,tint);
    albedoValue = vec4(tint, albedoValue.a);
    LabPBRMat mat = convertLabPBRMaterial(albedoValue, specularValue, normalValue,
                                          isTransmissionAlphaMode(alphaMode));
    // An absent specular map is not an authored fully rough glass material.
    // Preserve every supplied PBR map; the ordinary dielectric fallback is smooth glass.
    if (mat.transmission > EPS && textureMap.specular < 0) {
        mat.roughness = 0.01;
        mat.f0 = vec3(0.04);
        mat.ior = 1.5;
    }
    vec3 glintRadiance = applyGlintMaterialLayer(mat, glint);

    bool useWaterMaterial = isWaterMaterial && !localHit.sideWall;
    if (useWaterMaterial) {
        applyWaterMaterial(albedoValue, tint, mat);

        if (isFftWaterSurface) {
            vec3 absWorldPos = worldPos + vec3(worldUBO.cameraPos.xyz);
            vec3 waterCoordNormal = baseGeoNormal.y >= 0.0 ? baseGeoNormal : -baseGeoNormal;
            vec2 waterCoord = fftWaterSurfaceCoord(absWorldPos, dPduWorld, dPdvWorld, waterCoordNormal);
            FftWaterSample waterSample = sampleFftWater(waterCoord, worldUBO.gameTime);
            vec3 tangent, bitangent;
            fftWaterStableBasis(baseGeoNormal, tangent, bitangent);
            vec3 localWaterNormal = normalize(vec3(-waterSample.slope.x, waterSample.slope.y, 1.0));
            mat.roughness = clamp(0.005 + 0.012 * min(length(waterSample.slope), 0.45), 0.005, 0.022);
            shadingNormal = applyNormalMapToBasis(localWaterNormal, tangent, bitangent, baseGeoNormal, geometricNormal, viewDir);
        }
    }


    if (!isWaterMaterial && !localHit.sideWall && textureMap.specular >= 0 && usePbr &&
        mat.transmission <= EPS && getCoordinate(source.packedData) == COORDINATE_WORLD) {
        float exposure = labPbrRainExposure(worldPos + baseGeoNormal * localHit.depth, baseGeoNormal);
        applyLabPbrRain(specularValue, worldPos, baseGeoNormal, exposure, mat, albedoValue, shadingNormal);
    }

    surface.uv = uv;
    surface.depth = localHit.depth;
    surface.edgeWall = localHit.edgeWall;
    surface.worldPos = worldPos;
    surface.geometricNormal = geometricNormal;
    surface.shadingNormal = shadingNormal;
    surface.albedoValue = albedoValue;
    surface.specularValue = specularValue;
    surface.normalValue = normalValue;
    surface.tint = tint;
    surface.glintRadiance = glintRadiance;
    surface.mat = mat;
    return false;
}



#if !VPT_SECONDARY_ONLY
void initVanillaParallaxMiss(vec2 uv, float depth, vec3 baseNormal, out HeightMapHit hit) {
    hit.hit = false;
    hit.sideWall = false;
    hit.edgeWall = false;
    hit.t = INF_DISTANCE;
    hit.uv = uv;
    hit.depth = depth;
    hit.geometricNormal = baseNormal;
}

bool traceNearestHeightMapCapped(sampler2D tex,
                                 vec2 minUV,
                                 vec2 maxUV,
                                 vec2 uv,
                                 float depth,
                                 vec3 worldDir,
                                 vec3 dPdu,
                                 vec3 dPdv,
                                 vec3 baseNormal,
                                 float maxDepth,
                                 int maxTraceSteps,
                                 out HeightMapHit hit) {
    initVanillaParallaxMiss(uv, depth, baseNormal, hit);
    if (maxTraceSteps <= 0 || maxDepth <= heightMapMinWorldDepth) { return false; }

    ivec2 size = textureSize(tex, 0);
    if (size.x <= 0 || size.y <= 0) { return false; }

    vec2 boundsMin = heightMapMinUV(minUV, maxUV, size);
    vec2 boundsMax = heightMapMaxUV(minUV, maxUV, size);
    if (!isUvWithinHeightMap(uv, boundsMin, boundsMax)) { return false; }
    float minEdgeDepth = edgeMinDepth(minUV, maxUV, size, maxDepth);

    vec2 rateUV = directionToRateUv(worldDir, dPdu, dPdv);
    float depthRate = dot(worldDir, -baseNormal);

    ivec2 atlasTexelMin = clampTexelCoord(ivec2(floor(min(minUV, maxUV) * vec2(size))), size);
    ivec2 atlasTexelMax = clampTexelCoord(ivec2(ceil(max(minUV, maxUV) * vec2(size)) - vec2(1.0)), size);
    ivec2 texel = clampTexelCoord(ivec2(floor(uv * vec2(size))), size);
    if (any(lessThan(texel, atlasTexelMin)) || any(greaterThan(texel, atlasTexelMax))) { return false; }

    int remainingUSteps = heightMapRemainingSteps(texel.x, atlasTexelMin.x, atlasTexelMax.x, rateUV.x);
    int remainingVSteps = heightMapRemainingSteps(texel.y, atlasTexelMin.y, atlasTexelMax.y, rateUV.y);
    int maxSteps = min(maxTraceSteps, min(heightMapNearestMaxSteps, remainingUSteps + remainingVSteps + 4));
    if (maxSteps <= 0) { return false; }

    float tCurrent = 0.0;
    vec2 uvCurrent = uv;
    float depthCurrent = depth;

    int step = 0;
    while (step < maxSteps) {
        if (depthCurrent < -heightMapTraceBias) { break; }
        if (any(lessThan(texel, atlasTexelMin)) || any(greaterThan(texel, atlasTexelMax))) { break; }

        float surfaceDepth = sampleHeightDepthNearest(tex, texel, atlasTexelMin, atlasTexelMax, uvCurrent, maxDepth);
        if (depthCurrent >= surfaceDepth - heightMapTraceBias) {
            hit.hit = true;
            hit.sideWall = false;
            hit.edgeWall = false;
            hit.t = tCurrent;
            hit.uv = uvCurrent;
            hit.depth = max(depthCurrent, surfaceDepth);
            hit.geometricNormal = baseNormal;
            return true;
        }

        float tTop = INF_DISTANCE;
        if (depthRate > 1e-6 && surfaceDepth > depthCurrent) { tTop = (surfaceDepth - depthCurrent) / depthRate; }

        float tU = INF_DISTANCE;
        float tV = INF_DISTANCE;
        bool stepU = false;
        bool stepV = false;

        if (rateUV.x > 1e-9) {
            float boundary = (float(texel.x + 1)) / float(size.x);
            tU = (boundary - uvCurrent.x) / rateUV.x;
            stepU = true;
        } else if (rateUV.x < -1e-9) {
            float boundary = float(texel.x) / float(size.x);
            tU = (boundary - uvCurrent.x) / rateUV.x;
            stepU = true;
        }

        if (rateUV.y > 1e-9) {
            float boundary = (float(texel.y + 1)) / float(size.y);
            tV = (boundary - uvCurrent.y) / rateUV.y;
            stepV = true;
        } else if (rateUV.y < -1e-9) {
            float boundary = float(texel.y) / float(size.y);
            tV = (boundary - uvCurrent.y) / rateUV.y;
            stepV = true;
        }

        float tAbove = INF_DISTANCE;
        if (depthRate < -1e-6) { tAbove = -depthCurrent / depthRate; }

        float tEdge = min(tU, tV);
        if (tTop <= min(tEdge, tAbove) + heightMapTraceBias && tTop < INF_DISTANCE) {
            tCurrent += max(tTop, 0.0);
            hit.hit = true;
            hit.sideWall = false;
            hit.edgeWall = false;
            hit.t = tCurrent;
            hit.uv = uvCurrent + rateUV * max(tTop, 0.0);
            hit.depth = surfaceDepth;
            hit.geometricNormal = baseNormal;
            return true;
        }

        if (tAbove <= tEdge + heightMapTraceBias) { break; }
        if (tEdge == INF_DISTANCE) { break; }

        float dt = max(tEdge, 0.0);
        tCurrent += dt;

        vec2 edgeUV = uvCurrent + rateUV * dt;
        float edgeDepth = depthCurrent + depthRate * dt;
        bool cornerStep = stepU && stepV && abs(tU - tV) <= heightMapTraceBias;
        if (cornerStep) {
            ivec2 texelU = texel + ivec2(rateUV.x > 0.0 ? 1 : -1, 0);
            ivec2 texelV = texel + ivec2(0, rateUV.y > 0.0 ? 1 : -1);
            ivec2 texelD = texel + ivec2(rateUV.x > 0.0 ? 1 : -1, rateUV.y > 0.0 ? 1 : -1);
            bool inU = all(greaterThanEqual(texelU, atlasTexelMin)) && all(lessThanEqual(texelU, atlasTexelMax));
            bool inV = all(greaterThanEqual(texelV, atlasTexelMin)) && all(lessThanEqual(texelV, atlasTexelMax));
            bool inD = all(greaterThanEqual(texelD, atlasTexelMin)) && all(lessThanEqual(texelD, atlasTexelMax));

            if (inU && inV && inD) {
                float depthUCorner =
                    sampleHeightDepthNearest(tex, texelU, atlasTexelMin, atlasTexelMax, edgeUV, maxDepth);
                float depthVCorner =
                    sampleHeightDepthNearest(tex, texelV, atlasTexelMin, atlasTexelMax, edgeUV, maxDepth);
                float depthDCorner =
                    sampleHeightDepthNearest(tex, texelD, atlasTexelMin, atlasTexelMax, edgeUV, maxDepth);
                bool enteredWallU = enteredTexelWall(surfaceDepth, depthUCorner, edgeDepth) ||
                                    enteredTexelWall(depthVCorner, depthDCorner, edgeDepth);
                bool enteredWallV = enteredTexelWall(surfaceDepth, depthVCorner, edgeDepth) ||
                                    enteredTexelWall(depthUCorner, depthDCorner, edgeDepth);

                if (enteredWallU || enteredWallV) {
                    hit.hit = true;
                    hit.sideWall = true;
                    hit.edgeWall = false;
                    hit.t = tCurrent;
                    hit.uv = edgeUV;
                    hit.depth = edgeDepth;
                    hit.geometricNormal = wallNormal(enteredWallU, enteredWallV, rateUV, dPdu, dPdv, baseNormal);
                    return true;
                }

                texel = texelD;
                uvCurrent = edgeUV;
                depthCurrent = edgeDepth;
                ++step;
                continue;
            }
        }

        bool processU = false;
        if (tU <= tV + heightMapTraceBias) {
            processU = tU < tV - heightMapTraceBias ? true : abs(rateUV.x) >= abs(rateUV.y);
        }

        ivec2 nextTexel = texel;
        bool enteredSideWall = false;
        vec3 enteredWallNormal = baseNormal;
        bool enteredTop = false;

        if (processU) {
            nextTexel += ivec2(rateUV.x > 0.0 ? 1 : -1, 0);
            if (any(lessThan(nextTexel, atlasTexelMin)) || any(greaterThan(nextTexel, atlasTexelMax))) {
                vec3 edgeNormal;
                if (isEdge(edgeDepth, surfaceDepth, minEdgeDepth, edgeUV, boundsMin, boundsMax, rateUV, dPdu, dPdv,
                           baseNormal, edgeNormal)) {
                    hit.hit = true;
                    hit.sideWall = true;
                    hit.edgeWall = true;
                    hit.t = tCurrent;
                    hit.uv = clamp(edgeUV, boundsMin, boundsMax);
                    hit.depth = edgeDepth;
                    hit.geometricNormal = edgeNormal;
                    return true;
                }
                break;
            }

            float nextDepth =
                sampleHeightDepthNearest(tex, nextTexel, atlasTexelMin, atlasTexelMax, edgeUV, maxDepth);
            if (enteredTexelWall(surfaceDepth, nextDepth, edgeDepth)) {
                enteredSideWall = true;
                enteredWallNormal = wallNormal(true, false, rateUV, dPdu, dPdv, baseNormal);
            } else if (shouldContinueTexelTop(surfaceDepth, nextDepth, edgeDepth)) {
                enteredTop = true;
            }
        }

        if (!processU) {
            nextTexel = texel + ivec2(0, rateUV.y > 0.0 ? 1 : -1);
            if (any(lessThan(nextTexel, atlasTexelMin)) || any(greaterThan(nextTexel, atlasTexelMax))) {
                vec3 edgeNormal;
                if (isEdge(edgeDepth, surfaceDepth, minEdgeDepth, edgeUV, boundsMin, boundsMax, rateUV, dPdu, dPdv,
                           baseNormal, edgeNormal)) {
                    hit.hit = true;
                    hit.sideWall = true;
                    hit.edgeWall = true;
                    hit.t = tCurrent;
                    hit.uv = clamp(edgeUV, boundsMin, boundsMax);
                    hit.depth = edgeDepth;
                    hit.geometricNormal = edgeNormal;
                    return true;
                }
                break;
            }

            float nextDepth =
                sampleHeightDepthNearest(tex, nextTexel, atlasTexelMin, atlasTexelMax, edgeUV, maxDepth);
            if (enteredTexelWall(surfaceDepth, nextDepth, edgeDepth)) {
                enteredSideWall = true;
                enteredWallNormal = wallNormal(false, true, rateUV, dPdu, dPdv, baseNormal);
            } else if (shouldContinueTexelTop(surfaceDepth, nextDepth, edgeDepth)) {
                enteredTop = true;
            }
        }

        if (enteredSideWall) {
            hit.hit = true;
            hit.sideWall = true;
            hit.edgeWall = false;
            hit.t = tCurrent;
            hit.uv = edgeUV;
            hit.depth = edgeDepth;
            hit.geometricNormal = enteredWallNormal;
            return true;
        }

        if (enteredTop) {
            hit.hit = true;
            hit.sideWall = false;
            hit.edgeWall = false;
            hit.t = tCurrent;
            hit.uv = edgeUV;
            hit.depth = surfaceDepth;
            hit.geometricNormal = baseNormal;
            return true;
        }

        texel = nextTexel;
        uvCurrent = edgeUV;
        depthCurrent = edgeDepth;
        ++step;
    }

    return false;
}

bool traceBilinearHeightMapCapped(sampler2D tex,
                                  vec2 minUV,
                                  vec2 maxUV,
                                  vec2 uv,
                                  float depth,
                                  vec3 worldDir,
                                  vec3 dPdu,
                                  vec3 dPdv,
                                  vec3 baseNormal,
                                  float maxDepth,
                                  int maxTraceSteps,
                                  out HeightMapHit hit) {
    initVanillaParallaxMiss(uv, depth, baseNormal, hit);
    if (maxTraceSteps <= 0 || maxDepth <= heightMapMinWorldDepth) { return false; }

    ivec2 size = textureSize(tex, 0);
    if (size.x <= 0 || size.y <= 0) { return false; }

    vec2 boundsMin = heightMapMinUV(minUV, maxUV, size);
    vec2 boundsMax = heightMapMaxUV(minUV, maxUV, size);
    if (!isUvWithinHeightMap(uv, boundsMin, boundsMax)) { return false; }
    float minEdgeDepth = edgeMinDepth(minUV, maxUV, size, maxDepth);

    vec2 rateUV = directionToRateUv(worldDir, dPdu, dPdv);
    float depthRate = dot(worldDir, -baseNormal);
    float texelTravel = max(abs(rateUV.x) * float(size.x), abs(rateUV.y) * float(size.y));
    float depthTravel = abs(depthRate) / max(maxDepth, heightMapMinWorldDepth) * float(max(size.x, size.y));
    float stepWorld = 0.5 / max(max(texelTravel, depthTravel), 1e-4);

    float tPrev = 0.0;
    vec2 uvPrev = uv;
    float depthPrev = depth;
    float surfacePrev = sampleHeightDepth(tex, uvPrev, minUV, maxUV, 0, 1u, maxDepth);
    float fPrev = depthPrev - surfacePrev;
    if (fPrev >= -heightMapTraceBias) {
        hit.hit = true;
        hit.t = 0.0;
        hit.uv = uvPrev;
        hit.depth = surfacePrev;
        hit.geometricNormal =
            sampleNormal(tex, uvPrev, minUV, maxUV, dPdu, dPdv, baseNormal, 0, 1u, maxDepth, -worldDir);
        return true;
    }

    int maxSteps = min(maxTraceSteps, heightMapBilinearMaxSteps);
    for (int step = 0; step < maxSteps; ++step) {
        float tCurr = tPrev + stepWorld;
        vec2 uvCurr = uv + rateUV * tCurr;
        float depthCurr = depth + depthRate * tCurr;
        if (!isUvWithinHeightMap(uvCurr, boundsMin, boundsMax)) {
            float tEdge = heightMapBoundaryHitT(tPrev, tCurr, uvPrev, uvCurr, boundsMin, boundsMax);
            vec2 uvClamped = clamp(uv + rateUV * tEdge, boundsMin, boundsMax);
            float depthEdge = depth + depthRate * tEdge;
            vec3 edgeNormal;
            float boundaryDepth = sampleHeightDepth(tex, uvClamped, minUV, maxUV, 0, 1u, maxDepth);
            if (isEdge(depthEdge, boundaryDepth, minEdgeDepth, uvClamped, boundsMin, boundsMax, rateUV, dPdu, dPdv,
                       baseNormal, edgeNormal)) {
                hit.hit = true;
                hit.sideWall = true;
                hit.edgeWall = true;
                hit.t = tEdge;
                hit.uv = uvClamped;
                hit.depth = depthEdge;
                hit.geometricNormal = edgeNormal;
                return true;
            }
            break;
        }
        if (depthCurr < -heightMapTraceBias) { break; }

        float surfaceCurr = sampleHeightDepth(tex, uvCurr, minUV, maxUV, 0, 1u, maxDepth);
        float fCurr = depthCurr - surfaceCurr;
        if (fCurr >= -heightMapTraceBias) {
            float lo = tPrev;
            float hi = tCurr;
            for (int refine = 0; refine < heightMapBilinearBinarySteps; ++refine) {
                float mid = 0.5 * (lo + hi);
                vec2 uvMid = uv + rateUV * mid;
                float depthMid = depth + depthRate * mid;
                float surfaceMid = sampleHeightDepth(tex, uvMid, minUV, maxUV, 0, 1u, maxDepth);
                if (depthMid >= surfaceMid) {
                    hi = mid;
                } else {
                    lo = mid;
                }
            }

            float tHit = hi;
            vec2 uvHit = uv + rateUV * tHit;
            float depthHit = sampleHeightDepth(tex, uvHit, minUV, maxUV, 0, 1u, maxDepth);
            hit.hit = true;
            hit.sideWall = false;
            hit.edgeWall = false;
            hit.t = tHit;
            hit.uv = uvHit;
            hit.depth = depthHit;
            hit.geometricNormal =
                sampleNormal(tex, uvHit, minUV, maxUV, dPdu, dPdv, baseNormal, 0, 1u, maxDepth, -worldDir);
            return true;
        }

        tPrev = tCurr;
        uvPrev = uvCurr;
        depthPrev = depthCurr;
        fPrev = fCurr;
    }

    return false;
}

bool traceHeightMapCapped(sampler2D tex,
                          vec2 minUV,
                          vec2 maxUV,
                          vec2 uv,
                          float depth,
                          vec3 worldDir,
                          vec3 dPdu,
                          vec3 dPdv,
                          vec3 baseNormal,
                          float maxDepth,
                          uint samplingMode,
                          int maxTraceSteps,
                          out HeightMapHit hit) {
    if (samplingMode == 0u) {
        return traceNearestHeightMapCapped(tex, minUV, maxUV, uv, depth, worldDir, dPdu, dPdv, baseNormal, maxDepth,
                                           maxTraceSteps, hit);
    }

    return traceBilinearHeightMapCapped(tex, minUV, maxUV, uv, depth, worldDir, dPdu, dPdv, baseNormal, maxDepth,
                                        maxTraceSteps, hit);
}

bool traceLocalHeightIntersectionAndExit(int normalTextureID,
                                         vec2 atlasUvMin,
                                         vec2 atlasUvMax,
                                         vec3 dPduWorld,
                                         vec3 dPdvWorld,
                                         vec3 baseGeoNormal,
                                         float maxDepthWorld,
                                         SampledSurface surface,
                                         vec3 worldDir,
                                         int maxTraceSteps,
                                         out HeightMapHit hit,
                                         out vec2 exitUv,
                                         out float exitDepth,
                                         out float exitDistance) {
    ivec2 heightMapSize = textureSize(textures[nonuniformEXT(normalTextureID)], 0);
    if (normalTextureID < 0 || maxDepthWorld <= heightMapMinWorldDepth) { return false; }
    if (heightMapSize.x <= 0 || heightMapSize.y <= 0) { return false; }
    vec2 traceAtlasUvMin = heightMapInnerMinUV(atlasUvMin, atlasUvMax, heightMapSize);
    vec2 traceAtlasUvMax = heightMapInnerMaxUV(atlasUvMin, atlasUvMax, heightMapSize);
    vec2 traceSurfaceUv = surface.edgeWall ? clamp(surface.uv, traceAtlasUvMin, traceAtlasUvMax) : surface.uv;

    initVanillaParallaxMiss(traceSurfaceUv, surface.depth, baseGeoNormal, hit);
    exitUv = traceSurfaceUv;
    exitDepth = surface.depth;
    exitDistance = 0.0;

    float startBias = 2.0 * heightMapTraceBias;
    vec2 rateUV = directionToRateUv(worldDir, dPduWorld, dPdvWorld);
    float depthRate = dot(worldDir, -baseGeoNormal);
    vec2 uv = traceSurfaceUv + rateUV * startBias;
    float depth = surface.depth + depthRate * startBias;
    if (dot(surface.geometricNormal, baseGeoNormal) > 0.5 && depthRate < 0.0) {
        depth = min(depth, surface.depth - startBias);
    }

    bool fallbackToBilinear =
        VPT_PBR_SAMPLING_MODE == 0u && shouldFallbackNearestSecondaryToBilinear(worldDir, baseGeoNormal);
    bool localHit;
    if (depthRate < -1e-6) {
        float maxTraceDistance = max(depth / -depthRate, 0.0);
        if (fallbackToBilinear) {
            localHit =
                traceBilinearHeightMap(textures[nonuniformEXT(normalTextureID)], traceAtlasUvMin, traceAtlasUvMax, uv, depth,
                                       worldDir, dPduWorld, dPdvWorld, baseGeoNormal, maxDepthWorld,
                                       maxTraceDistance, hit);
        } else {
            localHit =
                traceHeightMap(textures[nonuniformEXT(normalTextureID)], traceAtlasUvMin, traceAtlasUvMax, uv, depth, worldDir,
                               dPduWorld, dPdvWorld, baseGeoNormal, maxDepthWorld, maxTraceDistance,
                               VPT_PBR_SAMPLING_MODE, hit);
        }
    } else if (fallbackToBilinear) {
        localHit = traceBilinearHeightMapCapped(textures[nonuniformEXT(normalTextureID)], traceAtlasUvMin, traceAtlasUvMax, uv,
                                                depth, worldDir, dPduWorld, dPdvWorld, baseGeoNormal, maxDepthWorld,
                                                maxTraceSteps, hit);
    } else {
        localHit = traceHeightMapCapped(textures[nonuniformEXT(normalTextureID)], traceAtlasUvMin, traceAtlasUvMax, uv, depth,
                                        worldDir, dPduWorld, dPdvWorld, baseGeoNormal, maxDepthWorld,
                                        VPT_PBR_SAMPLING_MODE, maxTraceSteps, hit);
    }

    if (localHit) { return true; }

    if (depthRate >= -1e-6) { return true; }

    float exitT = max(depth / -depthRate, 0.0);
    exitUv = clamp(uv + rateUV * exitT, traceAtlasUvMin, traceAtlasUvMax);
    exitDepth = 0.0;
    exitDistance = exitT;
    return false;
}

#endif

#include "util/layered_light.glsl"
#include "util/lod_light.glsl"

// The shadow ray is traced by main() after everything else, so that no surface state
// has to survive the nested trace on the invocation stack.
struct PendingCelestialLight {
    vec3 weight;
    vec3 origin;
    vec3 direction;
    uint mask;
    uint source;
};

bool prepareSurfaceDirectLight(out PendingCelestialLight pending, SampledSurface surface,
                              vec3 viewDir,
                              vec2 referenceUv,
                              vec3 referenceWorldPos,
                              vec2 atlasUvMin,
                              vec2 atlasUvMax,
                              vec3 dPduWorld,
                              vec3 dPdvWorld,
                              vec3 baseGeoNormal,
                              bool traceLocalHeight,
                              int normalTextureID,
                              float maxDepthWorld,
                              bool isFftWaterSurface) {
    pending = PendingCelestialLight(vec3(0.0), vec3(0.0), vec3(0.0), 0u, 0u);
    if (worldUBO.skyType != 1 || weatherDirectStrength(skyUBO.rainGradient, skyUBO.thunderGradient) <= 0.0) { return false; }

    bool isOpaqueSurface = surface.mat.transmission <= EPS;
    if (!isOpaqueSurface) return false;
    float celestialPdf;
    vec3 lightDir;
    uint lightSource;
    vec3 sampledLightDir = sampleCelestialDirection(mainRay.seed, celestialPdf, lightDir, lightSource);
    if (celestialPdf <= 0.0) return false;
    float sampledLightNoL = dot(sampledLightDir, surface.geometricNormal);
    if (sampledLightNoL <= 0.0 && !receivesLabPbrBacklight(surface.mat, sampledLightNoL)) { return false; }

    float lightPdf;
    vec3 lightBRDF = evaluateDirectMaterial(surface.mat, viewDir, surface.shadingNormal, sampledLightDir,
                                           sampledLightNoL, lightPdf);
    if (sampledLightNoL > 0.0 && lightPdf <= 1e-6) { return false; }

    vec3 shadowOriginPos = surface.worldPos;
    vec3 shadowOriginGeomNormal = surface.geometricNormal;
#if !VPT_SECONDARY_ONLY
    if (traceLocalHeight && sampledLightNoL > 0.0) {
        HeightMapHit shadowSelfHit;
        vec2 exitUv;
        float exitDepth;
        float exitDistance;
        if (traceLocalHeightIntersectionAndExit(normalTextureID, atlasUvMin, atlasUvMax, dPduWorld, dPdvWorld,
                                                baseGeoNormal, maxDepthWorld, surface, sampledLightDir,
                                                VPT_PARALLAX_SECONDARY_MAX_STEPS, shadowSelfHit, exitUv, exitDepth,
                                                exitDistance)) {
            return false;
        }
        if (!surface.edgeWall) {
            shadowOriginPos =
                basePlaneWorldPosAtUv(exitUv, referenceUv, referenceWorldPos, dPduWorld, dPdvWorld) -
                baseGeoNormal * exitDepth;
            shadowOriginGeomNormal = baseGeoNormal;
        }
    }
#endif

    vec3 baseWorldPos = shadowOriginPos;
    vec3 exitGeoNormal = shadowOriginGeomNormal;
    vec3 shadowOrigin = baseWorldPos - sampledLightDir * 0.0002;
    if (!surface.edgeWall) {
        vec3 visibilityNormal = dot(sampledLightDir, exitGeoNormal) >= 0.0 ? exitGeoNormal : -exitGeoNormal;
        shadowOrigin = baseWorldPos + visibilityNormal * 0.0002;
    }
    uint shadowMask = receiverQueryMask(queryTransport, true, rayReceiveOnlyReceiver(mainRay)) & ~queryCloud;
    if (VPT_CLOUD_MODE != 2u) { shadowMask |= CLOUD_MASK; }
    vec3 lightRadiance = mainRay.throughput * lightBRDF * celestialMis(celestialPdf, lightPdf) / celestialPdf;
    if (VPT_CLOUD_MODE == 2u) {
        vec3 absoluteShadowOriginPos = baseWorldPos + vec3(worldUBO.cameraPos.xyz);
        float cloudVisibility = volumetricCloudLightVisibility(absoluteShadowOriginPos, lightDir,
                                                               max(VPT_VOLUMETRIC_CLOUD_LIGHT_STEPS, 1), 0.175);
        lightRadiance *= cloudVisibility;
    }
    pending = PendingCelestialLight(lightRadiance, shadowOrigin, sampledLightDir, shadowMask, lightSource);
    return true;
}

#if !VPT_SECONDARY_ONLY
#include "util/previous_scene_position.glsl"
#endif

void main() {
#if VPT_SECONDARY_ONLY
    if (rayReconstructionQuery(mainRay)) {
        mainRay.hitT = gl_HitTEXT;
        return;
    }
    uint firstDielectricSample = mainRay.pad0;
#endif
    uint instanceID = gl_InstanceCustomIndexEXT;
    uint geometryID = gl_GeometryIndexEXT;
    uint geometryBufferIndex = getGeometryBufferIndex(instanceID, geometryID);
#if !VPT_SECONDARY_ONLY
    vec3 priorityBary = vec3(1.0-attribs.x-attribs.y, attribs.x, attribs.y);
    if (capturePrioritySurface(mainRay, geometryBufferIndex, gl_PrimitiveID, priorityBary, gl_HitTEXT)) {
        vec3 previous;
        if (loadPreviousScenePos(geometryBufferIndex, gl_PrimitiveID, priorityBary, previous)) {
            mainRay.prevScenePos = previous;
            mainRay.hasPrevScenePos = 1u;
        }
        return;
    }
#endif
    if (geometryBackfaceDebug(mainRay, instanceAppearances.values[geometryBufferIndex].materialFlags)) return;

    uint i0, i1, i2;
    MaterialVertex m0, m1, m2;
    PositionVertex p0, p1, p2;
    loadTriangle(geometryBufferIndex, gl_PrimitiveID, i0, i1, i2,
        p0, p1, p2, m0, m1, m2);
    if (!selectMainSurfaceLayer(mainRay,geometryBufferIndex,gl_PrimitiveID,
        vec3(1.0-attribs.x-attribs.y,attribs),gl_HitKindEXT==gl_HitKindFrontFacingTriangleEXT,
        sceneCameraPosition(gl_WorldRayOriginEXT, worldUBO),gl_WorldRayDirectionEXT,worldUBO.seed,gl_HitTEXT,
        mat3(sceneCameraPose(gl_ObjectToWorldEXT, worldUBO)),p0,p1,p2,m0,m1,m2)) { raySetStop(mainRay, true); return; }


    vec3 baryCoords = vec3(1.0 - (attribs.x + attribs.y), attribs.x, attribs.y);
    interpolateColourField(m0,m1,m2,baryCoords);
    vec3 planeHitWorldPos = sceneCameraPosition(gl_WorldRayOriginEXT, worldUBO) + gl_WorldRayDirectionEXT * gl_HitTEXT;
    vec3 baseViewDir = -mainRay.direction;

    uint packedData = m0.packedData;
    bool useColorLayer = hasColorLayer(packedData);
    bool colorLayerMix = hasColorLayerMix(packedData);
    bool useTexture = hasTexture(packedData);
    bool useGlint = hasGlint(packedData);
    bool useOverlay = hasOverlay(packedData);
    vec4 colorLayerValue = useColorLayer ?
                               baryCoords.x * m0.colorLayer + baryCoords.y * m1.colorLayer + baryCoords.z * m2.colorLayer :
                               vec4(1.0);
    vec3 flywheelLocalPosition = baryCoords.x * p0.pos + baryCoords.y * p1.pos + baryCoords.z * p2.pos;
    vec3 flywheelLocalNormal = normalize(baryCoords.x * m0.norm + baryCoords.y * m1.norm
        + baryCoords.z * m2.norm);
    ivec2 flywheelLightUv = ivec2(round(baryCoords.x * vec2(m0.lightUV)
        + baryCoords.y * vec2(m1.lightUV) + baryCoords.z * vec2(m2.lightUV)));
    applyFlywheelFragmentLighting(geometryBufferIndex, flywheelLocalPosition,
        flywheelLocalNormal, colorLayerValue, flywheelLightUv);
    vec3 colorLayer = colorLayerValue.rgb;
    uint bounce = rayBounce(mainRay);

    float albedoEmission =
        baryCoords.x * m0.albedoEmission + baryCoords.y * m1.albedoEmission + baryCoords.z * m2.albedoEmission;
    uint textureID = m0.textureID;
    uint alphaMode = getAlphaMode(packedData);
    bool textSurface = isTextMode(alphaMode);
    uint coordinate = getCoordinate(packedData);
    raySetReceiveOnlyReceiver(mainRay, coordinate == 1u);

    vec2 textureUV = vec2(0.0);
    TextureMapEntry textureMap = TextureMapEntry(-1, -1, -1);
    vec2 atlasUvMin = vec2(0.0);
    vec2 atlasUvMax = vec2(0.0);
    float lod = 0.0;
    vec3 dposdu = vec3(1.0, 0.0, 0.0);
    vec3 dposdv = vec3(0.0, 1.0, 0.0);
    bool hasHeightMapSurface = false;
    float maxDepthWorld = 0.0;
    mat3 objectToWorld = mat3(sceneCameraPose(gl_ObjectToWorldEXT, worldUBO));
    mat3 normalMatrix = mat3(gl_WorldToObject3x4EXT);
    vec3 baseGeoNormal =
        normalizeF(normalMatrix * cross(p1.pos - p0.pos, p2.pos - p0.pos), vec3(0.0, 1.0, 0.0));
    vec3 planeGeoNormal = baseGeoNormal;
    vec3 dPduWorld = objectToWorld * dposdu;
    vec3 dPdvWorld = objectToWorld * dposdv;
    bool isWaterMaterial = materialIsWater(m0);
    bool hasFftWaterSurface = false;
#if !VPT_SECONDARY_ONLY
#ifdef RADIANCE_NO_HEIGHT_SURFACE
    bool parallaxEnabled = false;
#else
    bool parallaxEnabled = VPT_ENABLE_PARALLAX != 0;
#endif
#endif
    bool useRealisticWaterSurface = VPT_WATER_SURFACE_MODE == 1u;

    if (useTexture) {
        textureMap = mapping.entries[textureID];
        textureUV = materialTextureUv(m0, baryCoords.x * m0.textureUV + baryCoords.y * m1.textureUV + baryCoords.z * m2.textureUV);
        atlasUvMin = min(m0.textureUV, min(m1.textureUV, m2.textureUV));
        atlasUvMax = max(m0.textureUV, max(m1.textureUV, m2.textureUV));

        float coneRadiusWorld = mainRay.coneWidth + gl_HitTEXT * mainRay.coneSpread;
        computedposduDv(p0.pos, p1.pos, p2.pos, m0.textureUV, m1.textureUV, m2.textureUV, dposdu, dposdv);
        dPduWorld = objectToWorld * dposdu;
        dPdvWorld = objectToWorld * dposdv;
        vec2 uv1 = m1.textureUV - m0.textureUV, uv2 = m2.textureUV - m0.textureUV;
        if (abs(uv1.x * uv2.y - uv1.y * uv2.x) < 1e-12) {
            // Degenerate UVs normalize after the object transform; keep that fallback.
            lod = lodWithObjectCone(textures[nonuniformEXT(textureID)], coneRadiusWorld, objectToWorld,
                p0.pos, p1.pos, p2.pos, m0.textureUV, m1.textureUV, m2.textureUV);
        } else {
            lod = rayConeLod(vec2(textureSize(textures[nonuniformEXT(textureID)], 0)), coneRadiusWorld, dPduWorld, dPdvWorld);
        }
        planeGeoNormal = normalizeF(cross(dPduWorld, dPdvWorld), baseGeoNormal);
        baseGeoNormal = planeGeoNormal;
        if (dot(baseGeoNormal, baseViewDir) < 0.0) { baseGeoNormal = -baseGeoNormal; }

        if (textureMap.flag >= 0) {
            ivec4 flags = ivec4(round(sampleTexture(textures[nonuniformEXT(textureMap.flag)], textureUV, ceil(lod), false) * 255.0));
            isWaterMaterial = isWaterMaterial || (flags.r & 0x1) > 0;
            textureMap = sourceMaterialMapsWithPresence(textureMap, uint(flags.g));
        }
        hasFftWaterSurface = (useRealisticWaterSurface && isWaterMaterial && abs(planeGeoNormal.y) > 0.75);


#if !VPT_SECONDARY_ONLY
        if (!isWaterMaterial && parallaxEnabled && bounce == 0u && textureMap.normal >= 0 && !textSurface) {
            maxDepthWorld = heightMapMaxDepthWorld(atlasUvMin, atlasUvMax, dPduWorld, dPdvWorld);
            hasHeightMapSurface =
                maxDepthWorld > heightMapMinWorldDepth && dot(baseViewDir, baseGeoNormal) > VPT_PARALLAX_MIN_VIEW_DOT;
        }
#endif
    } else {
        dPduWorld = objectToWorld * dposdu;
        dPdvWorld = objectToWorld * dposdv;
    }
    if (dot(baseGeoNormal, baseViewDir) < 0.0) { baseGeoNormal = -baseGeoNormal; }
    vec3 sourceShadingNormal = vertexBrdfNormal(packedData, m0.norm, m1.norm, m2.norm,
                                               baryCoords, normalMatrix, baseGeoNormal);
#if VPT_SECONDARY_ONLY
    const bool traceLocalHeight = false;
#else
    vec3 cameraOrigin = vec3(worldUBO.cameraEffectedViewMatInv * vec4(0.0, 0.0, 0.0, 1.0));
    bool traceLocalHeight =
        hasHeightMapSurface && (lod == 0.0 || distance(planeHitWorldPos, cameraOrigin) <= VPT_PARALLAX_CLOSE_DISTANCE) &&
        !hasFftWaterSurface;
#endif

    HeightMapHit initialHit;
    initialHit.hit = false;
    initialHit.sideWall = false;
    initialHit.edgeWall = false;
    initialHit.t = 0.0;
    initialHit.uv = textureUV;
    initialHit.depth = 0.0;
    initialHit.geometricNormal = baseGeoNormal;
#if !VPT_SECONDARY_ONLY
    if (traceLocalHeight) {
        HeightMapHit tracedInitialHit;
        if (traceHeightMapCapped(textures[nonuniformEXT(textureMap.normal)], atlasUvMin, atlasUvMax, textureUV, 0.0,
                                 gl_WorldRayDirectionEXT, dPduWorld, dPdvWorld, baseGeoNormal, maxDepthWorld,
                                 VPT_PBR_SAMPLING_MODE, VPT_PARALLAX_PRIMARY_MAX_STEPS, tracedInitialHit)) {
            initialHit = tracedInitialHit;
        }
    }
#endif

    vec3 hitWorldPos = planeHitWorldPos + gl_WorldRayDirectionEXT * initialHit.t;
    float actualHitT = gl_HitTEXT + initialHit.t;

    mainRay.hitT = actualHitT;
    mainRay.coneWidth += actualHitT * mainRay.coneSpread;
    mainRay.directLightRadiance = vec3(0.0);
    mainRay.hasPrevScenePos = 0u;
#if !VPT_SECONDARY_ONLY
    vec3 previousLocal0, previousLocal1, previousLocal2;
    mat4 previousTransform;
    if (bounce == 0u || rayReconstructionQuery(mainRay)) {
        if (loadPreviousSceneTriangle(geometryBufferIndex, gl_PrimitiveID, uvec3(i0, i1, i2), p0.pad0,
            previousLocal0, previousLocal1, previousLocal2, previousTransform)) {
            vec3 local = baryCoords.x * previousLocal0 + baryCoords.y * previousLocal1 + baryCoords.z * previousLocal2;
            mainRay.prevScenePos = mat3(previousTransform) * local + previousTransform[3].xyz;
            mainRay.hasPrevScenePos = 1u;
        }
    }
#endif

    vec3 glint = vec3(0.0);
    if (useGlint) {
        vec2 glintUV = baryCoords.x * m0.glintUV + baryCoords.y * m1.glintUV + baryCoords.z * m2.glintUV;
        glintUV = transformGlintUv(worldUBO.textureMat, glintUV, m0.packedData);
        glint = sampleTexture(textures[nonuniformEXT(m0.glintTexture)], glintUV, false).rgb;
    }
    glint *= glint;

    vec3 viewDir = -gl_WorldRayDirectionEXT;

    bool opaqueCacheChecked = false;
#if RADIANCE_SHARC_HIT_QUERY
    opaqueCacheChecked = (mainRay.stateBits & rayCacheQueryBit) != 0u && !rayReceiveOnlyReceiver(mainRay)
        && !rayReconstructionQuery(mainRay) && !isWaterMaterial && !isTransmissionAlphaMode(alphaMode);
#endif
    SampledSurface surface;
    if (sampleSurfaceState(m0, useTexture, textureID, textureMap, atlasUvMin, atlasUvMax, initialHit.uv, lod, alphaMode, sourceDrawColour(geometryBufferIndex), getSourceAlphaRule(packedData),
                       colorLayerMix, colorLayerValue, colorLayer, glint, useOverlay, m0.overlayUV, dPduWorld, dPdvWorld,
                       baseGeoNormal, sourceShadingNormal, hasVertexShadingNormal(packedData),
                       traceLocalHeight, maxDepthWorld, initialHit, hitWorldPos, viewDir,
                       isWaterMaterial, hasFftWaterSurface, all(equal(initialHit.uv, textureUV)), opaqueCacheChecked, surface)) return;

    mainRay.normal = surface.shadingNormal;
    rayStoreMaterial(mainRay, surface.albedoValue, surface.mat.f0, surface.mat.roughness, surface.mat.metallic,
                     surface.mat.transmission, surface.mat.ior, surface.mat.emission);
    rayStoreCoverage(mainRay, surface.coverageAlpha, isCoverageAlphaMode(alphaMode) && surface.mat.transmission <= EPS);

    if (prepareImagingMedium(mainRay, surface.mat.transmission, surface.mat.ior, surface.albedoValue,
        instanceAppearances.values[geometryBufferIndex].materialFlags,
        gl_HitKindEXT == gl_HitKindFrontFacingTriangleEXT,
        (isWaterMaterial || isLodMaterial(m0)) ? normalMatrix * (baryCoords.x * m0.norm + baryCoords.y * m1.norm + baryCoords.z * m2.norm) : vec3(0.0), surface.geometricNormal, actualHitT, geometryBufferIndex, gl_PrimitiveID, isWaterMaterial,
        baryCoords.x*p0.pos+baryCoords.y*p1.pos+baryCoords.z*p2.pos,
        max(vec3(0.000001),0.000000476837158203125 *
            (abs(p0.pos)*baryCoords.x+abs(p1.pos)*baryCoords.y+abs(p2.pos)*baryCoords.z)),
        baseGeoNormal, gl_HitTEXT, gl_WorldRayOriginEXT, gl_WorldRayDirectionEXT)) {
        if ((mainRay.boundaryFlags & mediumOpaqueProbePending) == mediumOpaqueProbePending) {
            dmat3 linear = dmat3(mat3(sceneCameraPose(gl_ObjectToWorldEXT, worldUBO)));
            dvec3 a = linear * dvec3(p0.pos) + dvec3(sceneCameraPose(gl_ObjectToWorldEXT, worldUBO)[3]);
            dvec3 n = normalize(cross(linear * (dvec3(p1.pos) - dvec3(p0.pos)),
                                      linear * (dvec3(p2.pos) - dvec3(p0.pos))));
            dvec3 hit = dvec3(sceneCameraPosition(gl_WorldRayOriginEXT, worldUBO)) + double(gl_HitTEXT) * dvec3(gl_WorldRayDirectionEXT);
            // Preserve only the small perpendicular correction in the pending payload.
            mainRay.prevScenePos = vec3(dot(a - hit, n) * n);
        }
        return;
    }

#if !VPT_SECONDARY_ONLY
    if (mainRay.hasPrevScenePos != 0u && (rayReconstructionQuery(mainRay)
#if VPT_RECONSTRUCTION_GUIDES
        || bounce == 0u
#endif
    )) {
        bool deltaSurface = reconstructionMayStoreDeltaSurface(surface.mat.transmission, surface.mat.roughness,
            surface.mat.metallic, surface.mat.f0);
        if (rayReconstructionQuery(mainRay) || deltaSurface) {
            // Keep history relative to the actual traced endpoint, including non-delta guide endpoints.
            vec3 local = baryCoords.x * p0.pos + baryCoords.y * p1.pos + baryCoords.z * p2.pos;
            vec3 localDisplacement = baryCoords.x * (previousLocal0 - p0.pos) +
                baryCoords.y * (previousLocal1 - p1.pos) + baryCoords.z * (previousLocal2 - p2.pos);
            mainRay.prevScenePos = reconstructionInterfaceDisplacement(gl_ObjectToWorldEXT, previousTransform,
                worldUBO.sceneCameraOffset.xyz, local, localDisplacement);
            mainRay.hasPrevScenePos |= reconstructionInterfaceDisplacementBit;
        }
        if (deltaSurface) {
            vec3 previousNormal = reconstructionPreviousNormal(surface.shadingNormal,
                mat3(sceneCameraPose(gl_ObjectToWorldEXT, worldUBO)) * (p1.pos - p0.pos), mat3(sceneCameraPose(gl_ObjectToWorldEXT, worldUBO)) * (p2.pos - p0.pos),
                mat3(previousTransform) * (previousLocal1 - previousLocal0),
                mat3(previousTransform) * (previousLocal2 - previousLocal0));
            // Quantize the change, so a stationary tilted normal keeps the same
            // precision on both sides of the temporal reconstruction.
#if VPT_SPARSE_GUIDE_READER
            mainRay.directLightRadiance = previousNormal - mainRay.normal;
#else
            imageStore(rayMaterialStateImage, rayMaterialStateCoord(3), vec4(previousNormal - mainRay.normal, 0.0));
#endif
            mainRay.hasPrevScenePos |= reconstructionPreviousNormalBit;
        }
    }
#endif
    // Guide-only paths sample actual material/geometry and medium boundaries,
    // but do not evaluate lights, populate SHARC, or overwrite emission AOVs.
#if VPT_GUIDE_HIT_ONLY
    raySetStop(mainRay, true);
#else
#if !VPT_SECONDARY_ONLY
    if (rayReconstructionQuery(mainRay)) { raySetStop(mainRay, true); return; }
#endif

    if (!opaqueCacheChecked && finishCachedSurface(mainRay, surface.worldPos, worldUBO.cameraPos.xyz, surface.mat.transmission)) return;
    mainRay.scatterRoughness = surface.mat.roughness;

    SampledSurface currentSurface = surface;
    vec3 emissiveOverlay = sampleEmissiveOverlay(eyeOverlayTextureForQuery(m0.emissiveOverlayTextureID, instanceAppearances.values[geometryBufferIndex].materialFlags, gl_HitKindEXT == gl_HitKindFrontFacingTriangleEXT, rayDirectImage(mainRay)), initialHit.uv, lod, sourceEyeColour(geometryBufferIndex));
    vec3 currentViewDir = viewDir;
    PendingCelestialLight pendingLight;
    bool hasPendingSun = false, continuePath = false;
    for (int localBounce = 0; localBounce < 1; ++localBounce) {
        vec3 emissionRadiance = materialEmissionRadiance(currentSurface.tint, currentSurface.mat.emission) * mainRay.throughput;
        emissionRadiance += currentSurface.tint * albedoEmission * mainRay.throughput * lodEmissionWeight(geometryBufferIndex,gl_PrimitiveID,currentSurface.worldPos);
        emissionRadiance += emissiveOverlay * mainRay.throughput;
        emissionRadiance += currentSurface.glintRadiance * mainRay.throughput;
        // The reconstruction AOV must contain exactly the emission used by PT,
        // including gain, source layers and path weight. Only camera queries write it.
#if !VPT_SECONDARY_ONLY
        if ((mainRay.stateBits & rayPrimaryEmissionCaptureBit) != 0u)
            imageStore(primaryEmissionImage, ivec2(gl_LaunchIDEXT.xy), vec4(emissionRadiance, 1.0));
#endif
        mainRay.radiance += emissionRadiance;

        if (rayShouldContinue(mainRay)) {
            float side = dot(mainRay.direction, baseGeoNormal) >= 0.0 ? 1.0 : -1.0;
            mainRay.origin = planeHitWorldPos + baseGeoNormal * (side * 0.0002);
            mainRay.previousBsdfPdf = -1.0;
            raySetLobeType(mainRay, 2u);
            return;
        }

        hasPendingSun =
            prepareSurfaceDirectLight(pendingLight, currentSurface, currentViewDir, textureUV, planeHitWorldPos, atlasUvMin, atlasUvMax,
                                     dPduWorld, dPdvWorld, baseGeoNormal, traceLocalHeight,
                                     textureMap.normal, maxDepthWorld, hasFftWaterSurface);
        mainRay.radiance += sampleLayeredWorldLight(currentSurface.mat,currentSurface.worldPos,currentSurface.shadingNormal,currentViewDir);
        mainRay.radiance += sampleLodLight(currentSurface.mat,currentSurface.worldPos,currentSurface.shadingNormal,currentViewDir);

        // The caller has no remaining segment. Keep this surface's lighting but
        // avoid an unused BSDF draw, direction and medium-boundary continuation.
        if ((mainRay.stateBits & (rayTerminalBit | rayThinWallBit)) != 0u) break;

        bool transmissive = currentSurface.mat.transmission > EPS;
        vec3 sampleDir;
        float pdf;
        uint lobeType;
        vec3 bsdf;
        if (transmissive) {
#if VPT_SECONDARY_ONLY
            bool preselected = (firstDielectricSample & rayPreselectedDielectricTag) != 0u;
            float branchFloor = preselected ? VPT_TRANSPARENT_BRANCH_FLOOR : 0.0;
            float selection = preselected ? uintBitsToFloat(firstDielectricSample & ~rayPreselectedDielectricTag) : -1.0;
#else
            float branchFloor = VPT_TRANSPARENT_SPLIT_MODE == VPT_TRANSPARENT_SPLIT_MODE_BALANCED &&
                rayDirectImage(mainRay) && rayBounce(mainRay) == 0u ? VPT_TRANSPARENT_BRANCH_FLOOR : 0.0;
            // Equal quotas in each 2x2 preserve reflected highlights. The BSDF
            // still applies Fresnel / probability and excludes impossible lobes.
            if (branchFloor > 0.0 && balancedSmoothInterface(currentSurface.mat.roughness,
                    currentSurface.mat.f0.r, mainRay.boundaryEta)) branchFloor = 0.5;
            float selection = branchFloor > 0.0 ?
                dielectricBalancedSelection(gl_LaunchIDEXT.xy, worldUBO.samplingFrameIndex, worldUBO.samplingSeed) : -1.0;
#endif
            bool totalReflection;
            bsdf = sampleDielectricWithSelection(currentSurface.mat, -currentViewDir, currentSurface.shadingNormal, currentSurface.geometricNormal,
                mainRay.boundaryEta, branchFloor, selection, mainRay.seed, sampleDir, pdf, lobeType, totalReflection);
            if (cameraInternalStep(mainRay, totalReflection, uint(RADIANCE_REFLECTION_LIMIT)))
                mainRay.stateBits |= rayInternalChainBit;
        } else {
            bsdf = DisneySample(currentSurface.mat, currentViewDir, currentSurface.shadingNormal, sampleDir, pdf,
                                mainRay.seed, lobeType);
        }

        raySetLobeType(mainRay, lobeType);
        raySetIndirectVolumetricCloud(mainRay, vptShouldCaptureIndirectVolumetricCloud(lobeType, currentSurface.mat.roughness));
        raySetNoisy(mainRay, true);

        if (pdf <= 1e-6 || max(bsdf.r, max(bsdf.g, bsdf.b)) <= 1e-6) {
            break;
        }

        if (!transmissive && dot(sampleDir, currentSurface.geometricNormal) <= 0.0) {
            break;
        }

        mainRay.lastScatterOrigin = currentSurface.worldPos;
        mainRay.previousBsdfPdf = transmissive ? -1.0 : pdf;
        mainRay.throughput *= bsdf / max(pdf, 1e-4);

#if !VPT_SECONDARY_ONLY
        if (!traceLocalHeight)
#endif
        {
            if (hasFftWaterSurface) {
                mainRay.origin = offsetQueryOrigin(planeHitWorldPos, baseGeoNormal, sampleDir,
                    sceneTracePosition(planeHitWorldPos, worldUBO));
#if !VPT_SECONDARY_ONLY
            } else if (hasHeightMapSurface) {
                vec3 exitBasePos =
                    basePlaneWorldPosAtUv(currentSurface.uv, textureUV, planeHitWorldPos, dPduWorld, dPdvWorld);
                vec3 exitNormal = dot(sampleDir, baseGeoNormal) >= 0.0 ? baseGeoNormal : -baseGeoNormal;
                mainRay.origin = exitBasePos + exitNormal * 0.0002;
#endif
            } else {
                vec3 exitNormal = dot(sampleDir, currentSurface.geometricNormal) >= 0.0 ? currentSurface.geometricNormal :
                                                                                           -currentSurface.geometricNormal;
                mainRay.origin = currentSurface.worldPos + exitNormal * 0.0002;
            }
            mainRay.direction = sampleDir;
            continuePath = true;
            break;
        }

#if !VPT_SECONDARY_ONLY
        HeightMapHit localBounceHit;
        vec2 exitUv;
        float exitDepth;
        float exitDistance;
        bool localBlocked = traceLocalHeightIntersectionAndExit(
            textureMap.normal, atlasUvMin, atlasUvMax, dPduWorld, dPdvWorld, baseGeoNormal, maxDepthWorld,
            currentSurface, sampleDir, VPT_PARALLAX_SECONDARY_MAX_STEPS, localBounceHit, exitUv, exitDepth,
            exitDistance);
        if (!localBlocked) {
            vec3 exitBasePos =
                basePlaneWorldPosAtUv(exitUv, textureUV, planeHitWorldPos, dPduWorld, dPdvWorld) -
                baseGeoNormal * exitDepth;
            vec3 exitGeoNormal =
                localBounceHit.sideWall && localBounceHit.edgeWall ? localBounceHit.geometricNormal : baseGeoNormal;
            vec3 exitNormal = dot(sampleDir, exitGeoNormal) >= 0.0 ? exitGeoNormal : -exitGeoNormal;
            mainRay.origin = exitBasePos + exitNormal * 0.0002;
            mainRay.direction = sampleDir;
            continuePath = true;
            break;
        }

        // A blocked local path ends here. There is no next local hit to shade.
#endif
    }

    raySetStop(mainRay, !continuePath);
    if (hasPendingSun) {
        shadowRay.radiance = vec3(0.0);
        shadowRay.throughput = vec3(1.0);
        shadowRay.queryPadding = 0u;
        shadowRay.pad0 = pendingLight.source;
        traceRayEXT(topLevelAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT, pendingLight.mask, 0, 0, 0,sceneTracePosition(pendingLight.origin, worldUBO), 0.0001, pendingLight.direction, 1000.0, 1);
        vec3 directLight = shadowRay.radiance * pendingLight.weight;
        mainRay.directLightRadiance = directLight;
        mainRay.radiance += directLight;
    }
#endif
}
