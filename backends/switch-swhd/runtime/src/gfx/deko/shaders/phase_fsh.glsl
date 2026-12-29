// Keep colour within the bilinear footprint. Adjust interpolation weights
// towards texel centres, with a continuous transition at the half-way point.
#version 460
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D scene;
layout(std140, binding = 0) uniform Detail { vec4 params; };
void main() {
    vec2 f = fract(uv / params.xy - 0.5);
    vec2 offset = f * (1.0 - f) * (2.0 * f - 1.0) * params.z;
    color = textureLod(scene, uv + params.xy * offset, 0.0);
}
