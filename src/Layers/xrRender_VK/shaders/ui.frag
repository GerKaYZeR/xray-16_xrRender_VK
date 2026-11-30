#version 450
layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vUV;
layout(location = 0) out vec4 outColor;
void main() {
    // ВРЕМЕННО: пока нет текстур, красим градиентом по UV
    vec3 tint = vec3(0.6 + 0.4 * vUV.x, 0.6 + 0.4 * vUV.y, 0.8);
    outColor = vec4(vColor.rgb * tint, vColor.a);
}
