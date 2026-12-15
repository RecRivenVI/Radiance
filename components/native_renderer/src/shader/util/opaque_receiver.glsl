#ifndef OPAQUE_RECEIVER_GLSL
#define OPAQUE_RECEIVER_GLSL

// Separate BLAS transforms can report different t values for the same plane.
// This interval is for discovery only. The actual plane test stays in FP64.
vec2 opaqueReceiverInterval(float distance) {
    const uint discoveryUlps = 64u;
    uint bits = floatBitsToUint(distance);
    return uintBitsToFloat(uvec2(bits > discoveryUlps ? bits - discoveryUlps : 0u, bits + discoveryUlps));
}

bool possibleOpaqueReceiver(accelerationStructureEXT scene, uint mask, vec3 origin, vec3 direction, float distance) {
    if (!(distance > 0.0) || isinf(distance)) return false;
    vec2 interval = opaqueReceiverInterval(distance);
    // Deliberately omit face culling and the old ray limits. Only a miss
    // in this superset proves it is safe to finish shading the current hit.
    rayQueryEXT probe;
    rayQueryInitializeEXT(probe, scene, gl_RayFlagsCullNoOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT,
        mask, origin, interval.x, direction, interval.y);
    while (rayQueryProceedEXT(probe)) {}
    return rayQueryGetIntersectionTypeEXT(probe, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}
#endif
