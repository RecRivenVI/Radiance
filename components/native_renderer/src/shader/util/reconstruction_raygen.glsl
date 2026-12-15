#include "util/rt_pixel.glsl"
#if MCVR_SHARC_AUDIT && VPT_SPARSE_GUIDE_READER
layout(std430, buffer_reference, buffer_reference_align=4) buffer GuideTraceAudit { uint values[]; };
void observeSampledGuideCounter(uint slot) {
    if ((RADIANCE_PIXEL.x & 15u) != 0u || (RADIANCE_PIXEL.y & 15u) != 0u) return;
    uint64_t address=uint64_t(sharcConfig.auditAddress.x)|(uint64_t(sharcConfig.auditAddress.y)<<32);
    if (address!=uint64_t(0)) atomicAdd(GuideTraceAudit(address).values[slot],1u);
}
uint guideAuditTraceCount = 0u;
#define observeGuideTraceReset() guideAuditTraceCount=0u
#define observeGuideTraceStep() ++guideAuditTraceCount
#define observeGuideEnd(reason) observeSampledGuideCounter(RADIANCE_AUDIT_GUIDE_TERMINATIONS+(reason))
void observeGuideTraceBranch(bool reflected) {
    observeSampledGuideCounter(RADIANCE_AUDIT_GUIDE_TRACE_STEPS+(reflected ? 0u : 13u)+min(guideAuditTraceCount,12u));
}
#else
#define observeGuideTraceReset()
#define observeGuideTraceStep()
#define observeGuideEnd(reason)
#define observeGuideTraceBranch(reflected)
#endif
struct ReconstructionSurface {
    vec4 normalRoughness;
    vec4 motionDepth;
    vec3 diffuse;
    vec3 specular;
};

ReconstructionSurface emptyReconstructionSurface() {
    return ReconstructionSurface(vec4(0), vec4(0), vec3(0), vec3(0));
}

vec3 reconstructionHitDisplacement(MainRay hit, vec3 position, vec3 cameraDelta) {
    if ((hit.hasPrevScenePos & reconstructionInterfaceDisplacementBit) != 0u) return hit.prevScenePos;
    return hit.hasPrevScenePos != 0u ? hit.prevScenePos - position : cameraDelta;
}

ReconstructionSurface reconstructionSurfaceFromHit(MainRay hit, MaterialInfo material,
    vec3 position, vec3 incident, mat3 currentTransform, vec3 currentTranslation,
    mat3 previousTransform, vec3 previousTranslation, vec2 pixelCenter, vec3 cameraDelta) {
    vec3 virtualPosition = currentTransform * position + currentTranslation;
    vec3 previousPosition = (hit.hasPrevScenePos & reconstructionInterfaceDisplacementBit) != 0u ?
        position + hit.prevScenePos : (hit.hasPrevScenePos != 0u ? hit.prevScenePos : position + cameraDelta);
    vec3 virtualPrevious = previousTransform * previousPosition + previousTranslation;
    vec2 motion = computeCameraMotionVector(lastWorldUBO.cameraProjMat * lastWorldUBO.cameraEffectedViewMat,
        pixelCenter, vec4(virtualPrevious, 1));
    float depth = -(worldUBO.cameraEffectedViewMat * vec4(virtualPosition, 1)).z;
    ReconstructionSurface guide;
    guide.normalRoughness = vec4(normalize(currentTransform * hit.normal), material.roughness);
    guide.motionDepth = vec4(motion, clamp(depth, 1e-3, 60000.0), 1.0);
    guide.diffuse = material.albedoValue.rgb * (1.0 - material.metallic) * (1.0 - material.transmission);
    guide.specular = reconstructionSpecularReflectance(material.f0, material.roughness,
        abs(dot(hit.normal, -incident)));
    return guide;
}

