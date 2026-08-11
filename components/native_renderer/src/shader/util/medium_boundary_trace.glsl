#ifndef MEDIUM_BOUNDARY_TRACE_GLSL
#define MEDIUM_BOUNDARY_TRACE_GLSL
#include "util/medium_boundary_state.glsl"
#include "util/water_material.glsl"
#include "util/water_clip.glsl"
#include "util/ray_cone.glsl"
#if !VPT_SPARSE_GUIDE_READER
#extension GL_EXT_ray_query : require
#include "util/vertex.glsl"
#include "util/world_material_faces.glsl"
#include "util/medium_probe_hit.glsl"

void traceMediumBoundaries(vec3 origin, vec3 direction, float length, uint sourceGeometry,
    uint sourcePrimitive, vec3 pathDirection, bool localContact, inout ShadowRay queryState) {
    if (localContact) { observeMediumContact(2u); }
    else { observeMediumContact(7u); }
    rayQueryEXT query;
    // Production transmission geometry is non-opaque (ModelRules::needsAnyHit).
    // Opaque obstacles inside a medium are not boundaries of that medium.
    uint flags = gl_RayFlagsCullOpaqueEXT;
    if ((queryState.queryPadding & 3u) == 2u) flags |= gl_RayFlagsTerminateOnFirstHitEXT;
    rayQueryInitializeEXT(query,topLevelAS,flags,
        queryMask(queryTransport,true),origin,0.0,direction,length);
    while(rayQueryProceedEXT(query)) {
        if(rayQueryGetIntersectionTypeEXT(query,false)!=gl_RayQueryCandidateIntersectionTriangleEXT) continue;
        observeMediumContact(3u);
        uint geometry=getGeometryBufferIndex(rayQueryGetIntersectionInstanceCustomIndexEXT(query,false),
            rayQueryGetIntersectionGeometryIndexEXT(query,false));
        uint primitive=rayQueryGetIntersectionPrimitiveIndexEXT(query,false);
        // Mixed-facing BLASes also make ordinary opaque geometries non-opaque
        // for camera ownership. Their declared material role still excludes
        // them from medium queries; do not decode every such candidate.
        InstanceAppearance appearance=instanceAppearances.values[geometry];
        if ((appearance.materialFlags & (FACE_MEDIUM_BOUNDARY_BIT | FACE_SURFACE_LAYERS_BIT)) == 0u &&
            (appearance.flags & APPEARANCE_LOD) == 0u) continue;
        // The accepted source triangle cannot also be its opposite boundary.
        // Avoid decoding and sampling that inevitable self candidate again.
        if (geometry == sourceGeometry && primitive == sourcePrimitive) continue;
        vec2 uv=rayQueryGetIntersectionBarycentricsEXT(query,false);
        vec3 bary=vec3(1.0-uv.x-uv.y,uv);
        if(lodCovered(geometry,primitive,bary)) continue;
        uint i0,i1,i2;PositionVertex p0,p1,p2;MaterialVertex m0,m1,m2;
        loadTriangle(geometry,primitive,i0,i1,i2,p0,p1,p2,m0,m1,m2);
        observeMediumContact(4u);
        if(collectMediumBoundary(geometry,primitive,bary,rayQueryGetIntersectionFrontFaceEXT(query,false),
            rayQueryGetIntersectionTEXT(query,false),mat3(rayQueryGetIntersectionObjectToWorldEXT(query,false)),
            transpose(mat3(rayQueryGetIntersectionWorldToObjectEXT(query,false))),p0,p1,p2,m0,m1,m2,
            origin,direction,pathDirection,worldUBO.overlayTextureID,localContact,queryState)) rayQueryConfirmIntersectionEXT(query);
    }
}

