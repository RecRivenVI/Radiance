#ifndef RADIANCE_RT_PIXEL_GLSL
#define RADIANCE_RT_PIXEL_GLSL

#if VPT_SECONDARY_RAYGEN
uvec3 secondaryImagePixel;
uvec3 secondaryImageExtent;
#define RADIANCE_PIXEL secondaryImagePixel
#define RADIANCE_IMAGE_SIZE secondaryImageExtent
#elif defined(RADIANCE_COMPUTE_RAY_CONTEXT)
#define RADIANCE_PIXEL gl_GlobalInvocationID
#define RADIANCE_IMAGE_SIZE uvec3(rayWork.imageWidth, rayWork.imageHeight, 1)
#elif VPT_SPARSE_GUIDE_READER || VPT_COVERAGE_BACKGROUND_READER
#include "util/optical_guide_work.glsl"

#if VPT_COVERAGE_BACKGROUND_READER
const uint surfaceReadQueue = coverageWork;
#else
const uint surfaceReadQueue = opticalWork;
#endif

uint surfaceWorkIndex() {
    return gl_LaunchIDEXT.y * surfaceWorkDispatchWidth + gl_LaunchIDEXT.x;
}

bool surfaceWorkActive() {
    return surfaceWorkIndex() < surfaceWork.commands[surfaceReadQueue].count;
}

uvec3 surfaceWorkImagePixel(uint index) {
    return uvec3(index % surfacePixels.imageWidth, index / surfacePixels.imageWidth, 0u);
}

#if VPT_COVERAGE_RAYGEN
uvec3 coveragePixel;
#define RADIANCE_PIXEL coveragePixel
#else
uvec3 surfaceWorkImagePixel() {
    uint index = surfacePixels.entries[surfaceQueueSlot(surfaceReadQueue, surfaceWorkIndex())].pixelAndFlags &
        surfacePixelMask;
    return surfaceWorkImagePixel(index);
}
#define RADIANCE_PIXEL surfaceWorkImagePixel()
#endif
#define RADIANCE_IMAGE_SIZE uvec3(surfacePixels.imageWidth, surfacePixels.imageHeight, 1u)
#elif defined(RADIANCE_QUEUED_RAYS)
#include "util/rt_work.glsl"

uint rayWorkIndex() {
    return gl_LaunchIDEXT.y * gl_LaunchSizeEXT.x + gl_LaunchIDEXT.x;
}

bool rayWorkActive() {
#if RADIANCE_MEDIA_QUEUE
    if ((rayWork.count[0] & RADIANCE_RAY_WORK_DENSE) != 0u) return true;
#endif
    return rayWorkIndex() < rayWork.count[RADIANCE_QUEUED_RAYS];
}

uvec3 rayImageInvocation() {
#if RADIANCE_MEDIA_QUEUE
    if ((rayWork.count[0] & RADIANCE_RAY_WORK_DENSE) != 0u) return gl_LaunchIDEXT;
#endif
    uint capacity = rayWork.imageWidth * rayWork.imageHeight;
    uint pixel = rayWorkPixels.pixels[RADIANCE_QUEUED_RAYS * capacity + rayWorkIndex()];
    return uvec3(pixel % rayWork.imageWidth, pixel / rayWork.imageWidth, 0);
}

#define RADIANCE_PIXEL rayImageInvocation()
#define RADIANCE_IMAGE_SIZE uvec3(rayWork.imageWidth, rayWork.imageHeight, 1)
#else
#define RADIANCE_PIXEL gl_LaunchIDEXT
#define RADIANCE_IMAGE_SIZE gl_LaunchSizeEXT
#endif

#endif
