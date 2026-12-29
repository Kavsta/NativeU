// Combine a mild phase correction with contrast restoration. Attenuate
// sharpening across hard edges, and bound all channels independently.
#version 460
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D scene;
layout(std140, binding = 0) uniform Detail { vec4 params; };
void main() {
    vec2 f = fract(uv / params.xy - 0.5);
    vec2 delta = f * (1.0 - f) * (2.0 * f - 1.0);
    vec2 p = uv + (0.65 * params.z) * params.xy * delta;
    vec2 dx = vec2(params.x, 0.0);
    vec2 dy = vec2(0.0, params.y);
    vec4 c = textureLod(scene, p, 0.0);
    vec3 a = textureLod(scene, p - dx, 0.0).rgb;
    vec3 b = textureLod(scene, p + dx, 0.0).rgb;
    vec3 e = textureLod(scene, p - dy, 0.0).rgb;
    vec3 g = textureLod(scene, p + dy, 0.0).rgb;
    vec3 lo = min(min(a,b), min(e,g));
    vec3 hi = max(max(a,b), max(e,g));
    vec3 gain = params.z * clamp(0.95 - 0.68 * (hi - lo), 0.28, 0.95);
    vec3 diff = (c.rgb - (a+b+e+g)*0.25) * gain;
    vec3 limit = clamp(c.rgb * 0.42 + 0.001, 0.0, 0.10);
    color = vec4(clamp(c.rgb + clamp(diff, -limit, limit), min(c.rgb,lo), max(c.rgb,hi)), c.a);
}
