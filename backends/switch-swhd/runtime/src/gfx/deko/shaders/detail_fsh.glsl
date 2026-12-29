// Single draw replacing the handheld scene blit before the full-size HUD.
// Work in linear colour without encoding a floating-point scene as UNORM.
#version 460
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D scene;
layout(std140, binding = 0) uniform Detail { vec4 params; }; // inverse source size, strength, reserved

void main() {
    vec2 dx = vec2(params.x, 0.0);
    vec2 dy = vec2(0.0, params.y);
    vec4 c = textureLod(scene, uv, 0.0);
    vec3 w = textureLod(scene, uv - dx, 0.0).rgb;
    vec3 e = textureLod(scene, uv + dx, 0.0).rgb;
    vec3 n = textureLod(scene, uv - dy, 0.0).rgb;
    vec3 s = textureLod(scene, uv + dy, 0.0).rgb;
    vec3 low = min(min(w, e), min(n, s));
    vec3 high = max(max(w, e), max(n, s));
    vec3 residual = c.rgb - (w + e + n + s) * 0.25;
    // Constrain the filter to local colour extrema. Limit darkening near black.
    vec3 limit = min(c.rgb * 0.45 + 0.001, vec3(0.12));
    vec3 diff = clamp(residual * (0.8 * params.z), -limit, limit);
    color = vec4(clamp(c.rgb + diff, min(low, c.rgb), max(high, c.rgb)), c.a);
}
