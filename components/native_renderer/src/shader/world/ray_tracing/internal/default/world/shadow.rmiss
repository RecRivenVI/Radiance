#version 460
#extension GL_EXT_ray_tracing : require
#extension GL_GOOGLE_include_directive : require

#include "util/ray.glsl"
#include "util/util.glsl"
#include "common/shared.hpp"

layout(set = 0, binding = 0) uniform sampler2D textures[];

layout(set = 5, binding = 0) uniform sampler2D transLUT;

layout(set = 2, binding = 0) uniform WorldUniform {
    WorldUBO worldUBO;
};

layout(set = 2, binding = 2) uniform SkyUniform {
    SkyUBO skyUBO;
};

layout(location = 1) rayPayloadInEXT ShadowRay shadowRay;

#include "common/celestial.glsl"
#include "util/celestial_profile.glsl"
#include "util/weather_optics.glsl"

vec2 transmittanceUv(float r, float mu) {
    float u = clamp(mu * 0.5 + 0.5, 0.0, 1.0);
    float v = clamp((r - VPT_ATMOSPHERE_RG) / (VPT_ATMOSPHERE_RT - VPT_ATMOSPHERE_RG), 0.0, 1.0);
    return vec2(u, v);
}

vec3 sampleTransmittance(float r, float mu) {
    vec2 uv = transmittanceUv(r, mu);
    return sampleTexture(transLUT, uv, false).rgb;
}

void main() {
    if (shadowRay.pad0 == 1u) { shadowRay.radiance += shadowRay.throughput; return; }
    if (worldUBO.skyType != 1u ||
        (shadowRay.pad0 != CELESTIAL_SHADOW_SUN && shadowRay.pad0 != CELESTIAL_SHADOW_MOON)) return;
    vec3 lightDirection = normalize(gl_WorldRayDirectionEXT);
    bool sun = shadowRay.pad0 == CELESTIAL_SHADOW_SUN;
    float pdf;
    vec3 radiance = celestialTextureRadiance(lightDirection, sun,
        sun ? celestialSunDirection() : celestialMoonDirection(), pdf);
    if (!any(greaterThan(radiance, vec3(0.0)))) return;
    float height = max(float(worldUBO.cameraPos.y) + sceneCameraPosition(gl_WorldRayOriginEXT, worldUBO).y + 70.0, 1.0);
    float r = clamp(VPT_ATMOSPHERE_RG + height, VPT_ATMOSPHERE_RG, VPT_ATMOSPHERE_RT);
    vec3 atmosphereDir = celestialAtmosphereDirection(lightDirection);
    vec3 transmittance = sampleTransmittance(r, atmosphereDir.y) *
        weatherTransmittance(height, atmosphereDir, skyUBO.rainGradient);
    shadowRay.radiance += radiance * transmittance * shadowRay.throughput;
}
