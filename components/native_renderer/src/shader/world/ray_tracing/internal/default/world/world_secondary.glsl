#if VPT_COVERAGE_BACKGROUND_READER && !VPT_COVERAGE_SECONDARY
#define VPT_TRACE_COVERAGE_FIRST_SURFACE 1
#endif

void traceSecondary(inout MainRay rayState,
                  inout MediumHistory mediumHistory,
                   int startBounce,
                   int isHand,
#if SHARC_QUERY && USE_SHARC
                   inout int sharcDebugBounceCount,
                   inout bool sharcCacheHit,
#endif
                   out bool hasSecondHit,
                   out float secondHitDistance, out float resolvedHitDistance
#if VPT_TRACE_COVERAGE_FIRST_SURFACE
                   , inout ReconstructionSurface coverageGuide, inout vec4 coverageFactor, out float layerAlpha
#endif
                   ) {
    raySetCoverageCapture(rayState, false);
    hasSecondHit = false;
    secondHitDistance = 0.0;
    float continuationDistance=0.0;
    int continuations = 0;
    resolvedHitDistance = 0.0;
    bool resolvedSurface = false, awaitingResolvedHit = false;
#if VPT_TRACE_COVERAGE_FIRST_SURFACE
    // Give the straight layer and its lighting continuation a single traversal
    // site so the contact/resume sequence is compiled only once.
    const int firstSecondaryBounce = 1;
    layerAlpha = 0.0;
#else
    int firstSecondaryBounce = startBounce;
#endif

    for (int b = startBounce; b <= RADIANCE_PATH_EVENTS; b++) {
        uint mask;
        float len;
        uint missId;
#if VPT_TRACE_COVERAGE_FIRST_SURFACE
        bool backgroundLayer = b == 0;
#else
        const bool backgroundLayer = false;
#endif
        if (!backgroundLayer && rayShouldStop(rayState)) break;
        uint generatingLobe = rayLobeType(rayState);
#if VPT_SECONDARY_RAYGEN || VPT_COVERAGE_SECONDARY
        if ((b != startBounce || continuations != 0) && !rayAdvanceQuery(rayState, mediumHistory)) break;
#else
        if (!backgroundLayer && !rayAdvanceQuery(rayState, mediumHistory)) break;
#endif
        resetMainRay(rayState, b);
#if VPT_TRACE_COVERAGE_FIRST_SURFACE
        if (backgroundLayer) {
            rayState.stateBits = uiPrimaryTraceState(rayState.stateBits, 0u);
            len = 1000.0;
            mask = queryMask(rayQueryPurpose(rayState), worldUBO.isFirstPerson > 0);
            missId = VPT_WORLD_MISS_INDEX;
        } else
#endif
        {
            raySetTerminal(rayState, b == RADIANCE_PATH_EVENTS);
#if SHARC_QUERY && USE_SHARC
            // A straight thin-wall path retains its camera ownership. Its first
            // opaque hit still needs the cached indirect light before it stops.
            raySetCacheQuery(rayState, (!rayDirectImage(rayState) || rayThinWall(rayState)) &&
                !rayReceiveOnlyReceiver(rayState));
            raySetLobeType(rayState, generatingLobe);
#endif
            prepareSecondary(b, rayQueryPurpose(rayState), isHand, rayReceiveOnlyReceiver(rayState), len, mask);
            observeSharc(2u);
            missId = VPT_WORLD_NO_VOLUMETRIC_MISS_INDEX;
            bool allowIndirectCloudMiss =
                (generatingLobe == 1u || generatingLobe == 2u) &&
                rayUseIndirectVolumetricCloud(rayState);
            if (b == firstSecondaryBounce && VPT_CAPTURE_VOLUMETRIC_CLOUD_INDIRECT != 0 && allowIndirectCloudMiss) {
                missId = VPT_WORLD_MISS_INDEX;
            }
        }

        vec3 tracedOrigin = rayState.origin;
        vec3 tracedDirection = rayState.direction;
        observeSecondaryPathSegment(b,max(rayState.throughput.r,max(rayState.throughput.g,rayState.throughput.b)));
        observeTransportCounter(RADIANCE_AUDIT_SECONDARY_LOBES+min(generatingLobe,3u)*uint(RADIANCE_AUDIT_BOUNCES)+min(uint(b),uint(RADIANCE_AUDIT_BOUNCES-1)));
#if USE_SHARC && MCVR_SHARC_AUDIT
        if (b == 1) observeTransportCounter((rayState.stateBits & rayCacheQueryBit) != 0u ?
            RADIANCE_AUDIT_FIRST_CACHE_ENABLED : RADIANCE_AUDIT_FIRST_CACHE_DISABLED);
#endif
        mainRay = rayState;
#if VPT_SECONDARY_RAYGEN || VPT_COVERAGE_SECONDARY
        mainRay.pad0 = rayPackTransportPixel(RADIANCE_PIXEL.xy);
#endif
        traceImagingRay( queryTraversalFlags(rayQueryPurpose(mainRay), VPT_RAY_FLAGS), mask, 1, 0, missId, mainRay.origin, 0.0, mainRay.direction, imagingTraceLimit(mainRay, len), 0);
        rayState = mainRay;

#if VPT_TRACE_COVERAGE_FIRST_SURFACE
        if (backgroundLayer) {
            rayState.stateBits &= ~rayUiPrimaryBit;
            layerAlpha = clamp(rayLoadCoverage(rayState), 0.0, 1.0);
            captureCoverageGuide(rayState, tracedOrigin, tracedDirection, coverageGuide, coverageFactor);
            if (rayState.hitT == INF_DISTANCE) {
                secondHitDistance = INF_DISTANCE;
                break;
            }
            if (!(layerAlpha > 0.0)) break;
            continue;
        }
#endif

        if (rayShouldContinue(rayState)) {
            if (rayThinWall(rayState)) {
                uint steps=(rayState.mediumState & thinWallStepMask)>>thinWallStepShift;
                observeTransportCounter(RADIANCE_AUDIT_THIN_STEPS+min(steps-1u,15u));
            }
            // Thin-wall faces carry their own step count. Like overlays, they
            // preserve traversal ownership and the physical bounce budget.
            if (!rayContinuationProgress(rayState,tracedOrigin,tracedDirection)) { raySetStop(rayState,true); break; }
            if (++continuations >= RADIANCE_FREE_CONTINUATIONS) break;
            continuationDistance+=rayState.hitT; --b; continue;
        }

        if (b == firstSecondaryBounce) {
            secondHitDistance = rayState.hitT==INF_DISTANCE ? INF_DISTANCE : continuationDistance+rayState.hitT;
            hasSecondHit = rayState.hitT != INF_DISTANCE;
        }
        float segmentLength = rayState.hitT == INF_DISTANCE ? INF_DISTANCE : continuationDistance + rayState.hitT;
        continuationDistance = 0.0;
        if (awaitingResolvedHit) {
            resolvedHitDistance = segmentLength;
            awaitingResolvedHit = false;
        }
        if (!resolvedSurface && rayState.hitT == INF_DISTANCE) resolvedHitDistance = INF_DISTANCE;
        if (!resolvedSurface && rayState.hitT != INF_DISTANCE) {
            if ((rayState.stateBits & rayCacheTransparentBit) == 0u || rayState.scatterRoughness > 0.08) {
                resolvedSurface = true;
                awaitingResolvedHit = true;
            }
        }

#if SHARC_QUERY && USE_SHARC
        if (rayCacheAttempted(rayState)) {
            observeTransportCounter(RADIANCE_AUDIT_SECONDARY_QUERIES+min(uint(b),uint(RADIANCE_AUDIT_BOUNCES-1)));
            observeSharc(0u);
            if (rayCacheHit(rayState)) {
                observeTransportCounter(RADIANCE_AUDIT_SECONDARY_HITS+min(uint(b),uint(RADIANCE_AUDIT_BOUNCES-1)));
                observeSharc(1u);
                sharcCacheHit = true;
                break;
            }
        }
        sharcDebugBounceCount = max(sharcDebugBounceCount, b + 1);
#endif
        if (rayThinWall(rayState)) break;

        // The first reflected hit (including emission) is already resolved.
        // Apply roulette only to the remaining low-weight transport.
        bool firstGlassReflection = false;
#if VPT_SECONDARY_RAYGEN
        firstGlassReflection = rayFirstGlassReflection(rayState, b);
#if USE_SHARC && MCVR_SHARC_AUDIT
        if (b == 1 && VPT_TRANSPARENT_SPLIT_MODE == VPT_TRANSPARENT_SPLIT_MODE_BALANCED &&
            all(equal(secondaryImagePixel.xy & 15u, uvec2(0)))) {
            // Re-read the immutable work item at the point of use. A local copy
            // carried through reordering would share the failure under test.
            uint slot = gl_LaunchIDEXT.y * secondaryDispatchWidth + gl_LaunchIDEXT.x;
            uvec4 head = secondaryWork.entries[slot].metadata;
            uint pixel = secondaryImagePixel.x + secondaryImageExtent.x * secondaryImagePixel.y;
            bool reflected = (head.z & 3u) == 1u && uintBitsToFloat(head.w) <= 0.0;
            observeTransportCounter(RADIANCE_AUDIT_FIRST_RETURNS);
            if (reflected) observeTransportCounter(RADIANCE_AUDIT_FIRST_GLASS_REFLECTIONS);
            if (firstGlassReflection != reflected) observeTransportCounter(RADIANCE_AUDIT_FIRST_GLASS_MISMATCHES);
            if ((head.x & secondaryPixelMask) != pixel) observeTransportCounter(RADIANCE_AUDIT_FIRST_PIXEL_MISMATCHES);
        }
#endif
#endif
        float maxComponent = max(rayState.throughput.r, max(rayState.throughput.g, rayState.throughput.b));
        if (b > 2 || ((b == 2 || firstGlassReflection) && maxComponent < 0.1)) {
            float rrProbability = min(maxComponent, 0.9);
            if (!(rand(rayState.seed) < rrProbability)) break;
            rayState.throughput /= rrProbability;
        }
    }

    mainRay = rayState;
}
