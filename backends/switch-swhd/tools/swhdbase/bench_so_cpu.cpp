// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER. Host microbench + differential of the CPU stream-out engines (yexp_so_cpu.h):
// runs each Latte vertex program given on the command line (raw little-endian program words, e.g. dumped from a
// shader cache: those files are game data and stay local, never in this repository) with synthetic inputs through
// kReference and kFast (and kFast with the compiled-ahead kernel when the build links a generated table: bench_so_cpu.sh
// AOT_SRC=...), checks the output bytes are identical, and prints ns per vertex for each.
// Build + run: tools/swhdbase/bench_so_cpu.sh PROGRAM.bin...
#include "yexp_so_cpu.h"
#include "yexp_so_split.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace yexp_so;
static std::vector<uint8_t> g_mem(64u << 20);
static Splitter g_split;  // (render thread + one helper)
static bool readable(uint32_t a, uint32_t n) { return a >= 0x100 && uint64_t(a) + n <= g_mem.size(); }

int main(int argc, char** argv) {
    const uint32_t V = getenv("BENCH_VERTS") ? uint32_t(atoi(getenv("BENCH_VERTS"))) : 323;  // 12,282 verts / 38 draws
    const int reps = getenv("BENCH_REPS") ? atoi(getenv("BENCH_REPS")) : 200;
    const uint32_t slots = 16, strideW = 16;
    std::mt19937 rng(1234);
    std::uniform_real_distribution<float> fd(-4.0f, 4.0f);
    std::uniform_int_distribution<int> small(0, 40);
    for (uint32_t i = 0; i < V * slots * 4 + 16; i++) {  // attributes at 0x10000
        float v = fd(rng);
        uint32_t b;
        memcpy(&b, &v, 4);
        if (i % 5 == 1) b = uint32_t(small(rng));
        if (i % 97 == 3) b = 0x7FC00000u;
        memcpy(g_mem.data() + 0x10000 + i * 4, &b, 4);
    }
    for (uint32_t w = 0; w < 16 * 0x2000; w++) {  // 16 uniform blocks at 0x200000
        float v = fd(rng);
        uint32_t b;
        memcpy(&b, &v, 4);
        if (w % 9 == 3) b = uint32_t(small(rng));
        memcpy(g_mem.data() + 0x200000 + w * 4, &b, 4);
    }
    std::vector<uint32_t> regs0(0x10000, 0);
    for (uint32_t s = 0; s < 32; s++) regs0[kRegVtxSemantic0 + s] = s < slots ? s : 0xFF;
    regs0[kRegVtxAttribBlock0] = 0x10000;
    regs0[kRegVtxAttribBlock0 + 1] = V * slots * 16 - 1;
    regs0[kRegVtxAttribBlock0 + 2] = (slots * 16) << 11;
    for (uint32_t b = 0; b < 16; b++) {
        regs0[kRegVtxUniformBlock0 + b * 7] = 0x200000 + b * 0x8000;
        regs0[kRegVtxUniformBlock0 + b * 7 + 1] = 1536 * 16 - 1;
    }
    for (uint32_t c = 0; c < 256 * 4; c++) regs0[kRegVsAluConst0 + c] = 0x3F800000u + c;
    regs0[kRegStrmoutEn] = 1;
    regs0[0xA2C8] = 0xF;
    for (uint32_t b = 0; b < 4; b++) {
        regs0[kRegStrmoutStride0 + 4 * b] = strideW;
        regs0[kRegStrmoutBase0 + 4 * b] = (0x2000000 + b * 0x400000) >> 8;
        regs0[kRegStrmoutSize0 + 4 * b] = V * strideW;
    }
    std::vector<Attr> attrs(slots);
    for (uint32_t s = 0; s < slots; s++) {
        attrs[s].buffer = 0; attrs[s].semantic = uint8_t(s); attrs[s].format = 0x23; attrs[s].nfa = 2;
        attrs[s].offset = s * 16;
        // (base/p7) BENCH_FMT=mixed: decoded formats too (8_8_8_8 normalized, 16_16_16_16_FLOAT), as fetch shaders use
        if (getenv("BENCH_FMT") && !strcmp(getenv("BENCH_FMT"), "mixed") && s % 2 == 1) { attrs[s].format = 0x1A; attrs[s].nfa = 0; }
        if (getenv("BENCH_FMT") && !strcmp(getenv("BENCH_FMT"), "mixed") && s % 4 == 2) { attrs[s].format = 0x20; attrs[s].nfa = 2; }
    }
    Memory mem{g_mem.data(), readable};
    Draw d;
    d.count = V;
    double tRef = 0, tFast = 0, tSplit = 0, tAot = 0, tWhole = 0;
    int aotProgs = 0, wholeProgs = 0;
    uint64_t verts = 0;
    int progs = 0, diffs = 0;
    for (int f = 1; f < argc; f++) {
        FILE* fp = fopen(argv[f], "rb");
        if (!fp) continue;
        std::vector<uint8_t> prog(65536);
        prog.resize(fread(prog.data(), 1, prog.size(), fp));
        fclose(fp);
        std::string why;
        auto k = compile(prog.data(), uint32_t(prog.size()), &why);
        if (!k) { printf("%s refused: %s\n", argv[f], why.c_str()); continue; }
        auto ka = compile(prog.data(), uint32_t(prog.size()), &why);
        const bool aot = attach_aot(*ka);
        aotProgs += aot;
        auto kw = compile(prog.data(), uint32_t(prog.size()), &why);  // (base/p7) the whole-program kernel
        const bool whole = attach_aot(*kw) && set_whole(*kw, true);
        wholeProgs += whole;
        progs++;
        std::vector<uint8_t> outs[5];
        double t[5] = {0, 0, 0, 0, 0};
        for (int e = 0; e < (whole ? 5 : aot ? 4 : 3); e++) {
            const Engine eng = e ? Engine::kFast : Engine::kReference;
            for (uint32_t b = 0; b < 4; b++) memset(g_mem.data() + 0x2000000 + b * 0x400000, 0xCD, V * strideW * 4);
            std::vector<uint32_t> regs = regs0;
            Result r;
            auto go = [&] { return e == 2 ? g_split.run(*k, regs.data(), attrs.data(), slots, mem, d, 64, &r, &why)
                                          : run(e == 4 ? *kw : e == 3 ? *ka : *k, regs.data(), attrs.data(), slots, mem, d, &r, &why, eng); };
            if (!go()) { printf("%s run failed\n", argv[f]); break; }
            outs[e].assign(g_mem.data() + 0x2000000, g_mem.data() + 0x2000000 + 4 * 0x400000);
            // (profiling one engine: BENCH_FAST_ONLY times the fast arms only, BENCH_ONLY=0..3 one arm)
            const bool skip = (e != 1 && e != 3 && e != 4 && getenv("BENCH_FAST_ONLY")) ||
                              (getenv("BENCH_ONLY") && e != atoi(getenv("BENCH_ONLY")));
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < (skip ? 1 : reps); i++) {
                for (uint32_t q = 0; q < 4; q++) regs[kRegStrmoutOffset0 + 4 * q] = 0;  // (only the offsets change)
                go();
            }
            t[e] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / (double(reps) * V);
        }
        const bool same = outs[0] == outs[1] && outs[0] == outs[2] && (!aot || outs[0] == outs[3]) && (!whole || outs[0] == outs[4]);
        diffs += !same;
        tRef += t[0];
        tFast += t[1];
        tSplit += t[2];
        tAot += t[3];
        tWhole += t[4];
        verts += V;
        printf("%-40s instr %4u  ref %7.1f ns/v  fast %6.1f ns/v  x%5.1f  split %6.1f ns/v  aot %6.1f ns/v (x%4.1f of fast)  "
               "whole %6.1f ns/v (x%4.1f of aot)  %s\n",
               argv[f], instruction_count(*k), t[0], t[1], t[0] / t[1], t[2], t[3], aot ? t[1] / t[3] : 0.0, t[4],
               whole ? t[3] / t[4] : 0.0, same ? "bit-identical" : "DIFFERENT");
    }
    if (progs)
        printf("programs %d, differing %d; mean ref %.1f ns/v, fast %.1f ns/v (x%.1f), fast+helper %.1f ns/v (x%.1f); per frame "
               "at 12,282 verts: ref %.2f ms, fast %.2f ms, fast+helper %.2f ms (this host)\n",
               progs, diffs, tRef / progs, tFast / progs, tRef / tFast, tSplit / progs, tRef / tSplit,
               tRef / progs * 12282 / 1e6, tFast / progs * 12282 / 1e6, tSplit / progs * 12282 / 1e6);
    if (aotProgs)
        printf("compiled-ahead: %d of %d programs; mean aot %.1f ns/v (x%.2f of fast, x%.1f of ref); per frame at 12,282 "
               "verts: aot %.2f ms (this host)\n", aotProgs, progs, tAot / aotProgs, (tFast / progs) / (tAot / aotProgs),
               (tRef / progs) / (tAot / aotProgs), tAot / aotProgs * 12282 / 1e6);
    if (wholeProgs)
        printf("whole-program: %d of %d programs; mean whole %.1f ns/v (x%.2f of aot, x%.2f of fast); per frame at 12,282 "
               "verts: whole %.2f ms (this host)\n", wholeProgs, progs, tWhole / wholeProgs, (tAot / aotProgs) / (tWhole / wholeProgs),
               (tFast / progs) / (tWhole / wholeProgs), tWhole / wholeProgs * 12282 / 1e6);
    return diffs ? 1 : 0;
}