bool findContactBoundary(vec3 pathDirection, vec3 position, vec3 geometricNormal, float footprint, bool entering, uint geometry, uint primitive, out ShadowRay probe) {
    // Only inspect the numerical neighbourhood of this boundary. A real air
    // gap or another legitimate water interface is never skipped afterwards.
    float scale = max(abs(position.x),max(abs(position.y),abs(position.z)));
    float epsilon = max(0.000025, scale * 0.0000002384185791015625);
    probe.queryPadding = mediumProbeTag | (entering ? 2u : 0u);
    probe.pad0 = 0u;
    probe.radiance = vec3(0);
    probe.throughput = vec3(1,0,footprint);
    // Probe across the plane, even at grazing incidence. The optical event is
    // still classified with the original path direction, not this probe ray.
    traceMediumBoundaries(position+geometricNormal*epsilon,-geometricNormal,epsilon*2.0,geometry,primitive,pathDirection,true,probe);
    return probe.pad0 != 0u;
}

void initializeCameraMedium(inout MainRay ray, SkyUBO sky) {
    if (sky.cameraSubmersionType == 1u && excludedWaterPosition(ray.origin)) {
        rayInitializeMedium(ray,1.0);
        return;
    }
    if (sky.cameraSubmersionType == 1u && sky.cameraMediumSource.z >= 0.0) {
        // Water's optical colour is shared with applyWaterMaterial. The camera
        // uses the actual fluid atlas alpha, not a fog coefficient or zero sigma.
        float alpha = textureLod(textures[nonuniformEXT(int(sky.cameraMediumSource.z))], sky.cameraMediumSource.xy, 0.0).a * sky.cameraMediumSource.w;
        rayInitializeMedium(ray, vec4(mediumAbsorption(vec4(waterOpticalTint,alpha)),waterOpticalIor));
        return;
    }
    if (sky.cameraSubmersionType != 1u && sky.cameraMediumProbe == 0u) return;
    ShadowRay probe;
    probe.queryPadding = mediumProbeTag | (sky.cameraSubmersionType == 1u ? 3u : 1u);
    probe.pad0 = 0u;
    probe.radiance = vec3(0);
    probe.throughput = vec3(1, INF_DISTANCE, 0);
    // A stable direction gives every pixel the same camera-medium definition.
    // Opaque objects inside the volume do not hide its containing boundary.
    vec3 probeDirection = normalize(vec3(.237,.893,.381));
    traceMediumBoundaries(ray.origin, probeDirection, 32000.0, ~0u, ~0u, probeDirection, false, probe);
    if (probe.throughput.z < 0.0) {
        rayInitializeMedium(ray, vec4(probe.radiance, probe.throughput.x));
    }
}

// Query only hardware-opaque candidates with the original ray's mask and face rules.
bool opaqueCoplanarHit(uint flags, uint mask, vec3 origin, vec3 direction, float minimum, float maximum,
    float distance, vec3 sourceNormal, vec3 sourceCorrection, out float floorT, out float ceilT) {
    if ((flags & (gl_RayFlagsNoOpaqueEXT | gl_RayFlagsCullOpaqueEXT)) != 0u ||
        !(distance > 0.0) || isinf(distance)) return false;
    uint bits = floatBitsToUint(distance);
    // Separate BLAS transforms can report different t values for the same
    // world plane. Keep discovery independent of the exact plane test below.
    const uint discoveryUlps = 64u;
    floorT = max(minimum, uintBitsToFloat(bits > discoveryUlps ? bits - discoveryUlps : 0u));
    ceilT = min(maximum, uintBitsToFloat(bits + discoveryUlps));
    if (!(ceilT > floorT)) return false;
    rayQueryEXT candidate;
    rayQueryInitializeEXT(candidate, topLevelAS, (flags & ~gl_RayFlagsOpaqueEXT) | gl_RayFlagsCullNoOpaqueEXT,
        mask, origin, floorT, direction, ceilT);
    while (rayQueryProceedEXT(candidate)) { }
    if (rayQueryGetIntersectionTypeEXT(candidate, true) != gl_RayQueryCommittedIntersectionTriangleEXT) return false;
    uint geometry = getGeometryBufferIndex(rayQueryGetIntersectionInstanceCustomIndexEXT(candidate, true),
        rayQueryGetIntersectionGeometryIndexEXT(candidate, true));
    uint primitive = rayQueryGetIntersectionPrimitiveIndexEXT(candidate, true);
    uint first, second, third;
    loadTriangleIndices(geometry, primitive, first, second, third);
    uint64_t addr = positionBufferAddrs.addrs[geometry];
    dvec3 a = dvec3(meshPosition(addr, first).pos);
    dvec3 b = dvec3(meshPosition(addr, second).pos);
    dvec3 c = dvec3(meshPosition(addr, third).pos);
    mat4x3 pose = rayQueryGetIntersectionObjectToWorldEXT(candidate, true);
    dmat3 linear = dmat3(mat3(pose));
    dvec3 n = normalize(cross(linear * (b - a), linear * (c - a)));
    if (!(abs(dot(n, dvec3(sourceNormal))) > 0.99999)) return false;
    dvec3 source = dvec3(origin) + double(distance) * dvec3(direction) + dvec3(sourceCorrection);
    dvec3 target = linear * a + dvec3(pose[3]);
    // Do not expand the plane test by FP32 traversal ULPs. The ray-query interval
    // finds candidates, while the two actual planes decide if there is an air gap.
    double magnitude = max(abs(source.x), max(abs(source.y), abs(source.z)));
    double tolerance = 0.00000001lf + magnitude * 0.000000000000008lf;
    return abs(dot(target - source, n)) <= tolerance;
}
#else
void initializeCameraMedium(inout MainRay ray, SkyUBO sky) {
    // Sparse guides inherit the already resolved starting medium from imaging.
}
#endif

