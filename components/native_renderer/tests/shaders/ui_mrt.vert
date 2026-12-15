#version 460
layout(push_constant) uniform Params { vec4 color; vec4 clip; } params;
void main() {
    vec2 position = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
    gl_Position = vec4(position, params.clip.z, 1.0);
}
