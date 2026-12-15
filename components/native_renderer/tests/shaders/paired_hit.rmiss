#version 460
#extension GL_EXT_ray_tracing : require
layout(location=0) rayPayloadInEXT uvec2 value;
void main() { value=uvec2(~0u); }
