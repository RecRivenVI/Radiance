#include "world_raygen_state.glsl"

#if VPT_PRIMARY_ONLY
#include "secondary_work.glsl"
#endif

void tracePrimary(vec3 eyePos,
                  vec3 orgDirection,
                  uint rayFlags,
                  int isHand,
                  inout MainRay rayState,
                  inout MediumHistory mediumHistory,
                  out FirstHitPayload firstHit) {
    firstHit.hitSky = false;
    firstHit.surfaceDepth = INF_DISTANCE;
    firstHit.viewDepth = INF_DISTANCE;
    firstHit.firstHitLinearDepth = INF_DISTANCE;
    firstHit.tracedDistance = 0.0;
    firstHit.startBounce = 0;
    firstHit.incomingDirection = vec3(0.0);
    firstHit.outgoingDirection = vec3(0.0);
    firstHit.normal = vec3(0.0);
    firstHit.worldPos = vec3(0.0);
    firstHit.crumbling = vec3(1.0);

    bool surfaceDepthSampled = false;
    for (int step = 0; step < RADIANCE_FREE_CONTINUATIONS; ++step) {
        if (step > 0) {
            rayAdvanceQuery(rayState, mediumHistory);
            raySetCoverageCapture(rayState, false);
        }
        resetMainRay(rayState, 0);

        float len;
        uint mask;
        uint missId;
        preparePrimary(step, isHand, rayQueryPurpose(rayState), rayReceiveOnlyReceiver(rayState), len, mask, missId);

        vec3 tracedOrigin = rayState.origin;
        vec3 tracedDirection = rayState.direction;
        mainRay = rayState;
        observeSharc(2u);
        mainRay.stateBits = uiPrimaryTraceState(mainRay.stateBits, uint(step));
        mainRay.stateBits |= rayPrimaryEmissionCaptureBit;
        traceImagingRay( queryTraversalFlags(rayQueryPurpose(mainRay), rayFlags), mask, 1, 0, missId, mainRay.origin, 0.0, mainRay.direction, (isHand != 0 && step == 0 ? len : imagingTraceLimit(mainRay, len)), 0);
        mainRay.stateBits &= ~(rayUiPrimaryBit | rayPrimaryEmissionCaptureBit);
        rayState = mainRay;


        if (!surfaceDepthSampled && !rayShouldContinue(rayState)) {
            firstHit.surfaceDepth = rayState.hitT == INF_DISTANCE ? INF_DISTANCE : firstHit.tracedDistance + rayState.hitT;
            surfaceDepthSampled = true;
            if (rayState.hitT != INF_DISTANCE) {
                vec3 hitPos = eyePos + orgDirection * firstHit.surfaceDepth;
                hitPos -= worldUBO.cameraViewMatInv[3].xyz;
                firstHit.firstHitLinearDepth = -(mat3(worldUBO.cameraEffectedViewMat) * hitPos).z;
            }
        }

        if (rayState.hitT == INF_DISTANCE) {
            firstHit.hitSky = true;
            firstHit.startBounce = 1;
            return;
        }

        firstHit.tracedDistance += rayState.hitT;
        firstHit.startBounce = 1;

        if (rayShouldContinue(rayState)) {
            // A crumbling continuation returns its factor plus one in the otherwise unused direct-light field.
            if (rayState.directLightRadiance.x > 0.0) {
                firstHit.crumbling *= rayState.directLightRadiance - vec3(1.0);
            }
            if (!rayContinuationProgress(rayState, tracedOrigin, tracedDirection)) { raySetStop(rayState,true); break; }
            continue;
        }

        firstHit.incomingDirection = tracedDirection;
        firstHit.outgoingDirection = rayState.direction;
        firstHit.normal = rayState.normal;
        firstHit.worldPos = tracedOrigin + tracedDirection * rayState.hitT;
        break;
    }

    vec3 virtualOrigin = eyePos + orgDirection * firstHit.tracedDistance;
    firstHit.viewDepth = -(worldUBO.cameraEffectedViewMat * vec4(virtualOrigin, 1.0)).z;
}

#if !VPT_PRIMARY_ONLY
#include "transparent_branch.glsl"
#endif

#if !VPT_SPARSE_GUIDE_WRITER
#include "util/reconstruction_raygen.glsl"
#endif
#if VPT_SPARSE_GUIDE_WRITER
#include "surface_work_input.glsl"
#elif VPT_STAGED_OPTICAL_GUIDES && VPT_RECONSTRUCTION_GUIDES && RADIANCE_COVERAGE_MODE != 2
#include "guide_input.glsl"
#endif


#if !VPT_PRIMARY_ONLY
#include "world_secondary.glsl"

void traceTransparent(inout MainRay transparentRay,
                      inout MediumHistory mediumHistory,
                      int startBounce,
                      int isHand,
   #if USE_SHARC && SHARC_QUERY
                         inout int sharcDebugBounceCount,
                      inout bool sharcDebugCacheHit,
#endif
                      out bool hasTransparentSecondHit,
                      out float transparentSecondHitDistance, out float resolvedHitDistance) {
    traceSecondary(transparentRay, mediumHistory, startBounce, isHand,
#if USE_SHARC && SHARC_QUERY
                  sharcDebugBounceCount, sharcDebugCacheHit,
#endif
                  hasTransparentSecondHit, transparentSecondHitDistance, resolvedHitDistance);
}

#endif

