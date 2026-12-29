// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
//
// The GX2 front end's side of the CPU stream-out (yexp_so_cpu.h): on the render thread, a draw with VGT_STRMOUT_EN
// set is run by the interpreter instead of being dropped, when YEXP_SO_CPU=1 (2: also log each new kernel and each
// refusal, first 64). Default off: the draw is skipped as before. The GPU draw itself is never run (the renderers
// have no stream-out; Yoshi's stream-out draws kill rasterization).
//
// Kernels are cached by the contents of the vertex program, the fetch shader and the semantic table (bounded: past
// kMaxKernels new programs are refused, so the old skip stays). The fetch shader is read with the same builders the
// deko3d renderer uses (gx2::build_fetch_shader for the HLE's compact form, Cemu's parser otherwise).
//
// Engines (yexp_so_cpu.h, YEXP_SO_FAST): the fast engine by default, 0 = the first interpreter, 2 / verify = both,
// compared (so_cpu_vdiff counts differing words; the reference's bytes are kept). YEXP_SO_HELPER (default 0; 1 with
// the fast engine): a helper thread on another core takes ranges of each large draw (yexp_so_split.h); 0 = render
// thread only. YEXP_SO_HELPER_CORE (default 0; the yexp build has cores 0-2: render 2, game main 1), YEXP_SO_GRAIN
// (vertices per range, default 128).
// YEXP_SO_AOT (default 0): 1 = a kernel the build carries compiled ahead (local/so_aot, yexp_so_cpu.h) runs that code
// for its ALU runs (counters so_cpu_aot_kernels / so_cpu_aot_miss per new kernel, so_cpu_aot_draws per draw); 2 = the
// same, and every draw is verified against the reference (as YEXP_SO_FAST=2: so_cpu_vdiff).
// (base/p7) YEXP_SO_WHOLE (default 0; needs YEXP_SO_AOT): 1 = a kernel whose table entry has a whole-program function
// (yexp_so_cpu.h WholeCtx) runs every draw that fits with it: inputs by the engine, then every fetch, ALU group and stream
// store of the program in one generated loop (counters so_cpu_fused_draws / so_cpu_fused_miss: a draw that did not fit,
// so_cpu_fused_none per new kernel without one); 2 = the same, and every draw verified against the reference
// (so_cpu_vdiff). With the word on, the kernel of a draw is found by its programs' addresses and sizes plus the semantic
// table (memo) instead of hashing both programs every draw: kept copies of both programs are compared whole (memcmp)
// every draw, so a program rebuilt in place is always seen (so_cpu_memo_stale counts such a changed
// one, which is then looked up as new).
// (base/p8) YEXP_SO_MEMO_INVAL=1 (default 0; with YEXP_SO_WHOLE): the memo above answers without comparing while no guest
// GX2Invalidate touched the programs' pages since the last compare, and compares every 256th use (yexp_so_memo.h);
// counters so_cpu_memo_cmp (compares), so_cpu_memo_noinval (a program changed with no invalidate announcing it: with
// YEXP_SO_WHOLE=2 every use compares, so a verify arm counts them all). Every guest invalidate reaches it on the render
// thread (gx2_core.cpp OP_INVALIDATE: yexp_so_cpu_invalidate).
// (base/p8) YEXP_SO_HELPER works with the whole-program kernels (run_part runs them, per-thread scratch); its core:
// YEXP_SO_HELPER_CORE 0..3 when the process may use core 3 (cores::allowed()), else 0..2; YEXP_SO_HELPER_SPIN_US
// (default 150, 0..2000): the helper polls for the next stream-out draw that long after each one before it parks.
// Counters (with the word): so_cpu_helper_jobs, so_cpu_helper_spin_hits, so_cpu_helper_wakes.
// (base/p8) The kernel table at the exit (yexp_so_cpu_report): per kernel draws, vertices, ns per vertex, the top 10.
// YEXP_SO_REUSE (default 0): 1 = a draw whose inputs and output bytes are exactly those of its last run is skipped
// (yexp_so_reuse.h; counters so_cpu_reuse_hits / _verts / _miss / _cold / _unfit); 2 = a hit is run anyway and its
// output compared with the kept bytes (so_cpu_reuse_vdiff). YEXP_SO_REUSE_MB: bytes kept (default 16).
#include "yexp_so_cpu.h"
#include "yexp_so_memo.h"
#include "yexp_so_reuse.h"
#include "yexp_so_split.h"
#include "yexp_stats.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "gfx/renderer.h"
#include "gx2/gx2.h"
#include "gx2/yexp_gx2_counts.h"
#include "platform/host.h"
#include "ppc.h"
#include "runtime.h"
#ifdef __SWITCH__
#include "platform/cores_switch.h"
#endif

