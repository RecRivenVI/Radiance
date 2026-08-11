#ifndef RAY_PAYLOAD_GLSL
#define RAY_PAYLOAD_GLSL

#include "common/mapping.hpp"

#ifndef RADIANCE_REFLECTION_LIMIT
#define RADIANCE_REFLECTION_LIMIT 3
#endif
#ifndef RADIANCE_PHYSICAL_REFRACTION_LIMIT
#define RADIANCE_PHYSICAL_REFRACTION_LIMIT 4
#endif
#ifndef RADIANCE_TRANSMISSION_LIMIT
#define RADIANCE_TRANSMISSION_LIMIT 8
#endif
#define RADIANCE_THIN_WALL_STEP_LIMIT 16

#define VPT_GUIDE_REFLECTION_LIMIT 1
#define VPT_GUIDE_REFRACTION_LIMIT 2
#if VPT_SPARSE_GUIDE_READER
#undef RADIANCE_REFLECTION_LIMIT
#undef RADIANCE_PHYSICAL_REFRACTION_LIMIT
#define RADIANCE_REFLECTION_LIMIT VPT_GUIDE_REFLECTION_LIMIT
#define RADIANCE_PHYSICAL_REFRACTION_LIMIT VPT_GUIDE_REFRACTION_LIMIT
#endif

#define RADIANCE_MEDIUM_CAPACITY (RADIANCE_PHYSICAL_REFRACTION_LIMIT + 1)
#define RADIANCE_PATH_EVENTS (RADIANCE_REFLECTION_LIMIT + 2 * RADIANCE_PHYSICAL_REFRACTION_LIMIT + RADIANCE_MEDIUM_CAPACITY)
#define RADIANCE_FREE_CONTINUATIONS 256

#if RADIANCE_MEDIUM_CAPACITY > 15
#error Physical medium depth exceeds the payload field
#endif

struct MainRay {
    T_VEC3 origin;
    T_FLOAT hitT;

    T_VEC3 direction;
    T_UINT seed;

    T_VEC3 radiance;
    T_FLOAT coneWidth;

    T_VEC3 throughput;
    T_FLOAT coneSpread;

    T_VEC3 prevScenePos;
    T_UINT hasPrevScenePos;

    T_VEC3 normal;
    T_UINT stateBits;

    T_VEC3 geometricNormal;

    T_VEC3 directLightRadiance;
    T_UINT pad0;

    T_VEC4 currentMedium;
    T_VEC4 enclosingMedium;
    T_VEC4 boundaryMedium;
    T_VEC3 surfaceThroughput;
    T_FLOAT boundaryEta;
    T_UINT mediumState;
    T_UINT boundaryFlags;
    T_FLOAT previousBsdfPdf;
    T_VEC3 lastScatterOrigin;
    T_FLOAT scatterRoughness;
};

const uint rayStepLowBits = 6u;
const uint rayThinWallBit = 1u << rayStepLowBits;
bool rayThinWall(MainRay ray) { return (ray.stateBits & rayThinWallBit) != 0u; }

// The current medium lives in MainRay. Ancestors are private to the invocation.
struct MediumHistory {
    T_UINT bank;
    T_UINT topRepetitions;
};

// A split preserves its first surface in one bank and traces sibling paths in
// another. The current medium stays in MainRay and takes no ancestor slot.
struct MediumAncestor {
    vec4 optical;
    uint repetitions;
};
MediumAncestor mediumAncestors[3][RADIANCE_MEDIUM_CAPACITY - 1];

struct MaterialInfo {
    T_VEC4 albedoValue;
    T_VEC3 f0;
    T_FLOAT roughness;
    T_FLOAT metallic;
    T_FLOAT transmission;
    T_FLOAT ior;
    T_FLOAT emission;
};

struct ShadowRay {
    T_VEC3 radiance;
    T_UINT queryPadding;
    T_VEC3 throughput;
    T_UINT pad0;
};

#endif
