// Diagonal half texel taps reuse neighbouring source texels. The centre
// and alpha stay on the pixel grid. Bound sharpening by local extremes.
#version 460
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D scene;
layout(std140, binding = 0) uniform Detail { vec4 params; };
void main() {
    vec2 d = 0.67 * params.xy;
    vec4 c = textureLod(scene, uv, 0.0);
    vec3 a = textureLod(scene, uv - d, 0.0).rgb;
    vec3 b = textureLod(scene, uv + d, 0.0).rgb;
    vec3 e = textureLod(scene, uv + vec2(-d.x, d.y), 0.0).rgb;
    vec3 f = textureLod(scene, uv + vec2(d.x, -d.y), 0.0).rgb;
    vec3 lo = min(min(a,b), min(e,f));
    vec3 hi = max(max(a,b), max(e,f));
    vec3 correction = (c.rgb - 0.25 * (a + b + e + f)) * (0.91 * params.z);
    vec3 bound = clamp(c.rgb * 0.45 + 0.001, 0.0, 0.12);
    color = vec4(clamp(c.rgb + clamp(correction, -bound, bound), min(c.rgb,lo), max(c.rgb,hi)), c.a);
}
