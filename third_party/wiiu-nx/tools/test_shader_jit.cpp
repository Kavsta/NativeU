// Checks, on a PC, the native code shader_jit.h makes of the PICA's shader programs against the interpreter: random programs (every
// instruction, calls, ifs, loops, jumps ahead) on random registers, each run both ways on copies, and everything they leave compared, bit
// for bit. Build and run, on Linux with an AArch64 compiler and qemu: bash tools/test_shader_jit.sh
#define SHADER_JIT_TEST 1
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

#include "gpu/shader.cpp"

namespace gpu {
GpuState g;
bool g_stats, g_trace;
u64 hash_bytes(const u8 *, size_t) { return 0; }
}  // namespace gpu
void rt_log(const char *, ...) {}

using namespace gpu;

int main(int argc, char **argv) {
    const int programs = argc > 1 ? atoi(argv[1]) : 3000;
    std::mt19937 rng(argc > 2 ? atoi(argv[2]) : 1);
    auto r = [&](u32 n) { return (u32)(rng() % n); };
    static const u8 k_arith[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x12, 0x13, 0x18, 0x19, 0x1a, 0x1b, 0x2e, 0x2f};
    int made = 0, left = 0, bad = 0;
    u64 runs = 0;
    for (int n = 0; n < programs && bad < 10; n++) {
        const u32 size = 12 + r(60);
        std::vector<u32> code(size), swz(128);
        for (u32 &x : swz) x = rng() & 0x7fffffff;
        for (u32 pc = 0; pc < size; pc++) {
            const u32 k = r(100), ahead = std::min(size - 1, pc + 1 + r(8)), regs = (u32)rng() & 0x03ffffff;
            const u32 some = r(4), b = r(16);
            u32 x;
            if (k < 55) x = (u32)k_arith[r(sizeof k_arith)] << 26 | regs;
            else if (k < 70) x = (0x30u + r(16)) << 26 | regs;
            else if (k < 74) x = 0x2au << 26;
            else if (k < 78) x = 0x2bu << 26 | (regs & (r(8) ? 0x02c00000u : 0x03c00000u));
            else if (k < 82) x = (r(2) ? 0x2cu : 0x2du) << 26 | (b << 22) | ahead << 10 | some;
            else if (k < 88) x = (r(2) ? 0x27u : 0x28u) << 26 | (b << 22) | ahead << 10 | some;
            else if (k < 92) x = (0x24u + r(3)) << 26 | (b << 22) | ahead << 10 | some;
            else if (k < 96) x = 0x29u << 26 | (r(4) << 22) | ahead << 10;
            else if (k < 98) x = (r(2) ? 0x20u : 0x23u) << 26 | (b << 22);
            else x = (r(3) ? 0x21u : 0x22u) << 26;
            code[pc] = x;
        }
        if (n % 4 == 0) {  // as geometry shaders are: temporaries from uniforms, then outputs and an EMIT for each vertex; now and then
            u32 pc = 0;    // one of them left out, or an IF around some
            for (u32 d = 0; d < 8; d++) swz[d] |= 15;
            auto put = [&](u32 x) { if (pc < size - 1) code[pc++] = x; };
            auto move = [&](u32 to, u32 from) { put((r(3) ? 0x13u : 0x00u) << 26 | to << 21 | from << 12 | (r(5) ? 16 + r(3) : r(3)) << 7 | r(8)); };
            for (u32 t = 0; t < 3; t++)
                if (r(12)) move(16 + t, 32 + r(96));
            for (u32 v = 0; v < 3; v++) {
                if (r(5) == 0 && pc + 3 < size) put(0x27u << 26 | r(16) << 22 | (pc + 2) << 10 | 0);
                for (u32 o = 0; o < 3; o++)
                    if (r(12)) move(o, r(3) ? 16 + r(3) : 32 + r(96));
                if (r(20)) put(0x2bu << 26 | (r(16) ? v : r(3)) << 24 | (v == 2) << 23 | r(2) << 22);
                put(0x2au << 26);
            }
            put(0x22u << 26);
        }
        code[size - 1] = 0x22u << 26;
        ShaderProgram *p = shader_decode(code.data(), size, swz.data());
        JitProg j;
        JitCompiler c{p, j};
        if (!jit_memory()) return printf("no memory for code\n"), 1;
        if (!c.compile(0)) {
            left++;
            shader_free(p);
            continue;
        }
        j.fn = (JitFn)(uintptr_t)jit_put(c.code);
        made++;
        for (int t = 0; t < 40; t++, runs++) {
            static ShaderUnit u;
            static Emitter e;
            memset(&u, 0, sizeof u), memset(&e, 0, sizeof e);
            for (V4 &v : u.r)
                for (float &f : v.v) {
                    const u32 k = r(20);
                    f = k == 0 ? 0.0f : k == 1 ? INFINITY : k == 2 ? -INFINITY : k == 3 ? NAN : k == 4 ? -0.0f : k == 5 ? 3e38f : k < 10 ? (float)((int)r(9) - 4) : ((int)r(20000) - 10000) * 0.0137f;
                }
            u.r[REG_ONE] = V4{{1, 1, 1, 1}};
            for (s32 &a : u.addr) a = (int)r(40) - 8;
            u.cond[0] = r(2), u.cond[1] = r(2), u.out_bank = r(2) * 16;
            e.output_mask = rng() & 0xffff, e.vertex_id = r(4), e.prim_emit = r(2);
            if (r(8)) u.emitter = &e;
            bool b[16];
            for (bool &x : b) x = r(2);
            u8 i[4][4];
            for (auto &q : i) q[0] = r(5), q[1] = r(8), q[2] = r(4), q[3] = 0;
            if (!jit_same(p, j.fn, u, b, i, 0)) {
                printf("program %d (%u words), run %d: they differ\n", n, size, t);
                for (u32 q = 0; q < size && bad == 0; q++) printf("  %02x: %08x op %02x\n", q, code[q], code[q] >> 26);
                for (u32 q = 0; q < c.code.size() && bad == 0; q++) fprintf(stderr, ".inst 0x%08x\n", c.code[q]);
                bad++;
                break;
            }
        }
        shader_free(p);
    }
    printf("%d programs made native, %d left to the interpreter, %llu runs compared, %d differ\n", made, left,
           (unsigned long long)runs, bad);
    return bad ? 1 : 0;
}
