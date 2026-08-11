#ifndef LABPBR_WETNESS_GLSL
#define LABPBR_WETNESS_GLSL

float rainPoolNoise(dvec2 worldXZ) {
    dvec2 cellPosition = worldXZ * 0.7lf;
    uvec2 cell = uvec2(ivec2(floor(cellPosition)));
    vec2 blend = smoothstep(vec2(0.0), vec2(1.0), vec2(fract(cellPosition)));
    const float scale = 1.0 / float(0xffffffffu);
    float a = float(xxhash32(uvec3(cell, 1747u))) * scale;
    float b = float(xxhash32(uvec3(cell + uvec2(1u, 0u), 1747u))) * scale;
    float c = float(xxhash32(uvec3(cell + uvec2(0u, 1u), 1747u))) * scale;
    float d = float(xxhash32(uvec3(cell + uvec2(1u, 1u), 1747u))) * scale;
    return mix(mix(a, b, blend.x), mix(c, d, blend.x), blend.y);
}

void applyLabPbrRain(vec4 specular, vec3 position, vec3 outward, float rain,
                     inout LabPBRMat material, inout vec4 baseColour, inout vec3 shadingNormal) {
    if (rain <= 0.0 || material.transmission > EPS) return;
    int materialBlue = int(round(specular.b * 255.0));
    float porosity = materialBlue <= 64 && material.metallic == 0.0 ? float(materialBlue) / 64.0 : 0.0;
    float absorbed = rain * porosity;
    float darkening = mix(1.0, 0.55, absorbed);
    material.albedo *= darkening;
    baseColour.rgb *= darkening;

    float film = rain * mix(1.0, 0.25, porosity);
    float pool = smoothstep(0.9, 0.999, outward.y) *
        smoothstep(0.54, 0.83, rainPoolNoise(worldUBO.cameraPos.xz + dvec2(position.xz)));
    material.roughness = mix(material.roughness, min(material.roughness, mix(0.21, 0.055, pool)), film);
    shadingNormal = normalize(mix(shadingNormal, outward, pool * film * 0.8));
}

#endif
