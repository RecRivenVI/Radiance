#ifndef RAY_ORIGIN_GLSL
#define RAY_ORIGIN_GLSL
// A pane can be centimetres from the eye but hundreds of blocks from the
// snapped TLAS origin. Bound rounding in both spaces, projected onto the
// departing plane, before converting the origin for traversal.
vec3 offsetQueryOrigin(vec3 position, vec3 geometricNormal, vec3 direction, vec3 tracePosition) {
    vec3 normal = dot(direction, geometricNormal) >= 0.0 ? geometricNormal : -geometricNormal;
    float magnitude = max(abs(position.x), max(abs(position.y), abs(position.z)));
    const float epsilon = 1.1920928955078125e-7;
    float sceneError = 4.0 * epsilon * dot(abs(normal), abs(tracePosition));
    float error = max(sceneError, max(1e-7, 8.0 * epsilon * magnitude));
    vec3 shifted = position + normal * error;
    for (int axis = 0; axis < 3; ++axis) {
        if (normal[axis] == 0.0) continue;
        if (shifted[axis] == 0.0) {
            shifted[axis] = uintBitsToFloat(normal[axis] > 0.0 ? 1u : 0x80000001u);
            continue;
        }
        uint bits = floatBitsToUint(shifted[axis]);
        bits += (shifted[axis] >= 0.0) == (normal[axis] > 0.0) ? 1u : 0xffffffffu;
        shifted[axis] = uintBitsToFloat(bits);
    }
    return shifted;
}

vec3 offsetQueryOrigin(vec3 position, vec3 geometricNormal, vec3 direction) {
    return offsetQueryOrigin(position, geometricNormal, direction, vec3(0));
}
#endif
