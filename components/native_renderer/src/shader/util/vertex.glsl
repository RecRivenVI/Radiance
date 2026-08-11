#ifndef VERTEX_GLSL
#define VERTEX_GLSL
#include "common/render_abi.hpp"
#extension GL_EXT_nonuniform_qualifier : require

#include "common/shared.hpp"
#include "common/constants.glsl"
#include "alpha_mode.glsl"
#include "source_draw_colour.glsl"
#include "primitive_history.glsl"
#include "material_decode.glsl"
#include "vertex_shading_normal.glsl"

const uint USE_COLOR_LAYER_BIT = PACKED_COLOR_BIT;
const uint USE_TEXTURE_BIT = PACKED_TEXTURE_BIT;
const uint USE_OVERLAY_BIT = PACKED_OVERLAY_BIT;
const uint USE_GLINT_BIT = PACKED_GLINT_BIT;
const uint USE_NORM_BIT = PACKED_NORMAL_BIT;
const uint USE_LIGHT_BIT = PACKED_LIGHT_BIT;
const uint COLOR_LAYER_MIX_BIT = PACKED_COLOR_MIX_BIT;
const uint ALPHA_MODE_SHIFT = PACKED_ALPHA_SHIFT;
const uint ALPHA_MODE_MASK = PACKED_ALPHA_MASK;
const uint COORDINATE_SHIFT = PACKED_COORDINATE_SHIFT;
const uint NO_HEIGHT_SURFACE_BIT = PACKED_NO_HEIGHT_BIT;
const uint GLINT_MODE_SHIFT = PACKED_GLINT_SHIFT;
const uint GLINT_MODE_MASK = PACKED_GLINT_MASK;
const uint GLINT_MODE_ITEM = GLINT_ITEM;
const float ITEM_GLINT_UV_SCALE = 50.0;

layout(set = 1, binding = 10) readonly buffer InstanceAppearanceBuffer {
    InstanceAppearance values[];
}
instanceAppearances;


vec4 sourceDrawColour(uint geometryIndex) {
    if (geometryIndex >= uint(instanceAppearances.values.length())) return vec4(1.0);
    InstanceAppearance appearance = instanceAppearances.values[geometryIndex];
    return resolveDrawColour(appearance.flags, appearance.colorMultiply);
}


vec4 sourceEyeColour(uint geometryIndex) {
    if (geometryIndex >= uint(instanceAppearances.values.length())) return vec4(1.0);
    InstanceAppearance appearance = instanceAppearances.values[geometryIndex];
    vec4 colour = resolveEyeColour(appearance.flags,appearance.colorReplace);
    if ((appearance.flags & APPEARANCE_SOURCE_COLOUR) != 0u) colour *= appearance.sourceColour;
    return colour;
}
#ifndef CONST_ONLY
layout(set = 1, binding = 4) readonly buffer PositionBufferAddr {
    uint64_t addrs[];
}
positionBufferAddrs;

layout(set = 1, binding = 5) readonly buffer MaterialBufferAddr {
    uint64_t addrs[];
}
materialBufferAddrs;



layout(std430, buffer_reference, buffer_reference_align = 8) readonly buffer PositionBuffer {
    PositionVertex vertices[];
}
positionBuffer;

#include "util/material_palette.glsl"
#include "util/mesh_streams.glsl"

uint getGeometryBufferIndex(uint instanceID, uint geometryID) {
    return blasOffsets.offsets[instanceID] + geometryID;
}

const uint SURFACE_MATERIAL_USE_LIGHT = SURFACE_LIGHT_BIT;
const uint SURFACE_MATERIAL_AO = SURFACE_AO_BIT;
const uint SURFACE_EMBEDDED = APPEARANCE_EMBEDDED;
const uint SURFACE_CONSTANT_AMBIENT_LIGHT = APPEARANCE_CONSTANT_AMBIENT_LIGHT;
float flywheelCardinalLight(InstanceAppearance appearance, uint mode, vec3 normal) {
    if (mode == 0u) return 1.0;
    vec3 squared = normal * normal;
    if (mode == 1u) {
        if ((appearance.flags & SURFACE_CONSTANT_AMBIENT_LIGHT) != 0u) {
            return min(squared.x * 0.6 + squared.y * 0.9 + squared.z * 0.8, 1.0);
        }
        return min(squared.x * 0.6 + squared.y * 0.25 * (3.0 + normal.y)
            + squared.z * 0.8, 1.0);
    }
    float light0 = max(0.0, dot(appearance.entityLight0.xyz, normal));
    float light1 = max(0.0, dot(appearance.entityLight1.xyz, normal));
    return min(1.0, (light0 + light1) * 0.6 + 0.4);
}

