#ifndef PREVIOUS_SCENE_POSITION_GLSL
#define PREVIOUS_SCENE_POSITION_GLSL
// Requires the current scene vertex/index/history descriptors from vertex.glsl.
bool loadPreviousSceneTriangle(uint instanceID, uint geometryBufferIndex, uint primitiveID,
    uvec3 currentIndices, uint currentPolicy, out vec3 p0, out vec3 p1, out vec3 p2, out mat4 transform) {
    uint64_t lastPositionAddr = lastPositionBufferAddrs.addrs[geometryBufferIndex];
    uint64_t lastIndexAddr = lastIndexBufferAddrs.addrs[geometryBufferIndex];
    if (lastPositionAddr == 0 || lastIndexAddr == 0) return false;
    uvec3 previous = meshTriangleIndices(lastIndexAddr, primitiveID);
    PositionVertex first = meshPosition(lastPositionAddr, previous.x);
    if (!samePrimitiveHistory(currentIndices, currentPolicy, previous, first.pad0)) return false;
    p0 = first.pos;
    p1 = meshPosition(lastPositionAddr, previous.y).pos;
    p2 = meshPosition(lastPositionAddr, previous.z).pos;
    transform = lastObjToWorldMats.mat[instanceID];
    return true;
}
bool loadPreviousScenePos(uint instanceID, uint geometryBufferIndex, uint primitiveID, vec3 baryCoords, out vec3 prevScenePos) {
    if (lastPositionBufferAddrs.addrs[geometryBufferIndex] == 0 || lastIndexBufferAddrs.addrs[geometryBufferIndex] == 0) return false;
    uint i0, i1, i2;
    loadTriangleIndices(geometryBufferIndex, primitiveID, i0, i1, i2);
    vec3 a, b, c;
    mat4 transform;
    if (!loadPreviousSceneTriangle(instanceID, geometryBufferIndex, primitiveID, uvec3(i0, i1, i2),
        meshPosition(positionBufferAddrs.addrs[geometryBufferIndex], i0).pad0, a, b, c, transform)) return false;
    vec3 local = baryCoords.x * a + baryCoords.y * b + baryCoords.z * c;
    prevScenePos = mat3(transform) * local + transform[3].xyz;
    return true;
}

#ifndef RADIANCE_EXPLICIT_HIT_CONTEXT
bool loadPreviousSceneTriangle(uint geometryBufferIndex, uint primitiveID,
    uvec3 currentIndices, uint currentPolicy, out vec3 p0, out vec3 p1, out vec3 p2, out mat4 transform) {
    return loadPreviousSceneTriangle(gl_InstanceCustomIndexEXT, geometryBufferIndex, primitiveID,
        currentIndices, currentPolicy, p0, p1, p2, transform);
}
bool loadPreviousScenePos(uint geometryBufferIndex, uint primitiveID, vec3 baryCoords, out vec3 prevScenePos) {
    return loadPreviousScenePos(gl_InstanceCustomIndexEXT, geometryBufferIndex, primitiveID, baryCoords, prevScenePos);
}
#endif

#endif
