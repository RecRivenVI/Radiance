#ifndef COVERAGE_BLEND_GLSL
#define COVERAGE_BLEND_GLSL

#ifndef RADIANCE_COVERAGE_MODE
#define RADIANCE_COVERAGE_MODE 0
#endif

#ifndef RADIANCE_COVERAGE_CAPTURE
#define RADIANCE_COVERAGE_CAPTURE 1
#endif

// A stochastic visibility choice must not also turn into a high-contrast
// material edge for the reconstructor. Only the diffuse guide borrows the
// nearest sheet's colour. Visibility, radiance, depth and motion are untouched.
const uint coverageGuideVisible = 1u << 31u;
uint packCoverageGuide(vec3 tint, float alpha) {
    return packUnorm4x8(vec4(sqrt(max(tint, vec3(0))), alpha * (127.0 / 255.0)));
}

uint resolveCoverageGuide(uint candidate, float sheetT, float closestT) {
    // Any-hit order is unspecified. An opaque hit may occlude a recorded sheet.
    return candidate != 0u && sheetT <= closestT ? candidate | coverageGuideVisible : 0u;
}

vec3 coverageDiffuseGuide(vec3 sampled, uint guide) {
    if ((guide & coverageGuideVisible) == 0u) return sampled;
    vec4 sheet = unpackUnorm4x8(guide & ~coverageGuideVisible);
    float clear = 1.0 - sheet.a * (255.0 / 127.0);
    // Leave some rear material detail at half opacity, fading continuously to
    // the sampled background as the sheet becomes invisible.
    return mix(sheet.rgb * sheet.rgb, sampled, clear * clear * clear);
}

// Radiance is linear HDR; these are coverage weights, not dielectric transmission.
void accumulateCoverage(inout vec3 radiance, inout float remaining, vec3 foreground, float alpha) {
    alpha = clamp(alpha, 0.0, 1.0);
    radiance += remaining * alpha * foreground;
    remaining *= 1.0 - alpha;
}

const int coverageDeterministicLayers = RADIANCE_COVERAGE_MODE == 2 ? 0 : 8;

// Keep the filtered AOV sum equal to the unfiltered HDR foreground. In particular,
// emission must not also remain in the diffuse/specular continuation channel.
void coverageForegroundChannels(vec3 fullRadiance, vec3 direct, vec3 emission, bool diffuse, float alpha,
    out vec3 directChannel, out vec3 indirectChannel, out vec3 specularChannel, out vec3 emissionChannel) {
    directChannel = diffuse ? alpha * direct : vec3(0.0);
    indirectChannel = diffuse ? alpha * (fullRadiance - direct - emission) : vec3(0.0);
    specularChannel = diffuse ? vec3(0.0) : alpha * (fullRadiance - emission);
    emissionChannel = alpha * emission;
}

#endif