static_assert(yexp_so::kRegStrmoutEn == mmVGT_STRMOUT_EN, "register numbers");
static_assert(yexp_so::kRegStrmoutSize0 == mmVGT_STRMOUT_BUFFER_SIZE_0, "register numbers");
static_assert(yexp_so::kRegStrmoutStride0 == mmVGT_STRMOUT_VTX_STRIDE_0, "register numbers");
static_assert(yexp_so::kRegStrmoutBase0 == mmVGT_STRMOUT_BUFFER_BASE_0, "register numbers");
static_assert(yexp_so::kRegStrmoutOffset0 == mmVGT_STRMOUT_BUFFER_OFFSET_0, "register numbers");
static_assert(yexp_so::kRegVtxSemantic0 == mmSQ_VTX_SEMANTIC_0, "register numbers");
static_assert(yexp_so::kRegVtxUniformBlock0 == mmSQ_VTX_UNIFORM_BLOCK_START, "register numbers");
static_assert(yexp_so::kRegVtxAttribBlock0 == mmSQ_VTX_ATTRIBUTE_BLOCK_START, "register numbers");

std::atomic<uint64_t> g_yexp_so_cpu_draws{0}, g_yexp_so_cpu_refused{0}, g_yexp_so_cpu_vertices{0},
    g_yexp_so_cpu_bytes{0}, g_yexp_so_cpu_kernels{0}, g_yexp_so_cpu_oob{0}, g_yexp_so_cpu_ns{0}, g_yexp_so_cpu_vdiff{0},
    g_yexp_so_cpu_helper_verts{0}, g_yexp_so_cpu_unsplit{0}, g_yexp_so_cpu_aot_kernels{0}, g_yexp_so_cpu_aot_miss{0},
    g_yexp_so_cpu_aot_draws{0}, g_yexp_so_cpu_reuse_hits{0}, g_yexp_so_cpu_reuse_verts{0}, g_yexp_so_cpu_reuse_miss{0},
    g_yexp_so_cpu_reuse_cold{0}, g_yexp_so_cpu_reuse_unfit{0}, g_yexp_so_cpu_reuse_vdiff{0}, g_yexp_so_cpu_fused_draws{0},
    g_yexp_so_cpu_fused_miss{0}, g_yexp_so_cpu_fused_none{0}, g_yexp_so_cpu_memo_stale{0}, g_yexp_so_cpu_memo_cmp{0},
    g_yexp_so_cpu_memo_noinval{0}, g_yexp_so_cpu_helper_jobs{0}, g_yexp_so_cpu_helper_spin_hits{0}, g_yexp_so_cpu_helper_wakes{0};

namespace yexp {
void register_counter(const char* name, const void* counter) __attribute__((weak));
}

