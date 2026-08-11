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
