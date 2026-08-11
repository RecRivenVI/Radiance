#ifndef CELESTIAL_PROFILE_GLSL
#define CELESTIAL_PROFILE_GLSL
#extension GL_EXT_nonuniform_qualifier : require
#include "util/random.glsl"
#include "util/weather_optics.glsl"
#if defined(VPT_SUN_RADIANCE)
#define CELESTIAL_SUN_ENERGY VPT_SUN_RADIANCE
#define CELESTIAL_MOON_ENERGY VPT_MOON_RADIANCE
#else
#define CELESTIAL_SUN_ENERGY ADV_SUN_RADIANCE
#define CELESTIAL_MOON_ENERGY ADV_MOON_RADIANCE
#endif
// SUN/MOON_RADIANCE are reference beam irradiance, not texture radiance.
// Profile integration is source-owned and refreshed on texture reload.
const uint CELESTIAL_SHADOW_SUN = 2u;
const uint CELESTIAL_SHADOW_MOON = 3u;

float celestialExtent(bool sun) { return tan(sun ? .03 : .05); }

void celestialBasis(vec3 axis, out vec3 right, out vec3 up) {
    right = celestialApplySouthOffset(vec3(0,0,1));
    up = normalize(cross(right,axis));
}
bool celestialUv(vec3 direction, bool sun, vec3 axis, out vec2 uv, out float pdf) {
    float z=dot(direction,axis), extent=celestialExtent(sun);
    if(z<=0){pdf=0;return false;}
    vec3 right,up;celestialBasis(axis,right,up);
    vec2 q=vec2(dot(direction,right),dot(direction,up))/z;
    if(any(greaterThan(abs(q),vec2(extent)))){pdf=0;return false;}
    uv=q/extent*.5+.5;
    pdf=pow(1+dot(q,q),1.5)/(4*extent*extent);
    return true;
}
vec3 celestialTextureRadiance(vec3 direction, bool sun, vec3 axis, out float pdf) {
    vec2 uv;
    if(!celestialUv(direction,sun,axis,uv,pdf))return vec3(0);
    uint id=sun?skyUBO.sunTextureID:skyUBO.moonTextureID;
    if(id==0xFFFFFFFFu)return vec3(0);
    vec2 tileCount=sun?vec2(1):vec2(4,2);
    vec2 tile=sun?vec2(0):vec2(skyUBO.moonPhase%4u,skyUBO.moonPhase/4u%2u);
    ivec2 size=textureSize(textures[nonuniformEXT(id)],0);
    vec2 halfTexel=.5/vec2(size);
    vec2 at=clamp((tile+uv)/tileCount,tile/tileCount+halfTexel,(tile+1)/tileCount-halfTexel);
    vec4 value=textureLod(textures[nonuniformEXT(id)],at,0);
    float integral=sun?skyUBO.celestialProfile.x:skyUBO.celestialProfile.y;
    return integral>1e-10 ? weatherDirectStrength(skyUBO.rainGradient, skyUBO.thunderGradient)*value.rgb*value.a*(sun?CELESTIAL_SUN_ENERGY:CELESTIAL_MOON_ENERGY)/integral:vec3(0);
}

vec2 celestialProbabilities() {
    vec3 sun = CELESTIAL_SUN_ENERGY;
    vec3 moon = CELESTIAL_MOON_ENERGY * skyUBO.celestialProfile.z;
    return celestialSelectionWeights(vec2(max(max(sun.x, sun.y), sun.z),
                                         max(max(moon.x, moon.y), moon.z)));
}

vec3 sampleCelestialDirection(inout uint seed, out float pdf, out vec3 axis, out uint source) {
    vec3 sunAxis = celestialSunDirection(), moonAxis = celestialMoonDirection();
    vec2 probabilities = celestialProbabilities();
    pdf = 0.0;
    axis = vec3(0.0);
    source = CELESTIAL_SHADOW_SUN;
    if (probabilities.x + probabilities.y <= 0.0) return axis;
    bool sun = probabilities.x >= 1.0 || (probabilities.x > 0.0 && rand(seed) < probabilities.x);
    axis = sun ? sunAxis : moonAxis;
    source = sun ? CELESTIAL_SHADOW_SUN : CELESTIAL_SHADOW_MOON;
    vec3 right,up;celestialBasis(axis,right,up);
    float extent=celestialExtent(sun);
    vec2 q=(vec2(rand(seed),rand(seed))*2-1)*extent;
    vec3 direction=normalize(axis+right*q.x+up*q.y);
    pdf=pow(1+dot(q,q),1.5)/(4*extent*extent) * (sun ? probabilities.x : probabilities.y);
    return direction;
}
float celestialMis(float pdfA,float pdfB){return pdfA*pdfA/max(pdfA*pdfA+pdfB*pdfB,1e-20);}

vec3 celestialDiskRadiance(vec3 direction, float bsdfPdf) {
    vec3 sunAxis = celestialSunDirection(), moonAxis = celestialMoonDirection();
    vec2 probabilities = celestialProbabilities();
    vec3 radiance = vec3(0.0);
    for (int i = 0; i < 2; ++i) {
        if (probabilities[i] <= 0.0) continue;
        bool sun = i == 0;
        float diskPdf;
        vec3 contribution = celestialTextureRadiance(direction, sun, sun ? sunAxis : moonAxis, diskPdf);
        float weight = bsdfPdf > 0.0 ? celestialMis(bsdfPdf, probabilities[i] * diskPdf) : 1.0;
        radiance += contribution * weight;
    }
    return radiance;
}
#endif
