#ifndef RADIANCE_UPSCALE_GUIDE_FILTER_GLSL
#define RADIANCE_UPSCALE_GUIDE_FILTER_GLSL
layout(push_constant) uniform GuideUpscaleParams {
    float scaleX;
    float scaleY;
    uint srcWidth;
    uint srcHeight;
    uint dstWidth;
    uint dstHeight;
} params;

#if defined(RADIANCE_UPSCALE_DEPTH)
layout(set = 0, binding = 0, r16f) uniform readonly image2D firstHitDepthIn;
layout(set = 0, binding = 1, r16f) uniform writeonly image2D firstHitDepthOut;

float loadDepth(ivec2 coord) {
    coord = clamp(coord, ivec2(0), ivec2(int(params.srcWidth) - 1, int(params.srcHeight) - 1));
    return imageLoad(firstHitDepthIn, coord).r;
}

void upscaleDepth() {
    uvec2 coord = gl_GlobalInvocationID.xy;
    if (coord.x >= params.dstWidth || coord.y >= params.dstHeight) {
        return;
    }

    vec2 uv = (vec2(coord) + 0.5) / vec2(params.dstWidth, params.dstHeight);
    vec2 srcPixel = uv * vec2(params.srcWidth, params.srcHeight) - 0.5;
    ivec2 p0 = ivec2(floor(srcPixel));
    ivec2 p1 = p0 + ivec2(1);
    vec2 f = fract(srcPixel);

    float d00 = loadDepth(p0);
    float d10 = loadDepth(ivec2(p1.x, p0.y));
    float d01 = loadDepth(ivec2(p0.x, p1.y));
    float d11 = loadDepth(p1);

    float minDepth = min(min(d00, d10), min(d01, d11));
    float maxDepth = max(max(d00, d10), max(d01, d11));

    float bilinearX0 = mix(d00, d10, f.x);
    float bilinearX1 = mix(d01, d11, f.x);
    float bilinearDepth = mix(bilinearX0, bilinearX1, f.y);

    float edgeThreshold = max(0.5, minDepth * 0.02);
    float outputDepth = (maxDepth - minDepth) > edgeThreshold ? minDepth : bilinearDepth;

    imageStore(firstHitDepthOut, ivec2(coord), vec4(outputDepth, 0.0, 0.0, 0.0));
}
#endif

#if defined(RADIANCE_UPSCALE_MOTION)
layout(set = 0, binding = 2, rg16f) uniform readonly image2D motionVectorIn;
layout(set = 0, binding = 4, rg16f) uniform writeonly image2D motionVectorOut;

vec2 loadMotion(ivec2 coord) {
    coord = clamp(coord, ivec2(0), ivec2(int(params.srcWidth) - 1, int(params.srcHeight) - 1));
    return imageLoad(motionVectorIn, coord).xy;
}

vec2 sampleMotionBilinear(vec2 srcPixel) {
    vec2 clamped = clamp(srcPixel - 0.5, vec2(0.0), vec2(params.srcWidth - 1u, params.srcHeight - 1u));
    ivec2 p0 = ivec2(floor(clamped));
    ivec2 p1 = min(p0 + ivec2(1), ivec2(int(params.srcWidth) - 1, int(params.srcHeight) - 1));
    vec2 f = fract(clamped);

    vec2 c00 = loadMotion(p0);
    vec2 c10 = loadMotion(ivec2(p1.x, p0.y));
    vec2 c01 = loadMotion(ivec2(p0.x, p1.y));
    vec2 c11 = loadMotion(p1);

    vec2 cx0 = mix(c00, c10, f.x);
    vec2 cx1 = mix(c01, c11, f.x);
    return mix(cx0, cx1, f.y);
}

void upscaleMotion() {
    uvec2 coord = gl_GlobalInvocationID.xy;
    if (coord.x >= params.dstWidth || coord.y >= params.dstHeight) {
        return;
    }

    vec2 uv = (vec2(coord) + 0.5) / vec2(params.dstWidth, params.dstHeight);
    vec2 srcPixel = uv * vec2(params.srcWidth, params.srcHeight);
    vec2 motion = sampleMotionBilinear(srcPixel);
    motion *= vec2(params.scaleX, params.scaleY);

    imageStore(motionVectorOut, ivec2(coord), vec4(motion, 0.0, 0.0));
}
#endif

#if defined(RADIANCE_UPSCALE_NORMAL)
layout(set = 0, binding = 5, rgba16f) uniform readonly image2D normalRoughnessIn;
layout(set = 0, binding = 6, rgba16f) uniform writeonly image2D normalRoughnessOut;

vec4 loadNormalRoughness(ivec2 coord) {
    coord = clamp(coord, ivec2(0), ivec2(int(params.srcWidth) - 1, int(params.srcHeight) - 1));
    return imageLoad(normalRoughnessIn, coord);
}

vec4 sampleNormalBilinear(vec2 srcPixel) {
    vec2 clamped = clamp(srcPixel - 0.5, vec2(0.0), vec2(params.srcWidth - 1u, params.srcHeight - 1u));
    ivec2 p0 = ivec2(floor(clamped));
    ivec2 p1 = min(p0 + ivec2(1), ivec2(int(params.srcWidth) - 1, int(params.srcHeight) - 1));
    vec2 f = fract(clamped);

    vec4 c00 = loadNormalRoughness(p0);
    vec4 c10 = loadNormalRoughness(ivec2(p1.x, p0.y));
    vec4 c01 = loadNormalRoughness(ivec2(p0.x, p1.y));
    vec4 c11 = loadNormalRoughness(p1);

    vec4 cx0 = mix(c00, c10, f.x);
    vec4 cx1 = mix(c01, c11, f.x);
    return mix(cx0, cx1, f.y);
}

void upscaleNormal() {
    uvec2 coord = gl_GlobalInvocationID.xy;
    if (coord.x >= params.dstWidth || coord.y >= params.dstHeight) {
        return;
    }

    vec2 uv = (vec2(coord) + 0.5) / vec2(params.dstWidth, params.dstHeight);
    vec2 srcPixel = uv * vec2(params.srcWidth, params.srcHeight);
    vec4 normalRoughness = sampleNormalBilinear(srcPixel);

    float normalLen = length(normalRoughness.xyz);
    if (normalLen > 1e-5) {
        normalRoughness.xyz /= normalLen;
    }
    normalRoughness.w = clamp(normalRoughness.w, 0.0, 1.0);

    imageStore(normalRoughnessOut, ivec2(coord), normalRoughness);
}
#endif
#endif
