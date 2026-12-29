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
// YEXP_SO_REUSE (default 0): 1 = a draw whose inputs and output bytes are exactly those of its last run is skipped
// (yexp_so_reuse.h; counters so_cpu_reuse_hits / _verts / _miss / _cold / _unfit); 2 = a hit is run anyway and its
// output compared with the kept bytes (so_cpu_reuse_vdiff). YEXP_SO_REUSE_MB: bytes kept (default 16).
#include "yexp_so_cpu.h"
#include "yexp_so_reuse.h"
#include "yexp_so_split.h"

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
    g_yexp_so_cpu_fused_miss{0}, g_yexp_so_cpu_fused_none{0}, g_yexp_so_cpu_memo_stale{0};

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

void place_helper() {
    host::set_thread_name("SO helper");
#ifdef __SWITCH__
    const int core = std::clamp(env_int("YEXP_SO_HELPER_CORE", 0), 0, 2);
    svcSetThreadCoreMask(threadGetCurHandle(), core, 1u << core);
    svcSetThreadPriority(threadGetCurHandle(), 0x2C);  // (the render thread's: it waits for this one)
#endif
}

// the helper (created at the first large draw); null: render thread only
yexp_so::Splitter* splitter() {
    static yexp_so::Splitter* s = [] () -> yexp_so::Splitter* {
        if (engine() != yexp_so::Engine::kFast || env_int("YEXP_SO_HELPER", 0) == 0) return nullptr;  // (off by default until a HW arm proves it)
        return new yexp_so::Splitter(place_helper);  // (lives for the process)
    }();
    return s;
}

struct Entry {
    yexp_so::KernelPtr kernel;  // null: refused (the reason was logged once)
    std::vector<yexp_so::Attr> attrs;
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

// (base/p7, YEXP_SO_WHOLE) the kernel key of a draw's programs without hashing them every draw (render thread only)
struct Memo {
    uint32_t vsAddr = 0, vsSize = 0, fsAddr = 0, fsSize = 0;
    uint32_t sem[32] = {};
    std::vector<uint8_t> vs, fs;  // copies of both programs: compared whole every draw (memcmp, not a byte-wise hash)
    uint64_t key = 0;
    bool used = false;
};
constexpr uint32_t kMemoSlots = 64;  // (direct-mapped by the program addresses)
Memo g_memo[kMemoSlots];

uint64_t full_key(uint32_t* regs, uint32_t vsAddr, uint32_t vsSize, uint32_t fsAddr, uint32_t fsSize) {
    uint64_t key = yexp_so::fnv(ppc_ptr(vsAddr), vsSize);
    key = yexp_so::fnv(ppc_ptr(fsAddr), fsSize, key);
    return yexp_so::fnv(regs + yexp_so::kRegVtxSemantic0, 32 * 4, key);
}
// (review: an edge compare missed a program rebuilt in place; a full copy compare is exact and still cheaper than FNV)
uint64_t memo_key(uint32_t* regs, uint32_t vsAddr, uint32_t vsSize, uint32_t fsAddr, uint32_t fsSize) {
    Memo& m = g_memo[((vsAddr >> 8) ^ (fsAddr >> 4) ^ vsSize) % kMemoSlots];
    const uint8_t* vs = ppc_ptr(vsAddr);
    const uint8_t* fs = ppc_ptr(fsAddr);
    if (m.used && m.vsAddr == vsAddr && m.vsSize == vsSize && m.fsAddr == fsAddr && m.fsSize == fsSize &&
        !memcmp(m.sem, regs + yexp_so::kRegVtxSemantic0, sizeof m.sem) && !memcmp(m.fs.data(), fs, fsSize) &&
        !memcmp(m.vs.data(), vs, vsSize))
        return m.key;
    const uint64_t key = full_key(regs, vsAddr, vsSize, fsAddr, fsSize);
    if (m.used && m.vsAddr == vsAddr && m.vsSize == vsSize && m.fsAddr == fsAddr && m.fsSize == fsSize && m.key != key)
        yexp_count(g_yexp_so_cpu_memo_stale);  // (the same addresses with other bytes: a program rebuilt in place)
    m.used = true;
    m.vsAddr = vsAddr;
    m.vsSize = vsSize;
    m.fsAddr = fsAddr;
    m.fsSize = fsSize;
    memcpy(m.sem, regs + yexp_so::kRegVtxSemantic0, sizeof m.sem);
    m.vs.assign(vs, vs + vsSize);
    m.fs.assign(fs, fs + fsSize);
    m.key = key;
    return key;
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
        if (!getenv("YEXP_SO_WHOLE")) return;  // (review: the default work line stays as before)
        yexp::register_counter("so_cpu_fused_draws", &g_yexp_so_cpu_fused_draws);
        yexp::register_counter("so_cpu_fused_miss", &g_yexp_so_cpu_fused_miss);
        yexp::register_counter("so_cpu_fused_none", &g_yexp_so_cpu_fused_none);
        yexp::register_counter("so_cpu_memo_stale", &g_yexp_so_cpu_memo_stale);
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
    yexp_count(g_yexp_so_cpu_ns,
               uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()));
    return true;
}