// Trace imaging rays through Shader Execution Reordering when enabled for safe non-primary passes.
void traceSerRay(uint flags, uint mask, uint offset, uint stride, uint miss,
    vec3 origin, float minimum, vec3 direction, float maximum) {
#if defined(RADIANCE_SER_MODE) && RADIANCE_SER_MODE > 0 && !SHARC_UPDATE && \
    (VPT_SECONDARY_RAYGEN || VPT_COVERAGE_SECONDARY)
#if RADIANCE_SER_MODE >= 3
    hitObjectEXT hit;
#if RADIANCE_SER_MODE == 4
    hitObjectTraceReorderExecuteEXT(hit, topLevelAS, flags, mask, offset, stride, miss,
        origin, minimum, direction, maximum, 0);
#else
    hitObjectTraceRayEXT(hit, topLevelAS, flags, mask, offset, stride, miss, origin, minimum, direction, maximum, 0);
    hitObjectExecuteShaderEXT(hit, 0);
#endif
#else
    // Keep the whole MainRay live across hitObjectTraceRayNV + reorderThreadNV(hit):
    // NVIDIA driver 621.40 corrupts large unpadded RayPayloadKHR across NV hitObject reorder
    // unless saved before trace and restored right after reorder; partial-field copies and
    // divergent reorder control flow fail.
    MainRay _savedMainRay = mainRay;
    hitObjectNV hit;
    hitObjectTraceRayNV(hit, topLevelAS, flags, mask, offset, stride, miss, origin, minimum, direction, maximum, 0);
#if RADIANCE_SER_MODE == 2
    // Keep 1-operand reorderThreadNV(hit); the 3-operand hint form causes +5..+10 RGB8 optical drift on driver 621.40.
    reorderThreadNV(hit);
#endif
    mainRay = _savedMainRay;
    hitObjectExecuteShaderNV(hit, 0);
#endif
#else
    traceRayEXT(topLevelAS, flags, mask, offset, stride, miss, origin, minimum, direction, maximum, 0);
#endif
}