#if USE_SHARC && SHARC_UPDATE
#if RADIANCE_SHARC_ACTIVE_RESOLVE
#include "util/sharc_active_pages.glsl"
#endif
void traceSharcUpdate(
    ivec2 pixel, vec2 resolution, vec3 origin, vec3 direction, float fovY, float fovX, uint rayFlags) {
    SharcParameters sharcParameters = makeSharcParameters();
    MediumHistory mediumHistory = MediumHistory(0u, 0u);
    SharcState sharcState;
    SharcInit(sharcState);

    initMainRay(origin, direction, worldUBO.seed ^ sharcConfig.frameIndex, coneSpreadFromFov(fovY, fovX, resolution), resolution,
                    mainRay);
    uint firstDielectricSample = 0u;
    if (VPT_TRANSPARENT_SPLIT_MODE == VPT_TRANSPARENT_SPLIT_MODE_BALANCED) {
        // The update dispatch has its own sampling grid. Preserve its first
        // dielectric draw without evaluating the screen sequence in the hit shader.
        float selection = dielectricBalancedSelection(gl_LaunchIDEXT.xy, worldUBO.samplingFrameIndex, worldUBO.samplingSeed);
        firstDielectricSample = floatBitsToUint(selection) | rayPreselectedDielectricTag;
    }
    for (int b = 0; b <= RADIANCE_PATH_EVENTS; ++b) {
        if (b != 0 && !rayAdvanceQuery(mainRay, mediumHistory)) break;
        resetMainRay(mainRay, b);
        raySetTerminal(mainRay, b == RADIANCE_PATH_EVENTS);
        mainRay.throughput = vec3(1.0);
        mainRay.surfaceThroughput = vec3(1.0);
        mainRay.radiance = vec3(0.0);

        uint mask = cacheUpdateMask(rayQueryPurpose(mainRay), worldUBO.isFirstPerson > 0);
        float len = (b <= 1) ? 1000.0 : 384.0;

        vec3 tracedOrigin, tracedDirection;
        for (int continuation = 0; ; ++continuation) {
            if (b == 0 && rayDirectImage(mainRay)) mainRay.pad0 = firstDielectricSample;
            tracedOrigin=mainRay.origin; tracedDirection=mainRay.direction;
            traceImagingRay( queryTraversalFlags(rayQueryPurpose(mainRay), rayFlags), mask, 1, 0, VPT_WORLD_NO_VOLUMETRIC_MISS_INDEX,
                    mainRay.origin, 0.0, mainRay.direction, len, 0);
            observeUpdatePathSegment(b,max(mainRay.throughput.r,max(mainRay.throughput.g,mainRay.throughput.b)));
            if (!rayShouldContinue(mainRay)) break;
            // Keep the accumulated thin-wall weight until the cache vertex or miss.
            if (continuation + 1 >= RADIANCE_FREE_CONTINUATIONS ||
                !rayContinuationProgress(mainRay,tracedOrigin,tracedDirection)) {raySetStop(mainRay,true);break;}
            resetMainRay(mainRay,b);
            raySetTerminal(mainRay, b == RADIANCE_PATH_EVENTS);
        }

        if (b == 0) {
            observeSharc(5u);
            observeSharc(mainRay.hitT == INF_DISTANCE ? 6u : 7u);
            if (mainRay.hitT < .75) observeSharc(4u);
        }

        if (rayThinWall(mainRay)) observeTransportCounter(RADIANCE_AUDIT_UPDATE_THIN_ENDPOINTS);
        if (mainRay.hitT == INF_DISTANCE) {
            SharcUpdateMiss(sharcParameters, sharcState, mainRay.radiance);
            break;
        }

        if ((mainRay.stateBits & rayCacheTransparentBit) != 0u) {
            observeTransportCounter(RADIANCE_AUDIT_UPDATE_TRANSPARENT+min(uint(b),uint(RADIANCE_AUDIT_BOUNCES-1)));
            // An uncached dielectric is still part of light transport. Propagate
            // its local emission and segment/BSDF weight to earlier cache vertices.
            SharcUpdateMiss(sharcParameters, sharcState, mainRay.radiance);
            SharcSetThroughput(sharcState, max(mainRay.throughput, vec3(0.0)));
            mainRay.throughput = vec3(1.0);
            mainRay.radiance = vec3(0.0);
            if (rayShouldStop(mainRay)) { break; }
            continue;
        }

        SharcHitData sharcHitData;
        sharcHitData.positionWorld = tracedOrigin + tracedDirection * mainRay.hitT + sharcConfig.cameraPosition.xyz;
        sharcHitData.normalWorld = mainRay.normal;
        vec3 arriving = mainRay.surfaceThroughput;
        SharcSetThroughput(sharcState, max(arriving, vec3(0.0)));
        bool accepted = SharcUpdateHit(sharcParameters, sharcState, sharcHitData,
            sharcLocalValue(mainRay.radiance, arriving), rand(mainRay.seed));
        observeTransportCounter((accepted ? RADIANCE_AUDIT_UPDATE_ACCEPTED : RADIANCE_AUDIT_UPDATE_REJECTED)+min(uint(b),uint(RADIANCE_AUDIT_BOUNCES-1)));
#if RADIANCE_SHARC_ACTIVE_RESOLVE
        uint entry = sharcState.cacheIndices[0];
        if (entry < sharcConfig.capacity) markSharcResolvePage(entry, sharcConfig.lockAddress);
#endif
        if (!accepted) { break; }

        SharcSetThroughput(sharcState, max(sharcLocalValue(mainRay.throughput, arriving), vec3(0.0)));
        mainRay.throughput = vec3(1.0);
        mainRay.radiance = vec3(0.0);
        if (rayShouldStop(mainRay)) { break; }
    }
}
#endif

#if !VPT_STAGED_COVERAGE_BACKGROUND
#include "coverage_lighting.glsl"
#endif

