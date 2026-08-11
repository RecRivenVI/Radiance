#ifndef RADIANCE_MESH_STREAMS_GLSL
#define RADIANCE_MESH_STREAMS_GLSL
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require

#include "common/shared.hpp"

layout(std430, buffer_reference, buffer_reference_align = 4) readonly buffer MeshIndexWords { uint values[]; };
layout(std430, buffer_reference, buffer_reference_align = 4) readonly buffer MeshPositionWords { float values[]; };
layout(std430, buffer_reference, buffer_reference_align = 4) readonly buffer MeshPositionRecords {
    PositionVertex values[];
};

uvec3 meshTriangleIndices(uint64_t address, uint primitive) {
    const uint64_t tag = uint64_t(RADIANCE_COMPACT_MESH_STREAM);
    uint first = primitive * 3u;
    MeshIndexWords words = MeshIndexWords(address & ~tag);
    if ((address & tag) == 0ul) return uvec3(words.values[first], words.values[first + 1u], words.values[first + 2u]);
    uint base = first >> 1u;
    uint low = words.values[base], high = words.values[base + 1u];
    return (first & 1u) == 0u ? uvec3(low & 65535u, low >> 16u, high & 65535u) :
                               uvec3(low >> 16u, high & 65535u, high >> 16u);
}

PositionVertex meshPosition(uint64_t address, uint index) {
    const uint64_t tag = uint64_t(RADIANCE_COMPACT_MESH_STREAM);
    if ((address & tag) == 0ul) return MeshPositionRecords(address).values[index];
    MeshPositionWords words = MeshPositionWords(address & ~tag);
    uint base = index * 3u;
    return PositionVertex(vec3(words.values[base], words.values[base + 1u], words.values[base + 2u]), 0u);
}
#endif
