#ifndef SHARC_ACTIVE_PAGES_GLSL
#define SHARC_ACTIVE_PAGES_GLSL

const uint sharcEntriesPerPage = 64u;
const uint sharcPagesPerWord = 32u;

// In a fixed pipeline the SHaRC lock buffer is unused by 64-bit
// atomics. It holds the indirect arguments, occupancy words and page list.
layout(buffer_reference, buffer_reference_align = 4, std430) buffer SharcResolvePages {
    uint groupCountX;
    uint groupCountY;
    uint groupCountZ;
    uint data[];
};

uint sharcPageWordCount(uint capacity) {
    return (capacity + sharcEntriesPerPage * sharcPagesPerWord - 1u) /
           (sharcEntriesPerPage * sharcPagesPerWord);
}

void markSharcResolvePage(uint entry, uvec2 address) {
    uint page = entry / sharcEntriesPerPage;
    SharcResolvePages pages = SharcResolvePages(address);
    atomicOr(pages.data[page / sharcPagesPerWord], 1u << (page % sharcPagesPerWord));
}

#endif
