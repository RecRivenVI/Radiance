// Both producers share a dense 112-byte seed and a 12-byte queue entry.
// Position and optical coefficients remain float32.
struct SurfaceSeed {
    vec4 positionCone;
    vec4 incidentSpread;
    vec4 previous;
    vec4 currentMedium;
    vec4 opticalBoundaryOrScatter;
    vec4 albedoOrForeground;
    uvec4 normalsAndFlags;
};

layout(set = 5, binding = 36, std430) buffer SurfaceSeeds {
    SurfaceSeed entries[];
} surfaceSeeds;

vec3 unpackSurfaceNormal(uint bits) {
    vec2 n = unpackSnorm2x16(bits);
    vec3 normal = vec3(n, 1.0 - abs(n.x) - abs(n.y));
    normal.xy -= clamp(-normal.z, 0.0, 1.0) *
        mix(vec2(-1), vec2(1), greaterThanEqual(n, vec2(0)));
    return normalize(normal);
}
