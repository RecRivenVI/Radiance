#version 460
layout(push_constant) uniform Params { vec4 color; vec4 clip; } params;
layout(location=0) out vec4 color;
layout(location=1) flat out uvec4 secondaryOffscreenOutput;
void main() {
    if (gl_FragCoord.x < params.clip.x || gl_FragCoord.x >= params.clip.y) discard;
    color = params.color;
    secondaryOffscreenOutput = uvec4(17);
    if (gl_FragCoord.x > 2.0) return;
    color = params.color;
}
