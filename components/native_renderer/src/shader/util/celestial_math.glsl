#ifndef CELESTIAL_MATH_GLSL
#define CELESTIAL_MATH_GLSL
vec3 celestialNormalize(vec3 direction, vec3 fallback) {
    float len2 = dot(direction, direction);
    if (len2 <= 1e-8 || any(isnan(direction)) || any(isinf(direction))) { return fallback; }
    return direction * inversesqrt(len2);
}

vec3 celestialApplySouthOffset(vec3 direction) {
#ifndef RADIANCE_CELESTIAL_TILT
#define RADIANCE_CELESTIAL_TILT 10.0
#endif
    float southOffsetSin = sin(radians(RADIANCE_CELESTIAL_TILT));
    float southOffsetCos = cos(radians(RADIANCE_CELESTIAL_TILT));
    vec3 rotatedDirection = vec3(direction.x,
                                 direction.y * southOffsetCos - direction.z * southOffsetSin,
                                 direction.y * southOffsetSin + direction.z * southOffsetCos);
    return celestialNormalize(rotatedDirection, vec3(0.0, 1.0, 0.0));
}

vec3 celestialSunFromSource(vec3 source) {
    return celestialApplySouthOffset(celestialNormalize(source, vec3(0.0, 1.0, 0.0)));
}
vec3 celestialMoonFromSource(vec3 source, float orbitalAdvance) {
    vec3 sun = celestialNormalize(source, vec3(0.0, 1.0, 0.0));
    float c = cos(orbitalAdvance), s = sin(orbitalAdvance);
    return celestialApplySouthOffset(vec3(-c * sun.x - s * sun.y, s * sun.x - c * sun.y, -sun.z));
}
// Extend the atmospheric column below the horizon without inserting a synthetic ground.
vec3 celestialAtmosphereDirection(vec3 direction) {
    return vec3(direction.x, abs(direction.y), direction.z);
}

vec2 celestialSelectionWeights(vec2 energy) {
    if (energy.x <= 0.0) return energy.y > 0.0 ? vec2(0, 1) : vec2(0);
    if (energy.y <= 0.0) return vec2(1, 0);
    // Retain samples for the weaker source when the stronger one is locally occluded.
    float sun = clamp(energy.x / (energy.x + energy.y), 0.0625, 0.9375);
    return vec2(sun, 1.0 - sun);
}
#endif