void main() {
    ivec2 pixel = ivec2(gl_LaunchIDEXT.xy);
    vec2 resolution = vec2(gl_LaunchSizeEXT.xy);
#if SHARC_UPDATE && USE_SHARC
    vec2 fullResolution = vec2(imageSize(outputImage));
    ivec2 block = ivec2(gl_LaunchIDEXT.xy);
    uint downsampleFactor = max(sharcConfig.updateDownsampleFactor, 1u);
    uint blockHash = xxhash32(uvec3(uint(block.x), uint(block.y), sharcConfig.frameIndex ^ worldUBO.seed));
    ivec2 selectedOffset =
        ivec2(int(blockHash % downsampleFactor), int((blockHash / downsampleFactor) % downsampleFactor));
    pixel = block * int(downsampleFactor) + selectedOffset;
    resolution = fullResolution;
    if (pixel.x >= int(resolution.x) || pixel.y >= int(resolution.y)) { return; }
#endif
    vec2 pixelCenter = vec2(pixel) + 0.5;
    pixelCenter += worldUBO.cameraJitter;

    float fovY = fovYFromProj(worldUBO.cameraProjMat);
    float fovX = fovXFromProj(worldUBO.cameraProjMat);

    vec3 origin;
    vec3 direction;
    buildWorldCameraRay(worldUBO, pixelCenter, resolution, origin, direction);
    const vec3 eyePos = origin;
    const vec3 orgDirection = direction;

    const uint rayFlags = VPT_RAY_FLAGS;

#if USE_SHARC && SHARC_UPDATE
    traceSharcUpdate(pixel, resolution, origin, direction, fovY, fovX, rayFlags);
    return;
#else
    float surfaceDepth = INF_DISTANCE;
    bool psrHitSky = false;
    vec3 psrHitPosition;

    MaterialInfo firstHitMat;
    bool hasSecondHit = false;
    float distFirstToSecond = 0.0;
    float resolvedDistance = 0.0, reflectionResolvedDistance = 0.0, transmissionResolvedDistance = 0.0;
    bool isFirstHitNoisy = false;
    bool isFirstHitDiffuse = false;
    bool isFirstHitRefraction = false;
    bool isFirstHitTransparent = false;
    vec3 firstHitEmission = vec3(0.0);
    vec3 firstHitDirectRadiance = vec3(0.0);
    vec3 firstHitIndirectRadiance = vec3(0.0);
    vec3 firstHitIncomingDirection = vec3(0.0);
    vec3 firstHitOutgoingDirection = vec3(0.0);
    vec3 firstHitNormal = vec3(0.0);
    vec3 firstHitWorldPos = vec3(0.0);
    vec3 transparentReflectionRadiance = vec3(0.0);
    vec3 transparentRefractionRadiance = vec3(0.0);
    bool hasTransparentReflection = false;
    bool hasTransparentRefraction = false;
    float transmissionHitDistance = 0.0;
    bool hasTransparentReflectionSecondHit = false;
    float transparentReflectionSecondHitDistance = 0.0;
    bool useTransparentSplit = false;
#if VPT_PRIMARY_ONLY
    bool hasWork = false;
    SecondaryWorkEntry next;
#endif
#    if SHARC_QUERY && USE_SHARC
    int sharcDebugBounceCount = 0;
    bool sharcDebugCacheHit = false;
    observeSharc(3u);
#    endif

    imageStore(firstHitBaseEmissionImage, pixel, vec4(0.0));
    MediumHistory mediumHistory = MediumHistory(0u, 0u);
    MainRay selectedRay;
    initMainRay(origin, direction, worldUBO.seed ^ 0x9E3779B9u, coneSpreadFromFov(fovY, fovX, resolution), resolution, selectedRay);
    raySetCoverageCapture(selectedRay, RADIANCE_COVERAGE_MODE != 0u);
    FirstHitPayload selectedFirstHit;
    // The hand query misses on almost every pixel. An inline traversal with the same mask, flags
    // and interval sees exactly the candidates the pipeline trace would; without one, that trace
    // can only run the miss shader, whose result the world query below discards.
    bool handCandidate;
    {
        rayQueryEXT handQuery;
        rayQueryInitializeEXT(handQuery, topLevelAS, queryTraversalFlags(queryDirect, rayFlags), queryReceiveOnly,sceneTracePosition(origin, worldUBO), 0.0, direction, 10.0);
        handCandidate = rayQueryProceedEXT(handQuery);
        if (handCandidate) rayQueryTerminateEXT(handQuery);
        else handCandidate = rayQueryGetIntersectionTypeEXT(handQuery, true) != gl_RayQueryCommittedIntersectionNoneEXT;
    }
    int isHand = 0;
    if (handCandidate) {
        tracePrimary(eyePos, orgDirection, rayFlags, 1, selectedRay, mediumHistory, selectedFirstHit);
        isHand = selectedFirstHit.surfaceDepth != INF_DISTANCE ? 1 : 0;
    }
    if (isHand == 0) {
        initMainRay(origin, direction, worldUBO.seed, coneSpreadFromFov(fovY, fovX, resolution), resolution, selectedRay);
        raySetCoverageCapture(selectedRay, RADIANCE_COVERAGE_MODE != 0u);
        tracePrimary(eyePos, orgDirection, rayFlags, 0, selectedRay, mediumHistory, selectedFirstHit);
    }
    uint coverageGuide = 0u;
#if RADIANCE_COVERAGE_MODE == 0
    if (selectedRay.pad0 != 0u && isHand == 0 && !exportOutput(16u)) {
        coverageGuide = selectedRay.pad0;
        if (selectedFirstHit.hitSky) coverageGuide |= coverageGuideVisible;
    }
    selectedRay.pad0 = 0u;
#endif
    mainRay = selectedRay;

    float coverageAlpha = rayLoadCoverage(mainRay);
    bool blendCoverage = coverageAlpha < 1.0;
#if VPT_STAGED_COVERAGE_BACKGROUND
    if (blendCoverage) writeCoverageSeed(ivec2(pixel), mainRay, selectedFirstHit.worldPos,
        selectedFirstHit.incomingDirection, selectedFirstHit.viewDepth, coverageAlpha, isHand);
#endif
    // Deterministic split still forks its sibling medium history.
    MediumHistory coverageHistory = forkMediumHistory(mainRay, mediumHistory, 1u);
#if !VPT_SPARSE_GUIDE_WRITER || RADIANCE_COVERAGE_MODE == 1
    MainRay coverageSourceRay = mainRay;
#endif
    raySetCoverageCapture(mainRay, false);
    vec3 coverageBackground = vec3(0.0);
#if !VPT_STAGED_COVERAGE_BACKGROUND
    float coverageBackgroundHitDistance = 0.0;
#endif
    vec3 coverageForegroundSpecular = vec3(0.0);
    bool hitSky = selectedFirstHit.hitSky;
    imageStore(postStarCloudTransmittanceImage, pixel, vec4(hitSky ? clamp(mainRay.directLightRadiance.x, 0.0, 1.0) : 1.0));
    float viewDepth = selectedFirstHit.viewDepth;
    int startBounce = selectedFirstHit.startBounce;
    firstHitIncomingDirection = selectedFirstHit.incomingDirection;
    firstHitOutgoingDirection = selectedFirstHit.outgoingDirection;
    firstHitNormal = selectedFirstHit.normal;
    firstHitWorldPos = selectedFirstHit.worldPos;
    surfaceDepth = selectedFirstHit.surfaceDepth;

    imageStore(firstHitDepthImage, pixel, vec4(selectedFirstHit.firstHitLinearDepth));

    dvec3 currCameraPos = worldUBO.cameraPos.xyz;
    dvec3 lastCameraPos = lastWorldUBO.cameraPos.xyz;
    vec3 cameraDelta = vec3(currCameraPos - lastCameraPos);
    mat4 prevRelativeMVP = lastWorldUBO.cameraProjMat * lastWorldUBO.cameraEffectedViewMat;

#if !VPT_SPARSE_GUIDE_WRITER && VPT_STAGED_OPTICAL_GUIDES && VPT_RECONSTRUCTION_GUIDES && RADIANCE_COVERAGE_MODE != 2
    guideInput.entries[guideInputIndex(pixel)].activeMarker = 0u;
#endif
#if !VPT_SPARSE_GUIDE_WRITER
    ReconstructionSurface reflectedGuide = emptyReconstructionSurface();
    ReconstructionSurface transmittedGuide = emptyReconstructionSurface();
    float fresnel = 1.0;
    uint guideState = 0u;
#endif
    if (hitSky) {
        imageStore(outputImage, pixel, vec4(mainRay.radiance, 1.0));
        imageStore(diffuseAlbedoImage, pixel, vec4(coverageDiffuseGuide(reinhardMax(mainRay.radiance), coverageGuide), 0));
        imageStore(specularAlbedoImage, pixel, vec4(0));
        imageStore(normalRoughnessImage, pixel, vec4(0.0));

        imageStore(linearDepthImage, pixel, vec4(INF_DISTANCE));
        vec2 motionVec = computeCameraMotionVector(prevRelativeMVP, pixelCenter, vec4(orgDirection, 0.0));
        imageStore(motionVectorImage, pixel, vec4(motionVec, vec2(0.0)));

        psrHitSky = true;
    } else {
        psrHitSky = false;

        hasSecondHit = false;
        distFirstToSecond = 0.0;
        firstHitEmission = vec3(0.0);
        firstHitDirectRadiance = vec3(0.0);
        firstHitIndirectRadiance = vec3(0.0);
        transparentReflectionRadiance = vec3(0.0);
        transparentRefractionRadiance = vec3(0.0);
        hasTransparentReflection = false;
        hasTransparentRefraction = false;
        hasTransparentReflectionSecondHit = false;
        transparentReflectionSecondHitDistance = 0.0;
        useTransparentSplit = false;
#    if USE_SHARC && SHARC_QUERY
        sharcDebugBounceCount = 0;
        sharcDebugCacheHit = false;
#    endif

        firstHitMat = rayLoadMaterial(mainRay);
        // The hit already applied the decal to transport. Match that appearance in the reconstruction guides
        // so spatial and temporal filtering see the underlying illumination instead of the crack pattern.
        vec3 diffuseGuide = firstHitMat.albedoValue.rgb * selectedFirstHit.crumbling *
            (1.0 - firstHitMat.metallic) * (1.0 - firstHitMat.transmission);
        imageStore(diffuseAlbedoImage, pixel, vec4(coverageDiffuseGuide(diffuseGuide, coverageGuide), firstHitMat.metallic));
        imageStore(specularAlbedoImage, pixel, vec4(reconstructionSpecularReflectance(firstHitMat.f0, firstHitMat.roughness,
            dot(mainRay.normal, -firstHitIncomingDirection)) * selectedFirstHit.crumbling, 0.0));

        imageStore(normalRoughnessImage, pixel, vec4(mainRay.normal, firstHitMat.roughness));

#if VPT_RECONSTRUCTION_GUIDES
        // Guides are traced here, before the path continues: their inputs are then not live across every
        // later trace call. Tracing them after the path cost up to 28% of the frame in stacked glass.
        if (!blendCoverage && reconstructionDeltaSurface(firstHitMat.transmission, firstHitMat.roughness,
                firstHitMat.metallic, firstHitMat.f0)) {
            vec3 firstPreviousNormal = reconstructionHasPreviousNormal(mainRay.hasPrevScenePos) ?
                reconstructionRestorePreviousNormal(mainRay.normal,
                    imageLoad(rayMaterialStateImage, rayMaterialStateCoord(3)).xyz) : normalize(firstHitNormal);
#if VPT_SPARSE_GUIDE_WRITER
            writeOpticalSeed(pixel, mainRay, firstHitMat, firstHitWorldPos,
                firstHitIncomingDirection, firstPreviousNormal, isHand);
#elif VPT_STAGED_OPTICAL_GUIDES && RADIANCE_COVERAGE_MODE != 2
            enqueueGuide(pixel, coverageSourceRay, firstHitMat, firstHitWorldPos,
                firstHitIncomingDirection, firstPreviousNormal, isHand);
#else
            reflectedGuide = traceReconstructionSurface(coverageSourceRay, coverageHistory, firstHitMat,
                firstHitWorldPos, firstHitIncomingDirection, true, pixelCenter, cameraDelta, firstPreviousNormal, isHand);
            if (firstHitMat.transmission > EPS)
                transmittedGuide = traceReconstructionSurface(coverageSourceRay, coverageHistory, firstHitMat,
                    firstHitWorldPos, firstHitIncomingDirection, false, pixelCenter, cameraDelta, firstPreviousNormal, isHand);
            fresnel = firstHitMat.transmission > EPS ?
                DielectricFresnel(abs(dot(firstHitIncomingDirection, firstHitNormal)), coverageSourceRay.boundaryEta) : 1.0;
#endif
#if !VPT_SPARSE_GUIDE_WRITER
            // The first-surface state already survives the guide traces as their source.
            mainRay = coverageSourceRay;
            raySetCoverageCapture(mainRay, false);
            rayStoreMaterial(mainRay, firstHitMat.albedoValue, firstHitMat.f0, firstHitMat.roughness, firstHitMat.metallic,
                firstHitMat.transmission, firstHitMat.ior, firstHitMat.emission);
#endif
        }
#endif
        imageStore(linearDepthImage, pixel, vec4(viewDepth));

        {
            vec3 originRelativeToPrevCam = origin + orgDirection * selectedFirstHit.tracedDistance + cameraDelta;
            if ((mainRay.hasPrevScenePos & reconstructionInterfaceDisplacementBit) != 0u) {
                originRelativeToPrevCam = firstHitWorldPos + mainRay.prevScenePos;
            } else if (mainRay.hasPrevScenePos != 0u) {
                originRelativeToPrevCam = mainRay.prevScenePos;
            }
            vec2 motionVec = computeCameraMotionVector(prevRelativeMVP, pixelCenter, vec4(originRelativeToPrevCam, 1.0));
            imageStore(motionVectorImage, pixel, vec4(motionVec, 0.0, 0.0));
        }

#if !VPT_SPARSE_GUIDE_WRITER && RADIANCE_COVERAGE_MODE != 2
        // Publish everything the guides decide before the lighting traces. Only two resolved
        // distances arrive later; keeping both guides until then puts them on every path's stack.
        {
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
                    transmittedGuide.diffuse * firstHitMat.albedoValue.rgb * wt), vec3(0), vec3(1)), 0));
                imageStore(specularAlbedoImage, pixel, vec4(clamp((reflectedGuide.specular * wr +
                    transmittedGuide.specular * wt), vec3(0), vec3(1)), 0));
            }
