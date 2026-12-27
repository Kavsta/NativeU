// test_lean_fs <directory of .glsl>: each fragment text and what shader_text::lean_fs makes of it are drawn with the same random inputs into a
// float target, and compared. The texts are a game's own fragment states, as the console keeps them in /WiiU-nx/cache. tools/test_lean_fs.sh
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "../port/switch/shader_text.h"
const int W = 256, H = 256;
static unsigned rs = 1; static float rnd() { rs = rs * 1664525u + 1013904223u; return (rs >> 8) / 16777216.0f; }
static std::string rd(const std::string &p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
static const char *VS = R"(#version 450
layout(location = 0) out vec4 vColor; layout(location = 1) out vec4 vTc01; layout(location = 2) out vec4 vTc2w; layout(location = 3) out vec4 vQuat;
layout(location = 4) out vec4 vView; layout(location = 5) out vec4 v5; layout(location = 6) out vec4 vTan;
uniform uint seed;
uint h(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
uint n; float r() { n = h(n + 0x9e3779b9u); return float(n >> 8) / 16777216.0; }
vec4 r4() { return vec4(r(), r(), r(), r()); }
void main() {
    int c = gl_VertexID / 6, k = gl_VertexID % 6; vec2 q = vec2((k == 1 || k == 2 || k == 4) ? 1 : 0, (k == 2 || k == 4 || k == 5) ? 1 : 0);
    n = h(uint(gl_VertexID) * 7919u + seed);
    vColor = r4() * 1.1 - 0.05; vTc01 = r4() * 3.0 - 1.0; vTc2w = r4() * 3.0 - 1.0; vTc2w.w = 1.0; vQuat = r4() * 2.0 - 1.0; vView = (r4() * 2.0 - 1.0) * 5.0;
    vTan = r4() * 2.0 - 1.0; v5 = r4();
    // (a tangent goes with its normal, as a model's: a normal longer than 1 reads past the light tables' ends, where the old text went on)
    n = h(uint(c) * 104729u + seed); vQuat = r4() * 2.0 - 1.0; vTan = r4() * 2.0 - 1.0; vTan.xyz -= vQuat.xyz * dot(vTan.xyz, vQuat.xyz) / dot(vQuat.xyz, vQuat.xyz);
    gl_Position = vec4((vec2(c % 32, c / 32) + q) / 16.0 - 1.0, r() * 0.5, 1.0); })";
static GLuint prog(const std::string &fs, std::string &err) {
    GLuint p = glCreateProgram(); const char *t[2] = {VS, fs.c_str()}; char b[2000];
    for (int i = 0; i < 2; ++i) { GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); glShaderSource(s, 1, &t[i], nullptr); glCompileShader(s); GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok); if (!ok) { glGetShaderInfoLog(s, 2000, 0, b); err = b; return 0; } glAttachShader(p, s); glDeleteShader(s); }
    glLinkProgram(p); GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { glGetProgramInfoLog(p, 2000, 0, b); err = b; return 0; } return p; }
