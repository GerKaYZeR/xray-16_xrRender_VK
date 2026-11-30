#version 450
layout(location = 0) in vec3 inPos;
layout(location = 1) in uint inColor;
layout(location = 2) in vec2 inUV;
layout(push_constant) uniform Push { vec2 screen; } pc;
layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vUV;
void main() {
    vec2 ndc = inPos.xy / pc.screen * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);
    vec4 c = unpackUnorm4x8(inColor); // цвет ARGB: x=B, y=G, z=R, w=A
    vColor = vec4(c.z, c.y, c.x, c.w);
    vUV = inUV;
}