#if VPT_RECONSTRUCTION_GUIDES
            if (any(notEqual(reflectedGuide.motionDepth.xyz, vec3(0)))) guideState |= 4u;
            if (any(notEqual(transmittedGuide.motionDepth.xyz, vec3(0)))) guideState |= 8u;
            if (exportOutput(15u)) imageStore(reflectionGuideImage, pixel, reflectedGuide.normalRoughness);
            if (exportOutput(16u) && (guideState & 4u) != 0u) imageStore(reflectionMotionDepthImage, pixel, reflectedGuide.motionDepth);
            if (exportOutput(17u)) imageStore(transmissionGuideImage, pixel, transmittedGuide.normalRoughness);
            if (exportOutput(18u) && (guideState & 8u) != 0u) imageStore(transmissionMotionDepthImage, pixel, transmittedGuide.motionDepth);
            if (exportOutput(19u)) imageStore(reflectionMaterialFactorImage, pixel,
                vec4(reconstructionLayerFactor(reflectedGuide.diffuse, reflectedGuide.specular), reflectedValid ? 1.0 : 0.0));
            if (exportOutput(20u)) imageStore(transmissionMaterialFactorImage, pixel,
                vec4(reconstructionLayerFactor(transmittedGuide.diffuse, transmittedGuide.specular), transmittedValid ? 1.0 : 0.0));
            guideState |= 16u;