vec2 flywheelCrumblingUv(vec3 position, vec3 normal) {
    vec3 alignment = abs(normal);
    if (alignment.y >= alignment.x && alignment.y >= alignment.z)
        return normal.y < 0.0 ? vec2(position.x, -position.z) : position.xz;
    if (alignment.z >= alignment.x)
        return normal.z < 0.0 ? vec2(-position.x, -position.y)
            : vec2(position.x, -position.y);
    return normal.x < 0.0 ? vec2(-position.z, -position.y)
        : vec2(position.z, -position.y);
}













vec2 transformGlintUv(mat4 textureMat, vec2 uv, uint packedData) {
    // Vanilla uses setupGlintTexturing(8.0) for items and 0.16 for entities.
    // The UBO stores the entity matrix; this exact ratio recovers item glint.
    vec2 scaledUv = getGlintMode(packedData) == GLINT_MODE_ITEM
        ? uv * ITEM_GLINT_UV_SCALE
        : uv;
    return (textureMat * vec4(scaledUv, 0.0, 1.0)).xy;
}












void loadTriangleIndices(uint geometryBufferIndex, uint primitiveID, out uint i0, out uint i1, out uint i2) {
    uvec3 indices = meshTriangleIndices(indexBufferAddrs.addrs[geometryBufferIndex], primitiveID);
    i0 = indices.x;
    i1 = indices.y;
    i2 = indices.z;
}

void loadTrianglePositions(uint geometryBufferIndex,
                           uint i0,
                           uint i1,
                           uint i2,
                           out PositionVertex p0,
                           out PositionVertex p1,
                           out PositionVertex p2) {
    uint64_t address = positionBufferAddrs.addrs[geometryBufferIndex];
    p0 = meshPosition(address, i0);
    p1 = meshPosition(address, i1);
    p2 = meshPosition(address, i2);
}

#include "util/voxy_material.glsl"

void loadTriangleMaterial(uint geometryBufferIndex,
                          uint i0,
                          uint i1,
                          uint i2,
                          out MaterialVertex m0,
                          out MaterialVertex m1,
                          out MaterialVertex m2) {
    if (isLodGeometry(geometryBufferIndex)) {
        m0 = lodVertex(geometryBufferIndex, i0);
        m1 = lodVertex(geometryBufferIndex, i1);
        m2 = lodVertex(geometryBufferIndex, i2);
        return;
    }
    uint64_t address=materialBufferAddrs.addrs[geometryBufferIndex];
    m0 = loadMaterialVertex(address,i0);
    m1 = loadMaterialVertex(address,i1);
    m2 = loadMaterialVertex(address,i2);
}

const uint SURFACE_COLOR_MULTIPLY = APPEARANCE_COLOR_MULTIPLY;
const uint SURFACE_COLOR_REPLACE = APPEARANCE_COLOR_REPLACE;
const uint SURFACE_UV_OFFSET = APPEARANCE_UV_OFFSET;
const uint SURFACE_FLUID_UV = APPEARANCE_FLUID_UV;
const uint SURFACE_SHADOW_UV = APPEARANCE_SHADOW_UV;
const uint SURFACE_OVERRIDE_OVERLAY = APPEARANCE_OVERRIDE_OVERLAY;
const uint SURFACE_OVERRIDE_LIGHT = APPEARANCE_OVERRIDE_LIGHT;
const uint SURFACE_OVERRIDE_TEXTURE = APPEARANCE_OVERRIDE_TEXTURE;
const uint SURFACE_CRUMBLING = APPEARANCE_CRUMBLING;
const uint SURFACE_NORMAL_CORRECTION = APPEARANCE_NORMAL_CORRECTION;

