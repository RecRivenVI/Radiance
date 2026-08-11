#ifndef WATER_CLIP_GLSL
#define WATER_CLIP_GLSL
#ifndef WATER_EXCLUSION_SET
#define WATER_EXCLUSION_SET 1
#define WATER_EXCLUSION_BINDING 12
#endif
layout(set = WATER_EXCLUSION_SET, binding = WATER_EXCLUSION_BINDING, std430) readonly buffer WaterExclusionData { vec4 records[]; } waterExclusion;
bool excludedWaterPosition(vec3 worldPosition) {
    uint count = floatBitsToUint(waterExclusion.records[0].x);
    uint offset = 1u;
    for (uint volume = 0u; volume < count; ++volume) {
        uvec4 header = floatBitsToUint(waterExclusion.records[offset]);
        uint rows = header.x & 0x7fffffffu;
        mat4 worldToLocal = mat4(waterExclusion.records[offset+1u], waterExclusion.records[offset+2u],
                                waterExclusion.records[offset+3u], waterExclusion.records[offset+4u]);
        vec4 localPosition = worldToLocal * vec4(worldPosition, 1.0);
        if ((header.x & 0x80000000u) != 0u) {
            vec3 p = localPosition.xyz;
            if (all(greaterThanEqual(p, vec3(0))) && all(lessThan(p, vec3(header.yzw)))) {
                uvec3 cell = uvec3(p);
                uint index = (cell.x * header.w + cell.z) * header.z + cell.y;
                uint words = floatBitsToUint(waterExclusion.records[offset + 5u + (index >> 7u)][(index >> 5u) & 3u]);
                if ((words & (1u << (index & 31u))) != 0u) return true;
            }
        } else {
            bool inside = true;
            for (uint plane = 0u; plane < rows; ++plane)
                inside = inside && dot(waterExclusion.records[offset+5u+plane], localPosition) <= 0.00002;
            if (inside) return true;
        }
        offset += 5u + rows;
    }
    return false;
}
#endif