namespace {
constexpr size_t kMaxKernels = 256;

int mode() {
    static const int m = yexp_so::parse_mode(getenv("YEXP_SO_CPU"));
    return m;
}

int reuse_mode() {
    static const int m = [] {
        const char* v = getenv("YEXP_SO_REUSE");
        return !v || !*v || *v == '0' ? 0 : *v == '2' ? 2 : 1;
    }();
    return m;
}

yexp_so::ReuseCache* reuse_cache() {  // (render thread only)
    static yexp_so::ReuseCache* c = [] () -> yexp_so::ReuseCache* {
        if (!reuse_mode()) return nullptr;
        const char* v = getenv("YEXP_SO_REUSE_MB");
        const int mb = std::clamp(v && *v ? atoi(v) : 16, 1, 256);
        return new yexp_so::ReuseCache(size_t(mb) << 20);  // (lives for the process)
    }();
    return c;
}

int aot_mode() {
    static const int m = [] {
        const int v = yexp_so::parse_aot(getenv("YEXP_SO_AOT"));
        if (v) {  // (yoshi-exp) the build's table size: 0 = the empty stub (package 4 ran AOT=1 with no kernels)
            size_t n = 0;
            yexp_so::aot_table(&n);
            LOG("[yexp-so] YEXP_SO_AOT=%d: %zu compiled-ahead kernels in this build%s", v, n, n ? "" : " (EMPTY TABLE: AOT cannot engage)");
        }
        return v;
    }();
    return m;
}

// (base/p7) YEXP_SO_WHOLE: 0 without YEXP_SO_AOT (the whole-program functions are in the compiled-ahead table)
int whole_mode() {
    static const int m = [] {
        const int v = yexp_so::parse_whole(getenv("YEXP_SO_WHOLE"));
        if (v && !aot_mode()) {
            LOG("[yexp-so] YEXP_SO_WHOLE=%d ignored: needs YEXP_SO_AOT", v);
            return 0;
        }
        if (v) LOG("[yexp-so] YEXP_SO_WHOLE=%d: whole-program kernels%s", v, v == 2 ? ", every draw verified" : "");
        return v;
    }();
    return m;
}

yexp_so::Engine engine() {
    static const yexp_so::Engine e = aot_mode() == 2 || whole_mode() == 2 ? yexp_so::Engine::kVerify
                                                                           : yexp_so::parse_engine(getenv("YEXP_SO_FAST"));
    return e;
}

int env_int(const char* name, int def) {
    const char* v = getenv(name);
    return v && *v ? atoi(v) : def;
}

// (base/p8) the helper's core: 0..3 when the process may use core 3, else 0..2 (the yexp build's cores: render 2, main 1)
int helper_core() {
#ifdef __SWITCH__
    const bool c3 = cores::allowed();
#else
    const bool c3 = false;
#endif
    return std::clamp(env_int("YEXP_SO_HELPER_CORE", 0), 0, c3 ? 3 : 2);
}
void place_helper() {
    host::set_thread_name("SO helper");
    YEXP_MARK_THREAD(yexp::kRoleNone, "so helper");  // (base/p8) the stats' host line
#ifdef __SWITCH__
    const int core = helper_core();
    svcSetThreadCoreMask(threadGetCurHandle(), core, 1u << core);
    svcSetThreadPriority(threadGetCurHandle(), 0x2C);  // (the render thread's: it waits for this one)
#endif
}

// the helper (created at the first large draw); null: render thread only
yexp_so::Splitter* splitter() {
    static yexp_so::Splitter* s = [] () -> yexp_so::Splitter* {
        if (engine() != yexp_so::Engine::kFast || env_int("YEXP_SO_HELPER", 0) == 0) return nullptr;  // (off by default until a HW arm proves it)
        const uint64_t spinUs = uint64_t(std::clamp(env_int("YEXP_SO_HELPER_SPIN_US", 150), 0, 2000));
        LOG("[yexp-so] YEXP_SO_HELPER=1: helper thread on core %d, spin %llu us between draws, %s kernels", helper_core(),
            (unsigned long long)spinUs, whole_mode() ? "whole-program" : aot_mode() ? "compiled-ahead" : "engine");
        return new yexp_so::Splitter(place_helper, spinUs * 1000);  // (lives for the process)
    }();
    return s;
}

// (base/p8) YEXP_SO_MEMO_INVAL: 0 off (the p7 rule: compare every draw), 1 on (only with YEXP_SO_WHOLE)
bool memo_inval() {
    static const bool on = [] {
        const char* e = getenv("YEXP_SO_MEMO_INVAL");
        const bool v = e && *e && *e != '0';
        if (v) LOG("[yexp-so] YEXP_SO_MEMO_INVAL=1: kernel memo valid until an invalidate touches the programs%s",
                   whole_mode() ? "" : " (inactive: needs YEXP_SO_WHOLE)");
        return v;
    }();
    return on;
}
idxkeep::PageSeq g_progPages;          // (base/p8) every guest invalidate's pages (render thread)
std::atomic<bool> g_progWipe{false};   // a state load (any thread)

// (base/p8) the kernel table at the exit: one row per kernel (index = creation order), written by the render thread
struct KStat {
    std::atomic<uint64_t> hash{0}, draws{0}, verts{0}, ns{0}, fused{0};
    uint32_t instr = 0;
    uint8_t aot = 0, whole = 0;
};
KStat g_kstat[256];
std::atomic<uint32_t> g_kstatN{0};
inline void kadd(std::atomic<uint64_t>& c, uint64_t v) { c.store(c.load(std::memory_order_relaxed) + v, std::memory_order_relaxed); }

struct Entry {
    yexp_so::KernelPtr kernel;  // null: refused (the reason was logged once)
    std::vector<yexp_so::Attr> attrs;
    int stat = -1;  // (base/p8) its g_kstat row
};
std::unordered_map<uint64_t, Entry> g_kernels;  // render thread only

// guest memory that is backed on every platform (the Switch maps only these ranges: platform/core_switch.cpp)
bool readable(uint32_t a, uint32_t n) {
    const uint64_t e = uint64_t(a) + n;
    if (a >= 0x10000 && e <= 0x05100000) return true;
    if (a >= mem::kMem2Start && e <= mem::kMem2End) return true;
    if (a >= mem::kMem1 && e <= uint64_t(mem::kMem1) + mem::kMem1Size) return true;
    return false;
}

void note(const char* what, uint64_t key, const std::string& why) {
    static std::atomic<unsigned> said{0};
    if (mode() >= 2 && said.fetch_add(1) < 64)
        fprintf(stderr, "[yexp-so] %s %016llx%s%s\n", what, (unsigned long long)key, why.empty() ? "" : ": ",
                why.c_str());
}

// (base/p7, YEXP_SO_WHOLE) the kernel key of a draw's programs without hashing them every draw (render thread only):
// yexp_so_memo.h (base/p8: the p7 compare-every-draw rule, or by invalidate with YEXP_SO_MEMO_INVAL)
yexp_so::ProgMemo g_memo;
yexp_so::ProgMemo::Counts g_memoSeen;  // (what the counters have been given)

uint64_t full_key(uint32_t* regs, uint32_t vsAddr, uint32_t vsSize, uint32_t fsAddr, uint32_t fsSize) {
    uint64_t key = yexp_so::fnv(ppc_ptr(vsAddr), vsSize);
    key = yexp_so::fnv(ppc_ptr(fsAddr), fsSize, key);
    return yexp_so::fnv(regs + yexp_so::kRegVtxSemantic0, 32 * 4, key);
}
uint64_t memo_key(uint32_t* regs, uint32_t vsAddr, uint32_t vsSize, uint32_t fsAddr, uint32_t fsSize) {
    if (g_progWipe.exchange(false, std::memory_order_acquire)) g_progPages.wipe();
    const uint64_t k = g_memo.key(ppc_ptr(vsAddr), vsAddr, vsSize, ppc_ptr(fsAddr), fsAddr, fsSize,
                                  regs + yexp_so::kRegVtxSemantic0, g_progPages, memo_inval(), whole_mode() == 2,
                                  [&] { return full_key(regs, vsAddr, vsSize, fsAddr, fsSize); });
    const yexp_so::ProgMemo::Counts& n = g_memo.n;
    if (n.stale != g_memoSeen.stale) yexp_count(g_yexp_so_cpu_memo_stale, n.stale - g_memoSeen.stale);
    if (n.cmp != g_memoSeen.cmp) yexp_count(g_yexp_so_cpu_memo_cmp, n.cmp - g_memoSeen.cmp);
    if (n.noinval != g_memoSeen.noinval) {
        yexp_count(g_yexp_so_cpu_memo_noinval, n.noinval - g_memoSeen.noinval);
        static int said = 0;
        if (said++ < 8)
            LOG("[yexp-so] kernel memo: the programs at %08X (+%u) / %08X changed without an invalidate", vsAddr, vsSize, fsAddr);
    }
    g_memoSeen = n;
    return k;
}

bool fetch_attrs(uint32_t* regs, uint32_t fsAddr, uint32_t fsSize, bool compact, std::vector<yexp_so::Attr>& out,
                 std::string& why) {
    LatteFetchShader* fs = compact ? gx2::build_fetch_shader(fsAddr)
                                   : LatteShaderRecompiler_createFetchShader(
                                         yexp_so::fnv(ppc_ptr(fsAddr), fsSize), regs, reinterpret_cast<uint32_t*>(ppc_ptr(fsAddr)), fsSize);
    if (!fs) {
        why = "no fetch shader";
        return false;
    }
    for (const auto& g : fs->bufferGroups)
        for (int i = 0; i < g.attribCount; i++) {
            const LatteParsedFetchShaderAttribute& a = g.attrib[i];
            yexp_so::Attr x;
            x.buffer = a.attributeBufferIndex;
            x.semantic = a.semanticId;
            x.format = uint8_t(a.format);
            x.nfa = a.nfa;
            x.isSigned = a.isSigned;
            x.endian = uint8_t(a.endianSwap);
            for (int c = 0; c < 4; c++) x.ds[c] = a.ds[c];
            x.perInstance = a.fetchType == LatteConst::VertexFetchType2::INSTANCE_DATA;
            x.divisor = uint32_t(std::max<sint32>(a.aluDivisor, 1));
            x.offset = a.offset;
            out.push_back(x);
        }
    // (the parsed fetch shader is kept: the builders allocate it with its attribute arrays, and a cached kernel
    // holds only the copy above; at most kMaxKernels of them)
    return true;
}

struct Register {
    Register() {
        if (!yexp::register_counter) return;
        yexp::register_counter("so_cpu_draws", &g_yexp_so_cpu_draws);
        yexp::register_counter("so_cpu_refused", &g_yexp_so_cpu_refused);
        yexp::register_counter("so_cpu_verts", &g_yexp_so_cpu_vertices);
        yexp::register_counter("so_cpu_ns", &g_yexp_so_cpu_ns);
        yexp::register_counter("so_cpu_vdiff", &g_yexp_so_cpu_vdiff);
        yexp::register_counter("so_cpu_helper_verts", &g_yexp_so_cpu_helper_verts);
        yexp::register_counter("so_cpu_unsplit", &g_yexp_so_cpu_unsplit);
        yexp::register_counter("so_cpu_aot_kernels", &g_yexp_so_cpu_aot_kernels);
        yexp::register_counter("so_cpu_aot_miss", &g_yexp_so_cpu_aot_miss);
        yexp::register_counter("so_cpu_aot_draws", &g_yexp_so_cpu_aot_draws);
        yexp::register_counter("so_cpu_reuse_hits", &g_yexp_so_cpu_reuse_hits);
        yexp::register_counter("so_cpu_reuse_verts", &g_yexp_so_cpu_reuse_verts);
        yexp::register_counter("so_cpu_reuse_miss", &g_yexp_so_cpu_reuse_miss);
        yexp::register_counter("so_cpu_reuse_cold", &g_yexp_so_cpu_reuse_cold);
        yexp::register_counter("so_cpu_reuse_unfit", &g_yexp_so_cpu_reuse_unfit);
        yexp::register_counter("so_cpu_reuse_vdiff", &g_yexp_so_cpu_reuse_vdiff);
        if (env_int("YEXP_SO_HELPER", 0)) {  // (base/p8)
            yexp::register_counter("so_cpu_helper_jobs", &g_yexp_so_cpu_helper_jobs);
            yexp::register_counter("so_cpu_helper_spin_hits", &g_yexp_so_cpu_helper_spin_hits);
            yexp::register_counter("so_cpu_helper_wakes", &g_yexp_so_cpu_helper_wakes);
        }
        if (!getenv("YEXP_SO_WHOLE")) return;  // (review: the default work line stays as before)
        yexp::register_counter("so_cpu_fused_draws", &g_yexp_so_cpu_fused_draws);
        yexp::register_counter("so_cpu_fused_miss", &g_yexp_so_cpu_fused_miss);
        yexp::register_counter("so_cpu_fused_none", &g_yexp_so_cpu_fused_none);
        yexp::register_counter("so_cpu_memo_stale", &g_yexp_so_cpu_memo_stale);
        yexp::register_counter("so_cpu_memo_cmp", &g_yexp_so_cpu_memo_cmp);  // (base/p8)
        yexp::register_counter("so_cpu_memo_noinval", &g_yexp_so_cpu_memo_noinval);
    }
} g_register;
}  // namespace