// The generic hit shaders return before BSDF sampling when a contact needs
// resolution. Resolve it here, then resume the same accepted primitive.
void traceImagingRay(uint flags, uint mask, uint offset, uint stride, uint miss,
    vec3 origin, float minimum, vec3 direction, float maximum, int payload) {
#if VPT_SPARSE_GUIDE_READER
    traceSerRay(flags, mask, offset, stride, miss, origin, minimum, direction, maximum);
#else
    float coneWidth = mainRay.coneWidth;
    uint incomingAux = mainRay.pad0;
    traceSerRay(flags, mask, offset, stride, miss, origin, minimum, direction, maximum);
#if !SHARC_UPDATE
    if ((mainRay.boundaryFlags & mediumContactPending) == 0u) return;
    uint request=mainRay.boundaryFlags;
    uint geometry=(request >> 3u) & mediumContactGeometryMask;
    uint primitive=mainRay.hasPrevScenePos;
    bool entering=(request & 2u)!=0u;
    // Pending requests carry the hardware triangle distance, before parallax.
    float hitT = mainRay.boundaryEta;
    if ((request & mediumOpaqueProbePending) == mediumOpaqueProbePending) {
        float floorT, ceilT;
        if ((mask & queryWorld) != 0u &&
            opaqueCoplanarHit(flags, queryWorld, origin, direction, minimum, maximum,
            hitT, mainRay.geometricNormal, mainRay.prevScenePos, floorT, ceilT)) {
            // The first hit already attenuated the incoming segment. Use the actual
            // opaque hit shader without applying the attenuation a second time.
            float acceptedConeWidth = mainRay.coneWidth;
            mainRay.boundaryFlags = mediumContactResume;
            mainRay.hasPrevScenePos = 0u;
            mainRay.coneWidth = coneWidth;
            mainRay.pad0 = incomingAux;
            traceRayEXT(topLevelAS, (flags & ~gl_RayFlagsOpaqueEXT) | gl_RayFlagsCullNoOpaqueEXT,
                queryWorld, offset, stride, miss, origin, floorT, direction, ceilT, 0);
            if (mainRay.boundaryFlags != opaqueContactMiss) {
                if (mainRay.boundaryFlags == mediumContactResume) mainRay.boundaryFlags = 0u;
                return;
            }
            mainRay.boundaryFlags = request;
            mainRay.hasPrevScenePos = primitive;
            mainRay.coneWidth = acceptedConeWidth;
        }
    }
    ShadowRay probe;
    bool contact = false;
    if ((request & 4u) != 0u) {
#if USE_SHARC && MCVR_SHARC_AUDIT
        if (rayThinWall(mainRay)) observeThinWallContactQuery();
#endif
        contact = findContactBoundary(direction, origin + direction * hitT, mainRay.geometricNormal,
            mainRay.coneWidth, entering, geometry, primitive, probe);
    }
    mainRay.boundaryFlags &= 3u;
    mainRay.boundaryEta=rayCurrentMedium(mainRay).w / max(entering ? mainRay.boundaryMedium.w : mainRay.enclosingMedium.w,1e-5);
    if (contact) {
        observeMediumContact(5u);
        rayResolveContact(mainRay,entering,vec4(probe.radiance,probe.throughput.x));
    }
    mainRay.boundaryFlags |= mediumContactPending | mediumContactResume | (geometry << 3u);
    mainRay.hasPrevScenePos=primitive;
    mainRay.coneWidth=coneWidth;
    mainRay.pad0=incomingAux;
    observeMediumContact(6u);
    float eps = clamp(hitT * 1e-4, 2e-4, 1e-2);
    float resumeMin = max(minimum, hitT - eps);
    float resumeMax = min(maximum, hitT + eps);
    uint resumeFlags = (flags & ~gl_RayFlagsOpaqueEXT) | gl_RayFlagsNoOpaqueEXT;
    // The narrow miss record leaves the prepared payload intact for a retry.
    const uint contactResumeMissIndex = 4u;
    traceRayEXT(topLevelAS, resumeFlags, mask, offset, stride, contactResumeMissIndex,
        origin, resumeMin, direction, resumeMax, 0);
    // Any-hit rejects other triangles and closest-hit consumes the request.
    if ((mainRay.boundaryFlags & mediumContactPending) != 0u) {
        observeMediumResumeFallback();
        mainRay.boundaryFlags &= ~mediumContactPending;
        traceRayEXT(topLevelAS, resumeFlags, mask, offset, stride, miss, origin, minimum, direction, maximum, 0);
    }
#endif
#endif
}
#endif