#endif
        }
#endif


        psrHitPosition = firstHitWorldPos;

        isFirstHitNoisy = rayIsNoisy(mainRay);
        isFirstHitDiffuse = false;
        isFirstHitRefraction = false;
        isFirstHitTransparent = false;
        firstHitDirectRadiance = vec3(0.0);
        firstHitIndirectRadiance = vec3(0.0);
        if (isFirstHitNoisy) {
            firstHitEmission = imageLoad(firstHitBaseEmissionImage, pixel).rgb;
            // Material identity is independent of the randomly sampled lobe.
            // Otherwise dual tracing is conditional on selecting transmission
            // first and counts reflection twice in expectation.
            isFirstHitTransparent = firstHitMat.transmission > EPS;
            if (rayLobeType(mainRay) == 0u) {
                isFirstHitDiffuse = true;
                firstHitDirectRadiance = mainRay.directLightRadiance;
            } else if (isFirstHitTransparent) {
                float incomingSign = dot(firstHitIncomingDirection, firstHitNormal);
                float outgoingSign = dot(firstHitOutgoingDirection, firstHitNormal);
                isFirstHitRefraction = incomingSign * outgoingSign > 0.0;
            }
        }


#if VPT_PRIMARY_ONLY
        bool stageTransparentBranches = isFirstHitTransparent &&
            VPT_TRANSPARENT_SPLIT_MODE == VPT_TRANSPARENT_SPLIT_MODE_DETERMINISTIC;
        useTransparentSplit = stageTransparentBranches;
        bool sparseDiffuse = false;
        bool sampleIndirect = true;
#if VPT_SPARSE_DIFFUSE_INDIRECT
        sparseDiffuse = isFirstHitDiffuse && !blendCoverage && isHand == 0 && !exportOutput(9u);
        uint tilePhase = xxhash32(uvec3(uvec2(pixel) >> 1, worldUBO.samplingFrameIndex));
        sampleIndirect = !sparseDiffuse ||
            ((uint(pixel.x) ^ uint(pixel.y) ^ tilePhase) & 1u) == 0u;
#endif
        if (stageTransparentBranches) {
#if RADIANCE_NRD_SPARSE_OPTICS
            int phase = worldUBO.cameraEffectTextureIDs.w;
            hasWork = blendCoverage || phase == 0 || ((pixel.x ^ pixel.y) & 1) == phase - 1;
#else
            hasWork = true;
#endif
            if (hasWork) {
                uint index = surfaceSeedIndex(pixel);
                if (!reconstructionDeltaSurface(firstHitMat.transmission, firstHitMat.roughness,
                        firstHitMat.metallic, firstHitMat.f0)) {
                    // Rough transmission does not publish an optical guide. The
                    // serial branches still need its uncommitted boundary data.
                    surfaceSeeds.entries[index] = SurfaceSeed(vec4(firstHitWorldPos, mainRay.coneWidth),
                        vec4(firstHitIncomingDirection, mainRay.coneSpread), vec4(0, 0, 0, mainRay.boundaryEta),
                        mainRay.currentMedium, mainRay.boundaryMedium, vec4(0), uvec4(0, 0, 0, mainRay.stateBits));
                }
                next = encodePairedWork(index | (isHand != 0 ? secondaryHandBit : 0u), mainRay, firstHitMat.roughness);
            }
        } else if (sampleIndirect && !rayShouldStop(mainRay)) {
            MainRay nextRay = mainRay;
            hasWork = rayAdvanceQuery(nextRay, mediumHistory);
            if (hasWork) {
                // An opaque scatter carries its MIS origin instead of a medium.
                // A nested entry also needs the ancestor, before the first commit.
                if (needsIncidentMedium(rayMediumDepth(nextRay), nextRay.previousBsdfPdf > 0.0))
                    surfaceSeeds.entries[surfaceSeedIndex(pixel)].currentMedium = mainRay.currentMedium;
                uint pixelAndFlags = uint(pixel.x + pixel.y * int(gl_LaunchSizeEXT.x)) |
                    (isHand != 0 ? secondaryHandBit : 0u) |
                    (isFirstHitDiffuse ? secondaryDiffuseBit : 0u) |
                    (isFirstHitRefraction ? secondaryRefractionBit : 0u) |
                    (blendCoverage ? secondaryCoverageBit : 0u);
                next = encodeSecondaryWork(pixelAndFlags, nextRay, mediumHistory,
                    isFirstHitNoisy && !isFirstHitDiffuse && !isFirstHitRefraction, sparseDiffuse, coverageAlpha);
#if VPT_RECONSTRUCTION_GUIDES && VPT_SPARSE_GUIDE_WRITER
                // Only a published optical seed can supply the complementary ray.
                // Split consumers reconstruct their two signals independently.
                if (VPT_TRANSPARENT_SPLIT_MODE == VPT_TRANSPARENT_SPLIT_MODE_BALANCED &&
                    isFirstHitRefraction && !blendCoverage && !exportOutput(16u) &&
                    balancedSmoothInterface(firstHitMat.roughness, firstHitMat.f0.r, mainRay.boundaryEta))
                    next.metadata.z |= secondaryReflectionDistanceBit;
#endif
            }
        }
        if (isFirstHitDiffuse)
            firstHitIndirectRadiance = mainRay.radiance - firstHitDirectRadiance - firstHitEmission;