void applyLocalSurface(InstanceAppearance appearance, inout MaterialVertex material) {
    if ((appearance.flags & APPEARANCE_LOCAL_SURFACE) == 0u) return;
    if ((appearance.flags & APPEARANCE_SOURCE_COLOUR) != 0u)
        material.colorLayer *= appearance.sourceColour;
    if ((appearance.flags & APPEARANCE_UV_AFFINE) != 0u) {
        vec3 sourceUv = vec3(material.textureUV, 1.0);
        material.textureUV = vec2(dot(appearance.uvTransform0.xyz, sourceUv),
                                  dot(appearance.uvTransform1.xyz, sourceUv));
    }
    if ((appearance.flags & SURFACE_OVERRIDE_OVERLAY) != 0u && (material.packedData & USE_OVERLAY_BIT) != 0u)
        material.overlayUV = appearance.overlay;
    if ((appearance.flags & SURFACE_OVERRIDE_LIGHT) != 0u && (material.packedData & USE_LIGHT_BIT) != 0u)
        material.lightUV = appearance.light;
}

void applyFlywheelAppearanceBase(uint geometryBufferIndex,
                                 PositionVertex positions[3],
                                 inout MaterialVertex materials[3]) {
    uint flags = instanceAppearances.values[geometryBufferIndex].flags;
    if (flags == 0u && instanceAppearances.values[geometryBufferIndex].sectionColourTarget.w == 0.0) return;

    InstanceAppearance appearance = instanceAppearances.values[geometryBufferIndex];
    for (int i = 0; i < 3; ++i) {
        if (appearance.sectionColourTarget.w != 0.0) {
            materials[i].colorLayer.rgb = mix(hasColorLayer(materials[i].packedData) ? materials[i].colorLayer.rgb : vec3(1.0),
                appearance.sectionColourTarget.rgb,
                clamp(dot(appearance.sectionColourPlane, vec4(positions[i].pos, 1.0)), 0.0, 1.0));
            materials[i].packedData |= USE_COLOR_LAYER_BIT;
        }
        if ((appearance.flags & SURFACE_NORMAL_CORRECTION) != 0u) {
            materials[i].norm = mat3(appearance.normalCorrection0.xyz,
                appearance.normalCorrection1.xyz, appearance.normalCorrection2.xyz) * materials[i].norm;
        }
        if ((appearance.flags & SURFACE_COLOR_MULTIPLY) != 0u)
            materials[i].colorLayer *= appearance.colorMultiply;
        applyLocalSurface(appearance, materials[i]);
        if ((appearance.flags & SURFACE_COLOR_REPLACE) != 0u)
            materials[i].colorLayer = appearance.colorReplace;
        if ((appearance.flags & SURFACE_UV_OFFSET) != 0u)
            materials[i].textureUV += appearance.uv.xy;
        if ((appearance.flags & SURFACE_FLUID_UV) != 0u)
            materials[i].textureUV.y = appearance.uv.w
                + positions[i].pos.y * appearance.fluidProgress * appearance.uv.z;
        if ((appearance.flags & SURFACE_SHADOW_UV) != 0u) {
            vec2 shadowPosition = positions[i].pos.xz * appearance.uv.xy + appearance.uv.zw;
            materials[i].textureUV = shadowPosition * 0.5 / appearance.shadow.x + 0.5;
            materials[i].colorLayer.a = appearance.shadow.y;
        }
        if ((appearance.flags & SURFACE_OVERRIDE_OVERLAY) != 0u
            && (appearance.flags & APPEARANCE_LOCAL_SURFACE) == 0u
            && (appearance.materialFlags & 1u) != 0u) {
            materials[i].overlayUV = appearance.overlay;
            materials[i].packedData |= USE_OVERLAY_BIT;
        }
        if ((appearance.flags & SURFACE_OVERRIDE_LIGHT) != 0u
            && (appearance.flags & APPEARANCE_LOCAL_SURFACE) == 0u
            && (appearance.materialFlags & SURFACE_MATERIAL_USE_LIGHT) != 0u) {
            materials[i].lightUV = max(materials[i].lightUV, appearance.light);
            materials[i].packedData |= USE_LIGHT_BIT;
        }
        if ((appearance.flags & SURFACE_OVERRIDE_TEXTURE) != 0u) {
            materials[i].textureID = appearance.textureOverride;
            materials[i].packedData |= USE_TEXTURE_BIT;
        }
    }
}