ReconstructionSurface reconstructionSurfaceFromSky(vec3 position, vec3 direction,
    mat3 currentTransform, vec3 currentTranslation, mat3 previousTransform, vec2 pixelCenter) {
    vec3 virtualPosition = currentTransform * position + currentTranslation;
    ReconstructionSurface guide;
    guide.normalRoughness = vec4(normalize(-currentTransform * direction), 0.02);
    // Keep the finite point for depth only. Camera or interface translation
    // cannot move a sky direction, including when looking through a mirror.
    guide.motionDepth = vec4(computeCameraMotionVector(lastWorldUBO.cameraProjMat * lastWorldUBO.cameraEffectedViewMat,
        pixelCenter, reconstructionSkyDirection(previousTransform, direction)),
        clamp(-(worldUBO.cameraEffectedViewMat * vec4(virtualPosition, 1)).z, 1e-3, 60000.0), 1);
    guide.diffuse = vec3(1);
    guide.specular = vec3(1);
    return guide;
}

#if VPT_SPARSE_GUIDE_READER || VPT_SPARSE_GUIDE_TRACE
bool reconstructionGuideLimitReached(MainRay ray, bool reflectHere, uint startingRefractions, uint startingReflections) {
    if (reflectHere) return rayReflectionCount(ray) - startingReflections >= uint(VPT_GUIDE_REFLECTION_LIMIT);
    if (rayRefractionCount(ray) - startingRefractions < uint(VPT_GUIDE_REFRACTION_LIMIT) ||
        (ray.boundaryFlags & 1u) == 0u) return false;
    vec4 target = (ray.boundaryFlags & 2u) != 0u ? ray.boundaryMedium : ray.enclosingMedium;
    return target != vec4(0, 0, 0, 1) && target != rayCurrentMedium(ray);
}
#endif