bool yexp_so_cpu_on() { return mode() != 0; }

// render thread, for a draw with VGT_STRMOUT_EN set (gx2_core.cpp yexp_skip_draw). True: the stream-out records were
// written (and the buffer offsets advanced); false: refused, nothing written (counted; the draw stays skipped).
bool yexp_so_cpu_draw(uint32_t* regs, uint32_t count, uint32_t instances, uint32_t baseVertex, bool indexed) {
    if (!mode()) return false;
    const auto t0 = std::chrono::steady_clock::now();
    auto refuse = [&](const char* what, uint64_t key, const std::string& why) {
        yexp_count(g_yexp_so_cpu_refused);
        note(what, key, why);
        return false;
    };
    if (indexed) return refuse("indexed stream-out draw", 0, "");
    const uint32_t vsAddr = regs[mmSQ_PGM_START_VS] << 8, vsSize = regs[mmSQ_PGM_START_VS + 1] << 3;
    if (!vsAddr || !vsSize || vsSize > 0x10000 || !readable(vsAddr, vsSize)) return refuse("no vertex program", 0, "");
    const uint32_t fsAddr = regs[mmSQ_PGM_START_FS] << 8;
    if (!fsAddr || !readable(fsAddr, 16)) return refuse("no fetch shader", 0, "");
    const bool compact = ld32(fsAddr) == 0x57574653;
    const uint32_t fsSize = compact ? 16 + std::min<uint32_t>(ld32(fsAddr + 4), 64) * 16 : regs[mmSQ_PGM_START_FS + 1] << 3;
    if (!fsSize || fsSize > 0x1000 || !readable(fsAddr, fsSize)) return refuse("no fetch shader", 0, "");
    const uint64_t key = whole_mode() ? memo_key(regs, vsAddr, vsSize, fsAddr, fsSize) : full_key(regs, vsAddr, vsSize, fsAddr, fsSize);
    auto it = g_kernels.find(key);
    if (it == g_kernels.end()) {
        if (g_kernels.size() >= kMaxKernels) return refuse("kernel cache full", key, "");
        Entry e;
        std::string why;
        e.kernel = yexp_so::compile(ppc_ptr(vsAddr), vsSize, &why);
        if (e.kernel && !fetch_attrs(regs, fsAddr, fsSize, compact, e.attrs, why)) e.kernel.reset();
        note(e.kernel ? "new kernel" : "refused kernel", key, why);
        if (e.kernel) yexp_count(g_yexp_so_cpu_kernels);
        if (e.kernel && aot_mode()) {
            const bool got = yexp_so::attach_aot(*e.kernel);
            yexp_count(got ? g_yexp_so_cpu_aot_kernels : g_yexp_so_cpu_aot_miss);
            note(got ? "compiled-ahead kernel" : "no compiled-ahead kernel", yexp_so::kernel_hash(*e.kernel), "");
            if (whole_mode() && !yexp_so::set_whole(*e.kernel, true)) {
                yexp_count(g_yexp_so_cpu_fused_none);
                note("no whole-program kernel", yexp_so::kernel_hash(*e.kernel), "");
            }
        }
        if (e.kernel) {  // (base/p8) its row of the exit table
            const uint32_t i = g_kstatN.load(std::memory_order_relaxed);
            if (i < std::size(g_kstat)) {
                KStat& ks = g_kstat[i];
                ks.hash.store(yexp_so::kernel_hash(*e.kernel), std::memory_order_relaxed);
                ks.instr = yexp_so::instruction_count(*e.kernel);
                ks.aot = yexp_so::has_aot(*e.kernel);
                ks.whole = whole_mode() && yexp_so::has_whole(*e.kernel);
                e.stat = int(i);
                g_kstatN.store(i + 1, std::memory_order_release);
            }
        }
        it = g_kernels.emplace(key, std::move(e)).first;
    }
    if (!it->second.kernel) return refuse("refused kernel (cached)", key, "");
    yexp_so::Memory mem{PPC_MEM_BASE, readable};
    yexp_so::Draw d;
    d.count = count;
    d.instances = std::max<uint32_t>(instances, 1);
    d.baseVertex = baseVertex;
    yexp_so::Result r;
    std::string why;
    const yexp_so::Kernel& kern = *it->second.kernel;
    const uint32_t nattr = uint32_t(it->second.attrs.size());
    bool ok;
    yexp_so::ReuseCache* rc = reuse_cache();
    uint32_t off0[4];
    for (int b = 0; b < 4; b++) off0[b] = regs[yexp_so::kRegStrmoutOffset0 + 4 * b];
    if (rc && aot_mode() != 2 && whole_mode() != 2) {  // (YEXP_SO_AOT=2 / YEXP_SO_WHOLE=2 verify every draw: none is skipped)
        const yexp_so::ReuseCache::Stats before = rc->stats();
        const bool hit = rc->lookup(key, kern, regs, it->second.attrs.data(), nattr, mem, d, &r);
        const yexp_so::ReuseCache::Stats& now = rc->stats();
        yexp_count(g_yexp_so_cpu_reuse_miss, now.misses - before.misses);
        yexp_count(g_yexp_so_cpu_reuse_cold, now.cold - before.cold);
        yexp_count(g_yexp_so_cpu_reuse_unfit, now.unfit - before.unfit);
        if (hit) {
            r.whole = 0;  // (no kernel ran: not a fused draw)
            yexp_count(g_yexp_so_cpu_reuse_hits);
            yexp_count(g_yexp_so_cpu_reuse_verts, r.vertices);
            if (reuse_mode() == 2) {  // run it anyway (offsets as before the hit) and compare with the kept bytes
                for (int b = 0; b < 4; b++) regs[yexp_so::kRegStrmoutOffset0 + 4 * b] = off0[b];
                yexp_so::Result rr;
                if (yexp_so::run(kern, regs, it->second.attrs.data(), nattr, mem, d, &rr, &why, engine())) {
                    uint64_t dd = rc->diff_last_hit(mem) + rr.verifyDiffs + (rr.oobFetches != r.oobFetches);
                    for (int b = 0; b < 4; b++) dd += rr.bytes[b] != r.bytes[b] || rr.addr[b] != r.addr[b];
                    yexp_count(g_yexp_so_cpu_reuse_vdiff, dd);
                }
                else
                    yexp_count(g_yexp_so_cpu_reuse_vdiff);
            }
            goto done;
        }
    }
    if (yexp_so::Splitter* sp = splitter()) {
        const uint64_t before = sp->helper_vertices(), unsplitBefore = sp->unsplit();
        static const uint32_t grain = uint32_t(std::max(env_int("YEXP_SO_GRAIN", 128), 32));
        ok = sp->run(kern, regs, it->second.attrs.data(), nattr, mem, d, grain, &r, &why);
        yexp_count(g_yexp_so_cpu_helper_verts, sp->helper_vertices() - before);
        if (sp->unsplit() != unsplitBefore) yexp_count(g_yexp_so_cpu_unsplit);
        // (base/p8) the helper's totals since the last report (review: a spin hit of a draw taken back can land after
        // run returns; it is counted at the next draw)
        static uint64_t seenJobs = 0, seenSpins = 0, seenWakes = 0;
        const uint64_t jobs = sp->helper_jobs(), spins = sp->spin_hits(), wakes = sp->wakes();
        yexp_count(g_yexp_so_cpu_helper_jobs, jobs - seenJobs);
        yexp_count(g_yexp_so_cpu_helper_spin_hits, spins - seenSpins);
        yexp_count(g_yexp_so_cpu_helper_wakes, wakes - seenWakes);
        seenJobs = jobs;
        seenSpins = spins;
        seenWakes = wakes;
    } else
        ok = yexp_so::run(kern, regs, it->second.attrs.data(), nattr, mem, d, &r, &why, engine());
    if (!ok) return refuse("run refused", key, why);
    if (rc && aot_mode() != 2 && whole_mode() != 2) {
        const uint64_t stored = rc->stats().unfit;
        rc->store(mem, r);
        yexp_count(g_yexp_so_cpu_reuse_unfit, rc->stats().unfit - stored);
    }
done:
    if (r.verifyDiffs) {
        yexp_count(g_yexp_so_cpu_vdiff, r.verifyDiffs);
        note("verify diff", key, std::to_string(r.verifyDiffs) + " words");
    }
    uint64_t bytes = 0;
    for (int b = 0; b < 4; b++)
        if (r.bytes[b]) {
            // the renderer memoizes vertex uploads by address within a frame: these bytes are new
            render::invalidate(0x1, r.addr[b], r.bytes[b]);
            bytes += r.bytes[b];
        }
    yexp_count(g_yexp_so_cpu_draws);
    if (yexp_so::has_aot(kern) && engine() != yexp_so::Engine::kReference) yexp_count(g_yexp_so_cpu_aot_draws);
    if (r.whole == 1) yexp_count(g_yexp_so_cpu_fused_draws);
    else if (r.whole == 2) yexp_count(g_yexp_so_cpu_fused_miss);
    yexp_count(g_yexp_so_cpu_vertices, r.vertices);
    yexp_count(g_yexp_so_cpu_bytes, bytes);
    if (r.oobFetches) yexp_count(g_yexp_so_cpu_oob, r.oobFetches);
    const uint64_t ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    yexp_count(g_yexp_so_cpu_ns, ns);
    if (const int si = it->second.stat; si >= 0) {  // (base/p8)
        KStat& ks = g_kstat[si];
        kadd(ks.draws, 1);
        kadd(ks.verts, r.vertices);
        kadd(ks.ns, ns);
        if (r.whole == 1) kadd(ks.fused, 1);
    }
    return true;
}

