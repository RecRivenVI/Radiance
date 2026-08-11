#ifndef IMAGING_DISTANCE_GLSL
#define IMAGING_DISTANCE_GLSL
// One random radius for the entire imaging chain. Independent per-face alpha would
// make stacks of distant walls opaque again and add any-hit work to opaque geometry.
float imagingRadius(float start, float end, float sampleValue) {
    // Invert the terrain fog's smoothstep so its blend factor becomes the
    // probability of rejecting the whole imaging sample.
    float progress = clamp(0.5 - sin(asin(1.0 - 2.0 * clamp(sampleValue, 0.0, 1.0)) / 3.0), 0.0, 1.0);
    return mix(start, end, progress);
}

float imagingCylinderExit(vec3 origin, vec3 direction, vec3 center, float radius) {
    vec3 delta = origin - center;
    float c = dot(delta.xz, delta.xz) - radius * radius;
    if (c >= 0.0 || abs(delta.y) >= radius) return 0.0;

    // Terrain fog distance is max(length(delta.xz), abs(delta.y)).
    float vertical = abs(direction.y);
    float capDistance = radius - delta.y * sign(direction.y);
    float a = dot(direction.xz, direction.xz);
    if (a == 0.0) return capDistance / vertical;

    float b = dot(delta.xz, direction.xz);
    float root = sqrt(b * b - a * c);
    float side = b > 0.0 ? -c / (root + b) : (root - b) / a;
    return vertical > 0.0 ? min(side, capDistance / vertical) : side;
}

float imagingDistanceLimit(bool directImage, vec3 origin, vec3 direction, vec3 center,
                           float start, float end, float sampleValue, float transportLimit) {
    if (!directImage || end <= start || start <= 0.0) return transportLimit;
    return imagingCylinderExit(origin, direction, center, imagingRadius(start, end, sampleValue));
}
#endif