ReconstructionSurface traceReconstructionSurface(MainRay source, MediumHistory sourceHistory,
    MaterialInfo firstMaterial, vec3 firstPosition, vec3 firstIncoming, bool reflection,
    vec2 pixelCenter, vec3 cameraDelta, vec3 firstPreviousNormal, int isHand) {
    observeGuideTraceReset();
    ReconstructionSurface guide = emptyReconstructionSurface();
    mat3 currentTransform = mat3(1), previousTransform = mat3(1);
    vec3 currentTranslation = vec3(0), previousTranslation = vec3(0);
    vec3 previousInterfaceMotion = vec3(0);
    vec3 position = firstPosition;
    vec3 incident = normalize(firstIncoming);
    mainRay = source;
#if VPT_SPARSE_GUIDE_TRACE
    MediumHistory history = sourceHistory;
#else
    MediumHistory history = forkMediumHistory(source, sourceHistory, 2u);
#endif
    MaterialInfo material = firstMaterial;

#if VPT_SPARSE_GUIDE_READER || VPT_SPARSE_GUIDE_TRACE
    #if VPT_SPARSE_GUIDE_READER
    const int maxGuideEvents = 4;
#else
    const int maxGuideEvents = 6;
#endif
    const uint startingRefractions = rayRefractionCount(mainRay);
    const uint startingReflections = rayReflectionCount(mainRay);
    int straightSteps = 0;
    bool straightThrough = false;
#else
    const int maxGuideEvents = RADIANCE_PATH_EVENTS;
#endif
    // This only explores the existing delta prefix, not additional light bounces.
    // Both branches get continuous guides even when radiance samples one lobe.
#if VPT_SPARSE_GUIDE_READER || VPT_SPARSE_GUIDE_TRACE
    #if VPT_SPARSE_GUIDE_READER
    const int maxStraightSteps = 2;
#else
    const int maxStraightSteps = 6;
#endif
    const int maxSteps = maxGuideEvents + maxStraightSteps;
#else
    const int maxSteps = maxGuideEvents;
#endif
    for (int step = 0; step <= maxSteps; ++step) {
        bool anchor = !reconstructionDeltaSurface(material.transmission, material.roughness, material.metallic, material.f0);
#if VPT_SPARSE_GUIDE_READER || VPT_SPARSE_GUIDE_TRACE
        if (straightThrough) anchor = material.transmission <= EPS || straightSteps == maxStraightSteps;
#endif
#if VPT_SPARSE_GUIDE_TRACE
        vec3 normal = normalize(mainRay.normal);
        float eta = mainRay.boundaryEta;
        bool reflectHere = step == 0 ? reflection :
            material.transmission <= EPS || DielectricFresnel(abs(dot(incident, normal)), eta) >= 0.5;
        straightThrough = straightThrough || step == maxGuideEvents ||
            reconstructionGuideLimitReached(mainRay, reflectHere, startingRefractions, startingReflections);
        anchor = anchor || (step < maxSteps && straightThrough && material.transmission <= EPS);
#endif
        if (step > 0 && anchor) {
            observeGuideEnd(0u);
            return reconstructionSurfaceFromHit(mainRay, material, position, incident,
                currentTransform, currentTranslation, previousTransform, previousTranslation, pixelCenter, cameraDelta);
        }
        if (step == maxSteps) break;

#if !VPT_SPARSE_GUIDE_TRACE
        vec3 normal = normalize(mainRay.normal);
        float eta = mainRay.boundaryEta;
        bool reflectHere = step == 0 ? reflection :
            material.transmission <= EPS || DielectricFresnel(abs(dot(incident, normal)), eta) >= 0.5;
#endif
        vec3 outgoing = incident;
#if VPT_SPARSE_GUIDE_READER || VPT_SPARSE_GUIDE_TRACE
#if !VPT_SPARSE_GUIDE_TRACE
        straightThrough = straightThrough || step == maxGuideEvents ||
            reconstructionGuideLimitReached(mainRay, reflectHere, startingRefractions, startingReflections);
#endif
        if (straightThrough) {
#if !VPT_SPARSE_GUIDE_TRACE
            if (material.transmission <= EPS) {
                observeGuideEnd(0u);
                return reconstructionSurfaceFromHit(mainRay, material, position, incident,
                    currentTransform, currentTranslation, previousTransform, previousTranslation, pixelCenter, cameraDelta);
            }
#endif
            ++straightSteps;
            mainRay.origin = offsetQueryOrigin(position, mainRay.geometricNormal, incident,
                sceneTracePosition(position, worldUBO));
            mainRay.direction = incident;
            mainRay.boundaryFlags = 0u;
        } else
#endif
        {
            vec3 interfaceMotion = reconstructionHitDisplacement(mainRay, position, cameraDelta);
            vec3 previousPosition = position + interfaceMotion;
            vec3 previousNormal = firstPreviousNormal;
            if (step != 0) {
                previousNormal = normal;
                if (reconstructionHasPreviousNormal(mainRay.hasPrevScenePos)) {
#if VPT_SPARSE_GUIDE_READER
                    vec3 delta = mainRay.directLightRadiance;
#else
                    vec3 delta = imageLoad(rayMaterialStateImage, rayMaterialStateCoord(3)).xyz;
#endif
                    previousNormal = reconstructionRestorePreviousNormal(mainRay.normal, delta);
                }
            }
            vec3 previousIncoming;
            if (step == 0) {
                previousIncoming = reconstructionCameraIncident(previousPosition, lastWorldUBO.cameraEffectedViewMatInv,
                    abs(lastWorldUBO.cameraProjMat[3][3]) > 0.5);
            } else {
                vec3 segment = reconstructionPreviousSegment(incident, mainRay.hitT, interfaceMotion, previousInterfaceMotion);
                float lengthSquared = dot(segment, segment);
                if (!(lengthSquared > 0.0)) { observeGuideEnd(2u); return guide; }
                previousIncoming = segment * inversesqrt(lengthSquared);
            }
            outgoing = reflectHere ? reflect(incident, normal) : refract(incident, normal, eta);
            vec3 previousOutgoing = reflectHere ? reflect(previousIncoming, previousNormal) :
                refract(previousIncoming, previousNormal, eta);
            // A branch that does not exist (TIR) must not supply a fabricated guide.
            if (dot(outgoing, outgoing) < 1e-8 || dot(previousOutgoing, previousOutgoing) < 1e-8 ||
                !dielectricDirectionOnSide(outgoing, mainRay.geometricNormal, reflectHere)) {
                observeGuideEnd(2u); return guide;
            }
            outgoing = normalize(outgoing);
            previousOutgoing = normalize(previousOutgoing);
            // The current endpoint lies on the traced ray. A scaled rotation
            // gives the same apparent point and preserves the shading frame
            // after normalization. The previous endpoint can be off that ray.
            reconstructionUnfold(currentTransform, currentTranslation,
                reflectHere ? reconstructionReflection(normal) : eta * reconstructionRotation(outgoing, incident), position);
            reconstructionUnfold(previousTransform, previousTranslation,
                reflectHere ? reconstructionReflection(previousNormal) :
                    reconstructionRefraction(previousIncoming, previousOutgoing, previousNormal, eta),
                previousPosition);
            previousInterfaceMotion = interfaceMotion;
            mainRay.origin = offsetQueryOrigin(position, mainRay.geometricNormal, outgoing,
                sceneTracePosition(position, worldUBO));
            mainRay.direction = outgoing;
            raySetLobeType(mainRay, reflectHere ? 1u : 2u);
            if (!rayAdvanceQuery(mainRay, history)) { observeGuideEnd(5u); return guide; }
        }
        vec3 numericalShift = mainRay.origin - position;
        reconstructionRemoveBias(currentTransform, currentTranslation, numericalShift);
        reconstructionRemoveBias(previousTransform, previousTranslation, numericalShift);
        resetMainRay(mainRay, step + 1);
        mainRay.stateBits |= rayReconstructionQueryBit;
        mainRay.stateBits &= ~(rayPrimaryEmissionCaptureBit | rayPriorityCaptureBit |
            rayPriorityShadeBit | rayCoverageCaptureBit);
        mainRay.throughput = vec3(1);
        mainRay.radiance = vec3(0);
        mainRay.seed = xxhash32(uvec3(RADIANCE_PIXEL.xy, worldUBO.samplingSeed ^ uint(step)));
        rayStoreMaterial(mainRay, vec4(1), vec3(0.04), 1.0, 0.0, 0.0, 1.0, 0.0);
        float len;
        uint mask;
        prepareSecondary(step + 1, rayQueryPurpose(mainRay), isHand, rayReceiveOnlyReceiver(mainRay), len, mask);
        vec3 tracedOrigin = mainRay.origin;
#if VPT_SPARSE_GUIDE_TRACE
        traceRayEXT(topLevelAS, queryTraversalFlags(rayQueryPurpose(mainRay), VPT_RAY_FLAGS), mask,
            1, 0, VPT_WORLD_NO_VOLUMETRIC_MISS_INDEX,sceneTracePosition(mainRay.origin, worldUBO), 0.0, outgoing,
            imagingTraceLimit(mainRay, len), 0);
#else
        traceImagingRay( queryTraversalFlags(rayQueryPurpose(mainRay), VPT_RAY_FLAGS), mask,
            1, 0, VPT_WORLD_NO_VOLUMETRIC_MISS_INDEX, mainRay.origin, 0.0, outgoing,
            imagingTraceLimit(mainRay, len), 0);
#endif
        observeGuideTraceStep();
        if (rayShouldContinue(mainRay)) {
            observeGuideEnd(4u); return guide; // keep the original guide for non-surface continuation effects
        }
        if (mainRay.hitT == INF_DISTANCE) {
            observeGuideEnd(1u);
            return reconstructionSurfaceFromSky(tracedOrigin + outgoing * 32000.0, outgoing,
                currentTransform, currentTranslation, previousTransform, pixelCenter);
        }
        position = tracedOrigin + outgoing * mainRay.hitT;
        incident = outgoing;
        material = rayLoadMaterial(mainRay);
    }
    observeGuideEnd(3u);
    return guide;
}