// (base/p8) every guest GX2Invalidate, on the render thread in command order (gx2_core.cpp OP_INVALIDATE): the pages the
// kernel memo watches (YEXP_SO_MEMO_INVAL; kept whenever YEXP_SO_WHOLE is on, so so_cpu_memo_noinval means the same in
// every mode)
void yexp_so_cpu_invalidate(uint32_t flags, uint32_t addr, uint32_t size) {
    (void)flags;
    if (whole_mode()) g_progPages.invalidate(addr, size);
}
// (base/p8) a save state was loaded (any thread): every page counts as changed at the next stream-out draw
void yexp_so_cpu_state_load() { g_progWipe.store(true, std::memory_order_release); }

// (base/p8) at the exit (yexp_exit_switch.cpp): the kernels by stream-out time, the top 10 (the render thread may still
// run: the rows are atomics, a row's draws / ns can be one draw apart)
void yexp_so_cpu_report() {
    const uint32_t n = std::min<uint32_t>(g_kstatN.load(std::memory_order_acquire), uint32_t(std::size(g_kstat)));
    if (!n) return;
    struct Row { uint32_t i; uint64_t draws, verts, ns, fused; };
    std::vector<Row> rows;
    uint64_t draws = 0, verts = 0, ns = 0;
    for (uint32_t i = 0; i < n; i++) {
        const KStat& k = g_kstat[i];
        Row r{i, k.draws.load(std::memory_order_relaxed), k.verts.load(std::memory_order_relaxed),
              k.ns.load(std::memory_order_relaxed), k.fused.load(std::memory_order_relaxed)};
        draws += r.draws;
        verts += r.verts;
        ns += r.ns;
        rows.push_back(r);
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.ns > b.ns; });
    LOG("[yexp-so] kernel table: %u kernels, %llu draws, %llu vertices, %.1f ms, %.0f ns/vertex (whole %d, helper %d, memo %s)",
        n, (unsigned long long)draws, (unsigned long long)verts, double(ns) / 1e6, verts ? double(ns) / double(verts) : 0.0,
        whole_mode(), env_int("YEXP_SO_HELPER", 0), memo_inval() ? "by invalidate" : "compare");
    for (size_t k = 0; k < rows.size() && k < 10; k++) {
        const Row& r = rows[k];
        const KStat& s = g_kstat[r.i];
        LOG("[yexp-so]   #%zu %016llx instr=%u aot=%d whole=%d draws=%llu fused=%llu verts=%llu ms=%.1f ns_v=%.0f verts_draw=%.0f share=%.1f%%",
            k + 1, (unsigned long long)s.hash.load(std::memory_order_relaxed), s.instr, int(s.aot), int(s.whole),
            (unsigned long long)r.draws, (unsigned long long)r.fused, (unsigned long long)r.verts, double(r.ns) / 1e6,
            r.verts ? double(r.ns) / double(r.verts) : 0.0, r.draws ? double(r.verts) / double(r.draws) : 0.0,
            ns ? 100.0 * double(r.ns) / double(ns) : 0.0);
    }
}
