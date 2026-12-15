#ifndef MEDIUM_BOUNDARY_STATE_GLSL
#define MEDIUM_BOUNDARY_STATE_GLSL
// Boundary requests reuse fields whose hit result is not yet published. The
// resume trace recomputes hit history; no sampled surface crosses the payload.
const uint mediumContactPending = 0x80000000u;
const uint mediumOpaqueProbePending = mediumContactPending | mediumContactResume;
const uint mediumContactGeometryMask = 0x07ffffffu;

#ifndef VPT_SKIP_MEDIUM_CONTACT
#define VPT_SKIP_MEDIUM_CONTACT 0
#endif

#include "util/medium_contact_filter.glsl"
#include "util/medium_contact_observe.glsl"
#if !VPT_SPARSE_GUIDE_READER
#extension GL_EXT_ray_query : require
#include "util/opaque_receiver.glsl"
#endif

bool prepareImagingMedium(inout MainRay ray, float transmission, float ior, vec4 albedo,
    uint faces, bool hardwareFront, vec3 outward, vec3 geometricNormal,
    float distance, uint geometry, uint primitive, bool isWater, vec3 localPosition, vec3 localUncertainty,
    vec3 planeNormal, float planeDistance, vec3 traceOrigin, vec3 traceDirection) {
#if VPT_SPARSE_GUIDE_READER
    rayPrepareSurfaceMedium(ray, transmission, ior, albedo, faces, hardwareFront, outward, distance);
    ray.geometricNormal = geometricNormal;
    return false;
#else
    if ((ray.boundaryFlags & mediumContactResume) != 0u) {
        ray.boundaryFlags &= 7u;
        ray.geometricNormal = geometricNormal;
        return false;
    }
    if (transmission <= 1e-6) {
        rayPrepareOpaque(ray, distance);
        ray.geometricNormal = geometricNormal;
        return false;
    }
    vec3 absorption = mediumAbsorption(albedo);
    if (rayRefractionCount(ray) >= uint(RADIANCE_PHYSICAL_REFRACTION_LIMIT) &&
        !rayReconstructionQuery(ray)) {
        if (!rayThinWall(ray)) observeThinWallTransition();
        ray.geometricNormal = geometricNormal;
        if (rayPrepareThinWall(ray, absorption, distance)) ray.stateBits |= rayContinueBit;
        return false;
    }
    uint incomingDepth = rayMediumDepth(ray);
    bool entering = surfaceEntersMedium(ray.direction, faces, hardwareFront, outward);
    rayPrepareMedium(ray, ior, absorption, entering, distance);
    ray.geometricNormal = geometricNormal;
#if VPT_SPARSE_GUIDE_TRACE
    if (rayReconstructionQuery(ray)) return false;
#endif
#if VPT_SKIP_MEDIUM_CONTACT
    return false;
#endif
    if (incomingDepth == 0u) return false;
    observeMediumContact(0u);
    bool potential = potentialMediumContact(geometry, primitive, localPosition, localUncertainty);
    bool opaqueCover = !isWater && (ray.boundaryFlags & 2u) == 0u &&
        rayQueryPurpose(ray) != queryPriority && potentialOpaqueReceiver(geometry, primitive);
    if (!potential) {
        observeMediumContact(1u);
        // Section edges carry conservative receiver hints even over open air.
        // A real medium contact still needs the raygen probe and resume path.
        if (!opaqueCover || !possibleOpaqueReceiver(topLevelAS, queryWorld, traceOrigin, traceDirection, planeDistance))
            return false;
    }
    if (potential) ray.boundaryFlags |= 4u; // Valid only while this request is pending.
    ray.boundaryFlags |= (opaqueCover ? mediumOpaqueProbePending : mediumContactPending) | (geometry << 3u);
    ray.boundaryEta = planeDistance;
    ray.hasPrevScenePos = primitive;
    ray.geometricNormal = planeNormal;
    return true;
#endif
}
#endif
