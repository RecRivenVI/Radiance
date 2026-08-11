#ifndef MEDIUM_CONTACT_OBSERVE_GLSL
#define MEDIUM_CONTACT_OBSERVE_GLSL
#include "common/sharc_audit_layout.hpp"
#if USE_SHARC && MCVR_SHARC_AUDIT
#include "util/rt_pixel.glsl"
#include "util/sharc_config.glsl"
layout(std430, buffer_reference, buffer_reference_align=4) buffer MediumContactCounters { uint values[]; };
void observeSampledMediumValue(uint slot, uint value) {
    if ((RADIANCE_PIXEL.x & 15u) != 0u || (RADIANCE_PIXEL.y & 15u) != 0u) return;
    uint64_t address=uint64_t(sharcConfig.auditAddress.x)|(uint64_t(sharcConfig.auditAddress.y)<<32);
    if(address!=uint64_t(0))atomicAdd(MediumContactCounters(address).values[slot],value);
}
void observeSampledMediumCounter(uint slot) { observeSampledMediumValue(slot,1u); }
void observePathSegment(uint base, uint lowBase, uint bounce, float weight) {
    uint b=min(bounce,uint(RADIANCE_AUDIT_BOUNCES-1));
    observeSampledMediumCounter(base+b);
    uint band=weight<0.1 ? 0u : weight<0.5 ? 1u : 2u;
    observeSampledMediumCounter(lowBase+band*uint(RADIANCE_AUDIT_BOUNCES)+b);
}
void observeMediumAbsorption(uint countSlot, uint lossSlot, vec3 attenuation) {
    observeSampledMediumCounter(countSlot);
    float loss=clamp(1.0-dot(attenuation,vec3(0.2126,0.7152,0.0722)),0.0,1.0);
    observeSampledMediumValue(lossSlot,uint(round(loss*1000.0)));
}
#define observeTransportCounter(index) observeSampledMediumCounter(uint(index))
#define observeSecondaryPathSegment(b,w) observePathSegment(uint(RADIANCE_AUDIT_SECONDARY_SEGMENTS),uint(RADIANCE_AUDIT_SECONDARY_LOW),uint(b),w)
#define observeUpdatePathSegment(b,w) observePathSegment(uint(RADIANCE_AUDIT_UPDATE_SEGMENTS),uint(RADIANCE_AUDIT_UPDATE_LOW),uint(b),w)
#define observePhysicalAbsorption(a) observeMediumAbsorption(uint(RADIANCE_AUDIT_PHYSICAL_ABSORPTIONS),uint(RADIANCE_AUDIT_PHYSICAL_LOSS),a)
#define observeThinAbsorption(a) observeMediumAbsorption(uint(RADIANCE_AUDIT_THIN_ABSORPTIONS),uint(RADIANCE_AUDIT_THIN_LOSS),a)
#define observeMediumContact(index) observeSampledMediumCounter(8u + (index))
#define observeMediumResumeFallback() observeSampledMediumCounter(28u)
#define observeThinWallTransition() observeSampledMediumCounter(29u)
#define observeThinWallContactQuery() observeSampledMediumCounter(30u)
#else
#define observeTransportCounter(index)
#define observeSecondaryPathSegment(b,w)
#define observeUpdatePathSegment(b,w)
#define observePhysicalAbsorption(a)
#define observeThinAbsorption(a)
#define observeMediumContact(index)
#define observeMediumResumeFallback()
#define observeThinWallTransition()
#define observeThinWallContactQuery()
#endif
#endif