#else
        if (isFirstHitNoisy) {
            if (isFirstHitTransparent) {
                useTransparentSplit = VPT_TRANSPARENT_SPLIT_MODE == VPT_TRANSPARENT_SPLIT_MODE_DETERMINISTIC;

                if (useTransparentSplit) {
#if RADIANCE_NRD_SPARSE_OPTICS
                    int phase = worldUBO.cameraEffectTextureIDs.w;
                    bool sampleOptics = blendCoverage || phase == 0 || ((pixel.x ^ pixel.y) & 1) == phase - 1;
#else
                    const bool sampleOptics = true;
#endif
                    // traceTransparent uses the global payload. Its reflection branch
                    // becomes transport, but the sibling refraction must retain the
                    // original camera ownership, seed and auxiliary surface state.
                    MainRay splitSourceRay = mainRay;
                    MainRay transparentReflectionRay;
                    if (sampleOptics && initTransparent(splitSourceRay, firstHitMat.roughness, firstHitIncomingDirection, firstHitNormal,
                                        firstHitWorldPos, 0x9E3779B9u, true, transparentReflectionRay)) {
                        traceTransparent(transparentReflectionRay, mediumHistory, startBounce, isHand,
#    if SHARC_QUERY && USE_SHARC
                                         sharcDebugBounceCount, sharcDebugCacheHit,
#    endif
                                         hasTransparentReflectionSecondHit, transparentReflectionSecondHitDistance, reflectionResolvedDistance);
                        transparentReflectionRadiance = transparentReflectionRay.radiance;
                        hasTransparentReflection = true;
                    }

                    MainRay transparentRefractionRay;
                    if (sampleOptics && initTransparent(splitSourceRay, firstHitMat.roughness, firstHitIncomingDirection, firstHitNormal,
                                        firstHitWorldPos, 0x3C6EF372u, false, transparentRefractionRay)) {
                        MediumHistory refractionHistory = forkMediumHistory(splitSourceRay, coverageHistory, 0u);
                        bool hasTransparentRefractionSecondHit = false;
                        float transparentRefractionSecondHitDistance = 0.0;
                        traceTransparent(transparentRefractionRay, refractionHistory, startBounce, isHand,
#    if SHARC_QUERY && USE_SHARC
                                         sharcDebugBounceCount, sharcDebugCacheHit,
#    endif
                                         hasTransparentRefractionSecondHit, transparentRefractionSecondHitDistance, transmissionResolvedDistance);
                        transmissionHitDistance = hasTransparentRefractionSecondHit ?
                            transparentRefractionSecondHitDistance : INF_DISTANCE;
                        transparentRefractionRadiance = transparentRefractionRay.radiance;
                        hasTransparentRefraction = true;
                    }

                    mainRay.radiance = transparentReflectionRadiance + transparentRefractionRadiance;
                    mainRay.directLightRadiance = vec3(0.0);
                } else {
                    traceSecondary(mainRay, mediumHistory, startBounce, isHand,
#    if SHARC_QUERY && USE_SHARC
                                  sharcDebugBounceCount, sharcDebugCacheHit,
#    endif
                                  hasSecondHit, distFirstToSecond, resolvedDistance);
                }
            } else {
#if VPT_SPARSE_DIFFUSE_INDIRECT
                // A consumer of the separate diffuse signal also needs its hit distance.
                bool sparseDiffuse = isFirstHitDiffuse && !blendCoverage && isHand == 0 && !exportOutput(9u);
                uint tilePhase = xxhash32(uvec3(uvec2(pixel) >> 1, worldUBO.samplingFrameIndex));
                bool sampleIndirect = ((uint(pixel.x) ^ uint(pixel.y) ^ tilePhase) & 1u) == 0u;
                vec3 localRadiance = mainRay.radiance;
                if (!sparseDiffuse || sampleIndirect) {
#endif
                traceSecondary(mainRay, mediumHistory, startBounce, isHand,
#    if SHARC_QUERY && USE_SHARC
                              sharcDebugBounceCount, sharcDebugCacheHit,
#    endif
                              hasSecondHit, distFirstToSecond, resolvedDistance);
#if VPT_SPARSE_DIFFUSE_INDIRECT
                    if (sparseDiffuse) mainRay.radiance += mainRay.radiance - localRadiance;
                }
#endif

                if (isFirstHitDiffuse) { firstHitIndirectRadiance = mainRay.radiance - firstHitDirectRadiance - firstHitEmission; }
            }
        } else {
            traceSecondary(mainRay, mediumHistory, startBounce, isHand,
#    if SHARC_QUERY && USE_SHARC
                          sharcDebugBounceCount, sharcDebugCacheHit,
#    endif
                          hasSecondHit, distFirstToSecond, resolvedDistance);
        }
#endif
    }

#if RADIANCE_COVERAGE_MODE != 0
    if (blendCoverage) {
#if RADIANCE_COVERAGE_MODE == 2 && !VPT_STAGED_COVERAGE_BACKGROUND
        imageStore(transmissionMaterialFactorImage, pixel, vec4(0));
#endif
        vec3 foregroundRadiance = mainRay.radiance;
#if VPT_STAGED_COVERAGE_BACKGROUND
        finishCoverageSeed(pixel, firstHitMat, foregroundRadiance, distFirstToSecond);
        mainRay.radiance = coverageAlpha * foregroundRadiance;
#else
        MainRay foregroundResult = mainRay;
        coverageBackground = (1.0 - coverageAlpha) *
            traceCoverageBackground(coverageSourceRay, coverageHistory, firstHitWorldPos, firstHitIncomingDirection, isHand, coverageBackgroundHitDistance);
        mainRay = foregroundResult;
        mainRay.radiance = coverageAlpha * mainRay.radiance + coverageBackground;
#endif
        vec3 weightedEmission;
        coverageForegroundChannels(foregroundRadiance, firstHitDirectRadiance, firstHitEmission,
            isFirstHitDiffuse, coverageAlpha, firstHitDirectRadiance, firstHitIndirectRadiance,
            coverageForegroundSpecular, weightedEmission);
        firstHitEmission = weightedEmission;
    }
