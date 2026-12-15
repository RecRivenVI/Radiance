#version 460
#extension GL_EXT_ray_tracing : require
layout(constant_id=0) const uint program=0u;
layout(location=0) rayPayloadInEXT uvec2 value;
hitAttributeEXT vec2 bary;
void main() { value=uvec2(program,uint(gl_InstanceCustomIndexEXT)+uint(gl_GeometryIndexEXT)); }
