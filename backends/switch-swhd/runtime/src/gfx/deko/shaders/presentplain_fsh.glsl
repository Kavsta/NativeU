// (yoshi-post-1231) YEXP_PRESENT_PLAIN=1: the present pass of a picture with no FSR, no sRGB decoding or encoding and
// neutral contrast, saturation and gamma (postcut::present_plain decides). The same operations as present_fsh.glsl's
// plain path (one sample, the exposure, the clamp) without its EASU/RCAS code: 62 registers there, a few here.
#version 460
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D scan;
layout(std140, binding = 0) uniform Present {
    vec4 grade;    // exposure, contrast, saturation, gamma (only the exposure is used: the others are 1)
    ivec4 encode;  // (all 0 here; the layout of present_fsh.glsl's block)
};

void main() {
    vec3 c = texture(scan, uv).rgb;
    c = clamp(c * grade.x, 0.0, 1.0);
    color = vec4(c, 1.0);
}