#endif

    if (isnan(mainRay.radiance.r) || isinf(mainRay.radiance.r)) { mainRay.radiance = vec3(0.0, 0.0, 0.0); }
    if (isnan(mainRay.radiance.g) || isinf(mainRay.radiance.g)) { mainRay.radiance = vec3(0.0, 0.0, 0.0); }
    if (isnan(mainRay.radiance.b) || isinf(mainRay.radiance.b)) { mainRay.radiance = vec3(0.0, 0.0, 0.0); }

    if (useTransparentSplit) {
        mainRay.radiance = transparentReflectionRadiance + transparentRefractionRadiance + firstHitEmission;
    }

    if (!useTransparentSplit && isFirstHitRefraction)
        transmissionHitDistance = hasSecondHit ? distFirstToSecond : INF_DISTANCE;

    // Zero denotes an unsampled diffuse lobe, not a surface at the camera.
    float diffuseHitDistance = isFirstHitDiffuse ? (hasSecondHit ? distFirstToSecond : INF_DISTANCE) : 0.0;
    if (blendCoverage) {
        if (exportOutput(8u)) imageStore(firstHitDiffuseDirectLightImage, pixel, vec4(isFirstHitDiffuse ? firstHitDirectRadiance : vec3(0.0), 1.0));
        if (exportOutput(9u)) imageStore(firstHitDiffuseIndirectLightImage, pixel, vec4(isFirstHitDiffuse ? firstHitIndirectRadiance : vec3(0.0), diffuseHitDistance));
        if (exportOutput(10u)) imageStore(firstHitSpecularImage, pixel, vec4(isFirstHitDiffuse ? vec3(0.0) :
            coverageForegroundSpecular, 1.0));
        if (exportOutput(11u)) imageStore(firstHitClearImage, pixel, vec4(0.0));
        imageStore(firstHitRefractionImage, pixel, vec4(coverageBackground, RADIANCE_COVERAGE_MODE == 2 ? 2.0 + coverageAlpha : 1.0));
    } else if (!psrHitSky && isFirstHitNoisy) {
        if (useTransparentSplit) {
            if (exportOutput(8u)) imageStore(firstHitDiffuseDirectLightImage, ivec2(pixel), vec4(vec3(0.0), 1.0));
            if (exportOutput(9u)) imageStore(firstHitDiffuseIndirectLightImage, ivec2(pixel), vec4(0.0));
            if (exportOutput(10u)) imageStore(firstHitSpecularImage, ivec2(pixel), vec4(transparentReflectionRadiance, transmissionHitDistance));
            if (exportOutput(11u)) imageStore(firstHitClearImage, ivec2(pixel), vec4(vec3(0.0), 0.0));
            imageStore(firstHitRefractionImage, ivec2(pixel),
                       vec4(transparentRefractionRadiance, hasTransparentRefraction ? 1.0 : -1.0));
        } else if (isFirstHitDiffuse) {
            if (exportOutput(8u)) imageStore(firstHitDiffuseDirectLightImage, ivec2(pixel), vec4(firstHitDirectRadiance, 1.0));
            if (exportOutput(9u)) imageStore(firstHitDiffuseIndirectLightImage, ivec2(pixel), vec4(firstHitIndirectRadiance, diffuseHitDistance));
            if (exportOutput(10u)) imageStore(firstHitSpecularImage, ivec2(pixel), vec4(vec3(0.0), 1.0));
            if (exportOutput(11u)) imageStore(firstHitClearImage, ivec2(pixel), vec4(vec3(0.0), 0.0));
            imageStore(firstHitRefractionImage, ivec2(pixel), vec4(vec3(0.0), 0.0));
        } else if (isFirstHitRefraction) {
            if (exportOutput(8u)) imageStore(firstHitDiffuseDirectLightImage, ivec2(pixel), vec4(vec3(0.0), 1.0));
            if (exportOutput(9u)) imageStore(firstHitDiffuseIndirectLightImage, ivec2(pixel), vec4(0.0));
            if (exportOutput(10u)) imageStore(firstHitSpecularImage, ivec2(pixel), vec4(vec3(0.0), transmissionHitDistance));
            if (exportOutput(11u)) imageStore(firstHitClearImage, ivec2(pixel), vec4(vec3(0.0), 0.0));
            imageStore(firstHitRefractionImage, ivec2(pixel), vec4(mainRay.radiance - firstHitEmission, 1.0));
        } else {
            if (exportOutput(8u)) imageStore(firstHitDiffuseDirectLightImage, ivec2(pixel), vec4(vec3(0.0), 1.0));
            if (exportOutput(9u)) imageStore(firstHitDiffuseIndirectLightImage, ivec2(pixel), vec4(0.0));
            if (exportOutput(10u)) imageStore(firstHitSpecularImage, ivec2(pixel), vec4(mainRay.radiance - firstHitEmission, 1.0));
            if (exportOutput(11u)) imageStore(firstHitClearImage, ivec2(pixel), vec4(vec3(0.0), 0.0));
            imageStore(firstHitRefractionImage, ivec2(pixel), vec4(vec3(0.0), isFirstHitTransparent ? -1.0 : 0.0));
        }
    } else {
        if (exportOutput(8u)) imageStore(firstHitDiffuseDirectLightImage, ivec2(pixel), vec4(vec3(0.0), 0.0));
        if (exportOutput(9u)) imageStore(firstHitDiffuseIndirectLightImage, ivec2(pixel), vec4(vec3(0.0), 0.0));
        if (exportOutput(10u)) imageStore(firstHitSpecularImage, ivec2(pixel), vec4(vec3(0.0), 0.0));
        if (exportOutput(11u)) imageStore(firstHitClearImage, ivec2(pixel), vec4(mainRay.radiance, 1.0));
        imageStore(firstHitRefractionImage, ivec2(pixel), vec4(vec3(0.0), 0.0));
    }
    imageStore(firstHitBaseEmissionImage, ivec2(pixel), vec4(firstHitEmission, 1.0));
    bool isFirstHitSpecular = useTransparentSplit ? hasTransparentReflection :
                                                    (isFirstHitNoisy && !isFirstHitDiffuse && !isFirstHitRefraction);
    float specHitDepth = 0.0;
    if (useTransparentSplit) {
        specHitDepth = hasTransparentReflection ?
                           (hasTransparentReflectionSecondHit ? transparentReflectionSecondHitDistance : INF_DISTANCE) :
                           0.0;
    } else {
        specHitDepth = isFirstHitSpecular ? (hasSecondHit ? distFirstToSecond : INF_DISTANCE) : 0.0;
    }
    if (!useTransparentSplit) {
        reflectionResolvedDistance = isFirstHitRefraction ? 0.0 : resolvedDistance;
        transmissionResolvedDistance = isFirstHitRefraction ? resolvedDistance : 0.0;
    }
#if VPT_SPARSE_GUIDE_WRITER
    if (exportOutput(16u)) imageStore(reflectionMotionDepthImage, pixel, vec4(0, 0, 0, reflectionResolvedDistance));
    if (exportOutput(18u)) imageStore(transmissionMotionDepthImage, pixel, vec4(0, 0, 0, transmissionResolvedDistance));
    if (exportOutput(15u)) imageStore(reflectionGuideImage, pixel, vec4(0));
    if (exportOutput(17u)) imageStore(transmissionGuideImage, pixel, vec4(0));
    if (exportOutput(19u)) imageStore(reflectionMaterialFactorImage, pixel, vec4(0));
    if (exportOutput(20u)) imageStore(transmissionMaterialFactorImage, pixel, vec4(0));
