struct GuideInput {
    vec3 position;
    float coneWidth;
    vec3 incoming;
    float coneSpread;
    vec3 normal;
    float eta;
    vec3 geometricNormal;
    uint stateBits;
    vec3 previousPosition;
    uint hasPrevious;
    vec3 previousNormal;
    uint boundaryFlags;
    vec4 currentMedium;
    vec4 enclosingMedium;
    vec4 boundaryMedium;
    vec3 albedo;
    float transmission;
    uint activeMarker;
    uint mediumState;
    int isHand;
};

layout(set = 5, binding = 36, std430) buffer GuideInputBuffer {
    GuideInput entries[];
} guideInput;

uint guideInputIndex(ivec2 pixel) {
    return uint(pixel.x) + uint(pixel.y) * gl_LaunchSizeEXT.x;
}

void enqueueGuide(ivec2 pixel, MainRay source, MaterialInfo material, vec3 position,
    vec3 incoming, vec3 previousNormal, int isHand) {
    uint slot = guideInputIndex(pixel);
    guideInput.entries[slot] = GuideInput(position, source.coneWidth, incoming,
        source.coneSpread, source.normal, source.boundaryEta, source.geometricNormal,
        source.stateBits, source.prevScenePos, source.hasPrevScenePos, previousNormal,
        source.boundaryFlags, source.currentMedium, source.enclosingMedium, source.boundaryMedium,
        material.albedoValue.rgb, material.transmission, 1u, source.mediumState, isHand);
}
