#ifndef RADIANCE_OPTICAL_GUIDE_WORK_GLSL
#define RADIANCE_OPTICAL_GUIDE_WORK_GLSL

struct SurfaceWorkCommand {
    uint count;
    uint width;
    uint height;
    uint depth;
};

layout(set = 5, binding = 40, std430) buffer SurfaceWorkCommands {
    SurfaceWorkCommand commands[2];
} surfaceWork;
struct SurfaceWorkEntry {
    uint pixelAndFlags;
    uint mediumState;
    uint boundaryOrAlpha;
};
layout(set = 5, binding = 41, std430) buffer SurfaceWorkPixels {
    uint imageWidth;
    uint imageHeight;
    SurfaceWorkEntry entries[];
} surfacePixels;

const uint opticalWork = 0u;
const uint coverageWork = 1u;
const uint surfaceWorkDispatchWidth = 64u;
const uint surfacePixelMask = 0x0fffffffu;

uint surfaceWorkCapacity() {
    return surfacePixels.imageWidth * surfacePixels.imageHeight;
}

uint surfaceQueueSlot(uint queue, uint index) {
    // A primary pixel belongs to at most one surface work queue.
    return queue == opticalWork ? index : surfaceWorkCapacity() - 1u - index;
}

#endif