int main(int, char **av) {
    EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr); eglInitialize(d, 0, 0); eglBindAPI(EGL_OPENGL_API);
    EGLint ca[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE}; EGLConfig cf = 0; EGLint nc = 0; eglChooseConfig(d, ca, &cf, 1, &nc);
    EGLint xa[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5, EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext c = eglCreateContext(d, cf, 0, xa); if (!eglMakeCurrent(d, 0, 0, c)) { puts("no context"); return 1; }
    printf("%s\n", glGetString(GL_RENDERER));
    GLuint vao, fb, tx, tex[4], lut, ubo; glGenVertexArrays(1, &vao); glBindVertexArray(vao); glGenTextures(1, &tx); glBindTexture(GL_TEXTURE_2D, tx); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, W, H);
    glGenFramebuffers(1, &fb); glBindFramebuffer(GL_FRAMEBUFFER, fb); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tx, 0); glViewport(0, 0, W, H);
    glGenTextures(4, tex); for (int t = 0; t < 4; ++t) { std::vector<unsigned char> p(64 * 64 * 4); for (auto &x : p) x = rnd() * 255.99f; for (size_t i = 0; i < p.size(); ++i) if (i % 4 < 2) p[i] = 40 + p[i] * 176 / 255; glActiveTexture(GL_TEXTURE0 + t); glBindTexture(GL_TEXTURE_2D, tex[t]); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, p.data()); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); }
    // the light tables: smooth ones, 12 bits a value and 12 a step, as the game's (signed ones: entry i is i - 256 above 127)
    glGenTextures(1, &lut); glActiveTexture(GL_TEXTURE8); glBindTexture(GL_TEXTURE_2D, lut); std::vector<unsigned char> l(256 * 24 * 4);
    for (int s = 0; s < 24; ++s) { float a = 1 + rnd() * 5, b = rnd() * 6; bool two = s < 16; for (int i = 0; i < 256; ++i) { int j = i; auto f = [&](int k) { return .5f + .5f * sinf(b + a * k / 128.0f); }; float v = two && i > 127 ? f(j - 256) : f(j), w = two && i > 127 ? f(j - 255) : f(j + 1);
        int vi = std::clamp(int(v * 4095), 0, 4095), di = std::clamp(int(((w - v) + 1) * 2047.5f), 0, 4095); unsigned char *o = &l[(s * 256 + i) * 4]; o[0] = vi >> 4; o[1] = (vi & 15) * 17; o[2] = di >> 4; o[3] = (di & 15) * 17; } }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 24, 0, GL_RGBA, GL_UNSIGNED_BYTE, l.data()); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenBuffers(1, &ubo); glBindBufferBase(GL_UNIFORM_BUFFER, 1, ubo);
    int n = 0, bad = 0, fail = 0; double worst = 0; long all = 0, over = 0, cut = 0, kept = 0;
    std::vector<std::string> names; for (auto &e : std::filesystem::directory_iterator(av[1])) if (e.path().extension() == ".glsl") names.push_back(e.path().filename().string()); std::sort(names.begin(), names.end());
    for (auto &nm : names) {
        std::string a = rd(av[1] + ("/" + nm)), b = shader_text::lean_fs(a), err; GLuint pa = prog(a, err), pb = prog(b, err); if (!pa || !pb) { printf("%s: %s\n", nm.c_str(), err.c_str()); if (++fail > 4) return 1; continue; }
        double mx = 0; long ov = 0, ct = 0;
        for (int pass = 0; pass < 4; ++pass) {
            rs = pass * 977 + 5; float u[304 / 4 + 8 * 28]; for (float &x : u) x = int(rnd() * 255.99f) / 255.0f;
            u[0] = -1; u[1] = 0; u[2] = pass == 0 ? 0 : float(int(rnd() * 200)); u[3] = 1; int sc[4] = {0, 0, 4096, 4096}; memcpy(u + 4, sc, 16);
            for (int i = 0; i < 8; ++i) { float *L = u + 76 + i * 28; for (int k = 16; k < 24; ++k) L[k] = rnd() * 2 - 1; L[24] = rnd() * .2f; L[25] = rnd() * .3f; char k1[60]; snprintf(k1, 60, "uLights[%d].pos.xyz;", i); char k2[60]; snprintf(k2, 60, "uLights[%d].att", i);
                for (float *v : {L + 16, L + 20}) if (v == L + 20 || (a.find(k1) != a.npos && a.find(k2) == a.npos)) { float q = 1 / sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); v[0] *= q; v[1] *= q; v[2] *= q; } else for (int k = 0; k < 3; ++k) v[k] *= 6; }
            glBufferData(GL_UNIFORM_BUFFER, sizeof u, u, GL_STREAM_DRAW); static std::vector<float> pic[2]; int w = 0;
            for (GLuint p : {pa, pb}) { pic[w].resize(W * H * 4); glUseProgram(p); glUniform1ui(glGetUniformLocation(p, "seed"), pass * 31 + 7); glClearColor(-9, -9, -9, -9); glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_TRIANGLES, 0, 32 * 32 * 6); glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, pic[w++].data()); }
            for (int i = 0; i < W * H; ++i) { float *x = &pic[0][i * 4], *y = &pic[1][i * 4]; bool dx = x[0] == -9, dy = y[0] == -9; ++all; if (dx != dy) { ++ct; continue; } if (dx) continue; ++kept; float m = 0; for (int k = 0; k < 4; ++k) { float e = fabsf(x[k] - y[k]); if (!(e <= 9)) e = 9; m = std::max(m, e); } mx = std::max(mx, double(m)); if (m > 1.01f / 255) ++ov; } }
        glDeleteProgram(pa); glDeleteProgram(pb); ++n; over += ov; cut += ct; worst = std::max(worst, mx);
        if (ov > 26 || ct > 26) { ++bad; printf("%s: max %.4f, more than 1/255: %ld, cut differently: %ld\n", nm.c_str(), mx, ov, ct); } }
    printf("%d pairs, %d not alike; pixels %ld (drawn %ld), more than 1/255 apart %ld (%.5f%%), cut differently %ld, worst %.4f; GL error %x\n", n, bad, all, kept, over, over * 100.0 / all, cut, worst, glGetError()); return bad || fail; }