void applyFlywheelFragmentLighting(uint geometryBufferIndex, vec3 localPosition,
                                   vec3 localNormal, inout vec4 color,
                                   inout ivec2 lightUv) {
    // Path tracing supplies all level-based and directional lighting. The vanilla lightmap,
    // the cardinal face-shade formula and dynamically sampled Flywheel/Sable light are
    // intentionally not applied, so ray-traced surfaces only receive physical illumination.
    InstanceAppearance appearance = instanceAppearances.values[geometryBufferIndex];
    if ((appearance.flags & SURFACE_CRUMBLING) != 0u
        && appearance.textureOverride != 0u) {
        vec3 sourceNormal = localNormal;
        if ((appearance.flags & SURFACE_NORMAL_CORRECTION) != 0u) {
            mat3 correction = mat3(appearance.normalCorrection0.xyz,
                appearance.normalCorrection1.xyz, appearance.normalCorrection2.xyz);
            sourceNormal = inverse(correction) * sourceNormal;
        }
        vec3 crumblingPosition = (appearance.crumblingTransform * vec4(localPosition, 1.0)).xyz;
        vec3 crumblingNormal = normalize(mat3(appearance.crumblingNormal0.xyz,
            appearance.crumblingNormal1.xyz, appearance.crumblingNormal2.xyz) * sourceNormal);
        vec2 crumblingUv = fract(flywheelCrumblingUv(crumblingPosition, crumblingNormal));
        vec4 crumbling = textureLod(
            textures[nonuniformEXT(appearance.textureOverride)], crumblingUv, 0.0);
        if (crumbling.a >= 0.1) { color.rgb *= 2.0 * crumbling.rgb; }
    }
}

void loadTriangleCoverage(uint geometryBufferIndex, uint primitiveID,
                          out uint i0, out uint i1, out uint i2,
                          out PositionVertex p0, out PositionVertex p1, out PositionVertex p2,
                          out MaterialVertex m0, out MaterialVertex m1, out MaterialVertex m2) {
    loadTriangleIndices(geometryBufferIndex, primitiveID, i0, i1, i2);
    loadTrianglePositions(geometryBufferIndex, i0, i1, i2, p0, p1, p2);
    loadTriangleMaterial(geometryBufferIndex, i0, i1, i2, m0, m1, m2);
    PositionVertex positions[3] = PositionVertex[3](p0, p1, p2);
    MaterialVertex materials[3] = MaterialVertex[3](m0, m1, m2);
    applyFlywheelAppearanceBase(geometryBufferIndex, positions, materials);
    m0 = materials[0]; m1 = materials[1]; m2 = materials[2];
}

void loadTriangle(uint geometryBufferIndex,
                  uint primitiveID,
                  out uint i0,
                  out uint i1,
                  out uint i2,
                  out PositionVertex p0,
                  out PositionVertex p1,
                  out PositionVertex p2,
                  out MaterialVertex m0,
                  out MaterialVertex m1,
                  out MaterialVertex m2) {
    loadTriangleIndices(geometryBufferIndex, primitiveID, i0, i1, i2);
    loadTrianglePositions(geometryBufferIndex, i0, i1, i2, p0, p1, p2);
    loadTriangleMaterial(geometryBufferIndex, i0, i1, i2, m0, m1, m2);

    MaterialVertex materials[3] = MaterialVertex[3](m0, m1, m2);
    PositionVertex positions[3] = PositionVertex[3](p0, p1, p2);
    applyFlywheelAppearanceBase(geometryBufferIndex, positions, materials);
    m0 = materials[0]; m1 = materials[1]; m2 = materials[2];
}
#endif

#include "util/voxy_material.glsl"
#endif
