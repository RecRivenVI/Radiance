#ifndef RADIANCE_RT_WORK_GLSL
#define RADIANCE_RT_WORK_GLSL

const uint RADIANCE_RAY_WORK_DENSE = 0x80000000u;

#ifdef RADIANCE_WRITE_RAY_WORK
#define RADIANCE_RT_WORK_ACCESS
#else
#define RADIANCE_RT_WORK_ACCESS readonly
#endif

layout(set = 5, binding = 40, std430) RADIANCE_RT_WORK_ACCESS buffer RayWorkCommands {
    uint count[4];
    uint imageWidth;
    uint imageHeight;
    uint rayCommands[12];
} rayWork;
layout(set = 5, binding = 41, std430) RADIANCE_RT_WORK_ACCESS buffer RayWorkPixels {
    uint pixels[];
} rayWorkPixels;

#undef RADIANCE_RT_WORK_ACCESS
#endif
