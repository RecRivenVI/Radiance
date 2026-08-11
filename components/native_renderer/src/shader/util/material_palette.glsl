#ifndef MATERIAL_PALETTE_GLSL
#define MATERIAL_PALETTE_GLSL
layout(std430, buffer_reference, buffer_reference_align=8) readonly buffer MaterialBuffer {
    MaterialVertex vertices[];
};
layout(std430, buffer_reference, buffer_reference_align=8) readonly buffer MaterialDictionary {
    uvec4 header;
    uint indices[];
};
layout(std430, buffer_reference, buffer_reference_align=16) readonly buffer CompactMaterialRows {
    uvec4 rows[];
};
MaterialVertex loadMaterialVertex(uint64_t address, uint index) {
    const uint64_t compact = uint64_t(RADIANCE_COMPACT_MATERIAL_STREAM);
    if ((address & compact) != 0ul) {
        address &= ~compact;
        MaterialVertex value = MaterialBuffer(address).vertices[0];
        uvec4 row = CompactMaterialRows(address + uint64_t(MATERIAL_VERTEX_BYTES)).rows[index];
        uvec4 bits = uvec4(0u, 0x80000000u, 0x3f800000u, 0xbf800000u);
        value.textureID = row.x & 65535u;
        value.norm = uintBitsToFloat(uvec3(bits[(row.x >> 16u) & 3u], bits[(row.x >> 18u) & 3u],
                                          bits[(row.x >> 20u) & 3u]));
        if ((row.x & (1u << 22u)) == 0u) {
            // Exact IEEE-754 float(n) / 255.0 from repeating 8-bit fraction .nnnnnnnn...,
            // avoiding Vulkan OpFDiv's 2.5 ULP allowance so GPU decode is bit-identical to Java/C++.
            uvec4 channels = uvec4(row.y, row.y >> 8u, row.y >> 16u, row.y >> 24u) & 255u;
            ivec4 msb = findMSB(channels);
            uvec4 norm = (channels * 0x01010101u) << uvec4(7 - msb);
            uvec4 encoded = ((119u + uvec4(msb)) << 23u) + ((norm >> 8u) & 0x7fffffu) + ((norm >> 7u) & 1u);
            value.colorLayer = uintBitsToFloat(mix(uvec4(0u), encoded, notEqual(channels, uvec4(0u))));
        }
        value.textureUV = vec2(row.z & 65535u, row.z >> 16u) * (1.0 / 32768.0);
        value.packedData = row.w;
        return value;
    }
    if ((address & uint64_t(1)) == uint64_t(0)) return MaterialBuffer(address).vertices[index];
    address &= ~uint64_t(1);
    MaterialDictionary dictionary=MaterialDictionary(address);
    return MaterialBuffer(address+uint64_t(dictionary.header.x)*uint64_t(4)).vertices[dictionary.indices[index]];
}
#endif