#else
#if RADIANCE_COVERAGE_MODE == 2
    vec4 coverageHitFactor = vec4(0);
    if (!hitSky && blendCoverage) {
        reflectedGuide.normalRoughness = vec4(firstHitNormal, firstHitMat.roughness);
        reflectedGuide.motionDepth = vec4(imageLoad(motionVectorImage, pixel).xy, viewDepth, 0);
        reflectedGuide.diffuse = firstHitMat.albedoValue.rgb * (1.0 - firstHitMat.metallic);
        reflectedGuide.specular = reconstructionSpecularReflectance(firstHitMat.f0, firstHitMat.roughness,
            abs(dot(firstHitNormal, -firstHitIncomingDirection)));
        vec3 finishedRadiance = mainRay.radiance;
        MainRay straightSource = coverageSourceRay;
        straightSource.boundaryEta = 1.0;
        MaterialInfo straightMaterial = firstHitMat;
        straightMaterial.transmission = 1.0;
        straightMaterial.roughness = 0.0;
        memoryBarrierImage();
        coverageHitFactor = imageLoad(transmissionMaterialFactorImage, pixel);
        if (coverageHitFactor.a > 0.5) {
            transmittedGuide.normalRoughness = imageLoad(transmissionGuideImage, pixel);
            transmittedGuide.motionDepth = imageLoad(transmissionMotionDepthImage, pixel);
            transmittedGuide.diffuse = imageLoad(reflectionGuideImage, pixel).rgb;
            transmittedGuide.specular = imageLoad(reflectionMotionDepthImage, pixel).rgb;
        }
        if (!reconstructionGuideValid(transmittedGuide.normalRoughness)) {
            transmittedGuide = traceReconstructionSurface(straightSource, coverageHistory, straightMaterial,
                firstHitWorldPos, firstHitIncomingDirection, false, pixelCenter, cameraDelta, firstHitNormal, isHand);
        }
        mainRay.radiance = finishedRadiance;
        fresnel = coverageAlpha;
        reflectionResolvedDistance = distFirstToSecond;
        transmissionResolvedDistance = coverageBackgroundHitDistance;
    }
#endif
#if RADIANCE_COVERAGE_MODE == 2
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
                transmittedGuide.diffuse * firstHitMat.albedoValue.rgb * wt), vec3(0), vec3(1)), 0));
            imageStore(specularAlbedoImage, pixel, vec4(clamp((reflectedGuide.specular * wr +
                transmittedGuide.specular * wt), vec3(0), vec3(1)), 0));
        }
    reflectedGuide.motionDepth.w = reflectionResolvedDistance;
    transmittedGuide.motionDepth.w = transmissionResolvedDistance;
#if VPT_RECONSTRUCTION_GUIDES || RADIANCE_COVERAGE_MODE == 2
    // Alpha remains a validity test (> 0.5); 0.75 additionally identifies
    // reused hits in diagnostic readbacks without another image or counter.
    float reflectionGuideValidity = reconstructionGuideValid(reflectedGuide.normalRoughness) ? 1.0 : 0.0;
    float transmissionGuideValidity = reconstructionGuideValid(transmittedGuide.normalRoughness) ? 1.0 : 0.0;
#if RADIANCE_COVERAGE_MODE == 2
    if (blendCoverage && coverageHitFactor.a > 0.5) transmissionGuideValidity = coverageHitFactor.a;
#endif
    if (exportOutput(15u)) imageStore(reflectionGuideImage, pixel, reflectedGuide.normalRoughness);
    if (exportOutput(16u)) imageStore(reflectionMotionDepthImage, pixel, reflectedGuide.motionDepth);
    if (exportOutput(17u)) imageStore(transmissionGuideImage, pixel, transmittedGuide.normalRoughness);
    if (exportOutput(18u)) imageStore(transmissionMotionDepthImage, pixel, transmittedGuide.motionDepth);
    if (exportOutput(19u)) imageStore(reflectionMaterialFactorImage, pixel, vec4(reconstructionLayerFactor(reflectedGuide.diffuse, reflectedGuide.specular),
        reflectionGuideValidity));
    vec3 transmissionFactor = reconstructionLayerFactor(transmittedGuide.diffuse, transmittedGuide.specular);
#if RADIANCE_COVERAGE_MODE == 2
    if (blendCoverage && coverageHitFactor.a > 0.5) transmissionFactor = coverageHitFactor.rgb;
#endif
    if (exportOutput(20u)) imageStore(transmissionMaterialFactorImage, pixel, vec4(transmissionFactor, transmissionGuideValidity));
#endif
#else
    // NRD consumes a resolved distance for each lobe. The shared specular
    // distance stays at the primary reflection origin for DLSS-RR.
#if VPT_RECONSTRUCTION_GUIDES
    memoryBarrierImage();
    if (exportOutput(16u)) imageStore(reflectionMotionDepthImage, pixel, vec4(
        (guideState & 4u) != 0u ? imageLoad(reflectionMotionDepthImage, pixel).xyz : vec3(0), reflectionResolvedDistance));
    if (exportOutput(18u)) imageStore(transmissionMotionDepthImage, pixel, vec4(
        (guideState & 8u) != 0u ? imageLoad(transmissionMotionDepthImage, pixel).xyz : vec3(0), transmissionResolvedDistance));
    if ((guideState & 16u) == 0u) {
        if (exportOutput(15u)) imageStore(reflectionGuideImage, pixel, vec4(0));
        if (exportOutput(17u)) imageStore(transmissionGuideImage, pixel, vec4(0));
        if (exportOutput(19u)) imageStore(reflectionMaterialFactorImage, pixel, vec4(reconstructionLayerFactor(vec3(0), vec3(0)), 0.0));
        if (exportOutput(20u)) imageStore(transmissionMaterialFactorImage, pixel, vec4(reconstructionLayerFactor(vec3(0), vec3(0)), 0.0));
    }
#endif
#endif
#endif
    imageStore(specularHitDepthImage, ivec2(pixel), vec4(specHitDepth, vec3(1.0)));
#    if SHARC_QUERY && USE_SHARC
    SharcParameters sharcParameters = makeSharcParameters();
    if (sharcConfig.debugMode == 1u && !psrHitSky) {
        vec3 debugPosWorld = psrHitPosition + sharcConfig.cameraPosition.xyz;
        vec3 debugNormal = vec3(0.0, 1.0, 0.0);
        mainRay.radiance = HashGridDebugColoredHash(debugPosWorld, debugNormal, sharcParameters.gridParameters);
    } else if (sharcConfig.debugMode == 2u) {
        mainRay.radiance =
            HashGridDebugOccupancy(uvec2(pixel), uvec2(imageSize(outputImage)), sharcParameters.hashMapData);
    } else if (sharcConfig.debugMode == 3u) {
        float t = clamp(float(sharcDebugBounceCount) / max(float(RADIANCE_PATH_EVENTS), 1.0), 0.0, 1.0);
        vec3 heat = mix(vec3(0.0, 0.8, 0.0), vec3(1.0, 0.0, 0.0), t);
        if (sharcDebugCacheHit) { heat = vec3(0.0, 0.5, 1.0); }
        mainRay.radiance = heat;
    }
#    endif
    imageStore(outputImage, ivec2(pixel), vec4(mainRay.radiance, 1.0));
#if VPT_PRIMARY_ONLY
    enqueueSecondaryWork(hasWork, next);
#endif
#endif
}
