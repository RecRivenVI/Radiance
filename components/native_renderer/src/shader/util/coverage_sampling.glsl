#ifndef COVERAGE_SAMPLING_GLSL
#define COVERAGE_SAMPLING_GLSL

#include "util/rt_pixel.glsl"
#include "util/scene_sample_key.glsl"

// FidelityFX SSSR's existing 128x128 scrambling tile and 256-sample Sobol data.
// The same immutable tables are shared by all frames; layers get independent
// tile translations/sample permutations so stacked alpha is not correlated.
layout(set = 1, binding = 13, std430) readonly buffer CoverageSobol { uint values[]; } coverageSobol;
layout(set = 1, binding = 14, std430) readonly buffer CoverageScrambling { uint values[]; } coverageScrambling;

uint coverageTile(uvec2 dispatchPixel, uint offset, uint dimension) {
    uvec2 pixel = (dispatchPixel + uvec2(offset, offset >> 7u)) & 127u;
    return coverageScrambling.values[(pixel.x + pixel.y * 128u) * 8u + dimension];
}

float coverageSample(uint geometry, uint primitive, uint bounce) {
#if VPT_SECONDARY_ONLY
    uvec2 dispatchPixel = rayTransportPixel(mainRay, gl_LaunchIDEXT.xy);
#else
    uvec2 dispatchPixel = RADIANCE_PIXEL.xy;
#endif
    uint layerSeed = sceneSamplingGeometry(geometry) ^ (primitive * 0x9E3779B9u) ^ ubo.samplingSeed ^ (bounce * 0x85EBCA6Bu);
    uint layer = pcg(layerSeed);
    uint dimension = bounce & 7u;
    uint sampleIndex = (ubo.samplingFrameIndex ^ (layer >> 14u)) & 255u;
    uint scramble = coverageTile(dispatchPixel, layer, dimension);
#if RADIANCE_COVERAGE_MODE != 1
    // At 50% coverage a fixed first Sobol dimension locks visibility to
    // even/odd camera jitter. Change the blue-noise rank for each pair,
    // swapping only siblings so every aligned 2^k-sample stratum is intact.
    uint pairKey = layer ^ (ubo.samplingFrameIndex >> 1u);
    uint rank = coverageTile(dispatchPixel, pcg(pairKey), dimension);
    sampleIndex ^= (rank ^ scramble) >> 7u;
#endif
    uint value = coverageSobol.values[sampleIndex * 256u + dimension] ^ scramble;
    // Preserve arbitrary alpha probabilities instead of quantizing them to 1/256.
    uint fine = xxhash32(uvec3(dispatchPixel, layer ^ ubo.samplingFrameIndex)) & 65535u;
    return float((value << 16u) | fine) * (1.0 / 16777216.0);
}

#endif
