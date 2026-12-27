#include "nx/title_paths.h"
#include "nx/paths.h"
// nxm2: the SDL_GPU subset NativeU's renderer uses (wiiu_gpu.h), implemented on deko3d for Horizon.
// The runtime keeps its SDL_GPU seam unchanged; only this file knows deko3d. Structure of the deko3d calls
// after devkitPro's deko3d examples (Zlib licence). Functional first (M2):
//   - every SDL command buffer is its own DkCmdBuf; submit = submit + wait idle (fences are always signalled),
//     so transient memory (uniform rings, command memory) and deferred releases recycle after each submit;
//     nxspeed2 NWIIU_NX_ASYNC_SUBMIT=N: up to N submits in flight, a fence each; command buffers, deferred
//     releases and SDL fences follow the fences (nx/submit_ring.h), the CPU waits only for results it reads;
//   - full barriers around copy passes and at each render pass start (no hazard tracking yet);
//   - shaders: SDL_CreateGPUShader gets the SPIR-V the renderer built; the DKSH compiled offline from those
//     exact bytes (nx_dksh_build --spv) is loaded by the code's FNV-1a hash. A miss dumps the SPIR-V to
//     sdmc:/switch/<title>/logs/spv/ (game-derived, stays on the USER's machine) and fails the shader, as a missing
//     translation does on the Mac.
// Binding layout (SDL_GPU SPIR-V sets, dropped by dk_glsl): per stage, sampler binding N -> texture slot N,
// uniform buffer binding N -> UBO slot N; vertex attribute location N -> attribute N.
// Clip/depth: deko3d's default device (OriginUpperLeft, NDC +Y up, depth 0..1) is SDL_GPU's convention.
#include "runtime/feat_registry.h"
#include "runtime/nx_count.h"
#include "nx/selfbench_nx.h"
#include "nx/bc_mask.h"
#include "nx/depth_gather.h"
#include "nx/dk_map.h"
#include "nx/file_diag.h"
#include "nx/gpu_busy.h"
#include "nx/draw_vis.h"
#include "runtime/dynres.h"
#include "nx/gpu_pass.h"
#include "nx/uniform_hash_xx.h"
#include "runtime/render_diet.h"
#include "nx/hw_alpha.h"
#include "nx/nx_platform.h"
#include "nx/pass_reset.h"
#include "nx/pred_census.h"
#include "nx/sdl_nx.h"
#include "nx/draw_trial.h"
#include "nx/submit_ring.h"
#include "nx/tile_pick.h"
#include "nx/uniform_bind.h"
#include "runtime/dksh_info.h"
#include "runtime/nxpak.h"
#include "runtime/rsw_view.h"
#include "runtime/uniform_regspan.h"
#include "runtime/draw_direct.h"
#include "runtime/live_words.h"
#include "nx/shader_ovr.h"
#include "runtime/nx_alpha_fold.h"

#include <SDL3/SDL.h>
#include <deko3d.h>
#define NX_DK_COUNT_MACROS
#include "nx/dk_count.h"
#include "nx/bind_shadow.h"
#include "runtime/uniform_range.h"
#include "nx/uniform_hash.h"
#include "nx/uniform_zero_ring.h"
#include "nx/xfer_ranges.h"
#include "nx/state_shadow.h"
#include "nx/uniform_reuse.h"
#include <switch.h>
#include <sys/stat.h>
#include <dirent.h>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace nwii::nx;

namespace {

constexpr uint32_t align_up32(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }
constexpr uint64_t align_up64(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

std::recursive_mutex g_mutex;  // every entry point: shader workers create shaders/pipelines concurrently
#define NX_LOCK std::lock_guard<std::recursive_mutex> nx_lock_(g_mutex)

// nxdraw (all default off, proof first): NWIIU_NX_BIND_SHADOW=1 drops binds that repeat the value deko3d already holds
// (vertex/index buffers, texture handles, viewport, scissor, blend constants; reset at every pass begin);
// NWIIU_NX_UNIFORM_SKIP=1 drops a uniform push whose bytes equal the previous push of that (stage, slot) in the
// command buffer and zero-fills only to the next vec4; NWIIU_NX_NOLOCK=1 records draw-path calls without the global
// mutex (the command buffer is single-owner: the first draw-path thread owns it, a different thread falls back to the lock).
bool nx_env_on(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && v[0] == '1';
}
// nxlive49: BIND_SHADOW, UNIFORM_SKIP, UNIFORM_HASH, UNIFORM_SPARSE_NOHASH, STATE_REUSE, UNIFORM_REUSE, DD_SREF and
// STENCIL_RESET are LIVE words (runtime/live_words.h): read into LiveGpu at boot and again at a command-buffer acquire
// after a SET; each command buffer records with the copy it was acquired with (cb->lv).
const bool g_uniform_trim = nx_env_on("NWIIU_NX_UNIFORM_TRIM");
const bool g_nolock = nx_env_on("NWIIU_NX_NOLOCK");
// nxrender R2c (default off): NWIIU_NX_UNIFORM_HASH=1 = the UNIFORM_SKIP "same bytes as the last push" test by one
// 64-bit content hash per binding (nx/uniform_hash.h) instead of a byte compare with a shadow copy + a second copy
// into the shadow; NWIIU_NX_UNIFORM_CACHED=1 = uniform ring chunks in CPU-cached memory (writes at cache speed, not
// uncached stores), each chunk's written range cleaned to memory (dkMemBlockFlushCpuCache) before the submit.
// nxrdiet NWIIU_NX_RENDER_DIET "hash": XXH3 for the hashes above (nx/uniform_hash_xx.h).
const bool g_diet_hash = (nwii::runtime::renderdiet::parse(std::getenv("NWIIU_NX_RENDER_DIET")) &
                          nwii::runtime::renderdiet::kHash) != 0;
const bool g_uniform_cached = nx_env_on("NWIIU_NX_UNIFORM_CACHED");
// nxrcpu2 (default off): NWIIU_NX_UNIFORM_ZERO_RING=1 = uniform chunks kept zero outside what the CPU wrote since the
// command buffer's last acquire (nx/uniform_zero_ring.h): pushes skip the sparse hole and the zero padding, acquire
// re-zeroes the recorded ranges. Counters in the 'nxrcpu2: zring' log line (every 4096 acquires).
const bool g_zero_ring = nx_env_on("NWIIU_NX_UNIFORM_ZERO_RING");
struct ZringStats {
    std::atomic<uint64_t> acquires{0}, zeroed{0}, hole_skipped{0}, pad_skipped{0}, hole_written{0}, fresh_chunks{0};
};
ZringStats g_zring;
// nxL1A (default off): NWIIU_NX_UNIFORM_SPARSE_NOHASH=1 = a sparse push is never hashed (no UNIFORM_SKIP test for it,
// the binding's hash is forgotten so a later plain push cannot match it). Only pays when sparse skips are rare; the
// 'nxL1A: uni' line (every 1024 acquires) gives plain / sparse pushes and their skips either way.
// nxhwalpha: NWIIU_NX_HW_ALPHA=1|verify AND a pack with meta/alpha_hw (decided in SDL_CreateGPUDevice)
bool g_hw_alpha = false;
bool g_hw_alpha_verify = false;
struct UniPushStats {
    std::atomic<uint64_t> plain{0}, plain_skip{0}, sparse{0}, sparse_skip{0}, sparse_unhashed{0};
};
UniPushStats g_unipush;
// nxxfer (default off): NWIIU_NX_XFER_CACHED=1 = UPLOAD transfer buffers in CPU-cached memory (host_cached pool); every
// range a copy command reads is cleaned (dkMemBlockFlushCpuCache) once before the submit (nx/xfer_ranges.h).
// =2 also puts DOWNLOAD buffers in cached memory (flush = clean+invalidate after the fence wait, in Map).
// NWIIU_NX_XFER_BENCH=1 logs the MB/s of a 4 MiB memcpy into uncached vs cached memory at device creation.
const int g_xfer_mode = [] {
    const char* v = std::getenv("NWIIU_NX_XFER_CACHED");
    return v && v[0] == '2' ? 2 : (v && v[0] == '1' ? 1 : 0);
}();
const bool g_xfer_bench = nx_env_on("NWIIU_NX_XFER_BENCH");
// nxdrawfast (default off): NWIIU_NX_CMD_CACHED=1 = deko3d command memory in CPU-cached memory (host_cached pool), the
// command buffer's chunks cleaned to memory before the submit; NWIIU_NX_STATE_REUSE=1 = a pipeline bind emits only the
// state blocks that differ from the ones bound in this pass (nx/state_shadow.h); NWIIU_NX_UNIFORM_REUSE=1|verify = a
// plain uniform push equal (hash + length) to any earlier push of this command buffer binds that ring slot
// (nx/uniform_reuse.h). Counters: the 'nxdrawfast:' line (every 1024 acquires).
const bool g_cmd_cached = nx_env_on("NWIIU_NX_CMD_CACHED");
const nwii::runtime::drawdirect::Words g_dd = nwii::runtime::drawdirect::words();  // nxdrawdirect (reuse = boot only)
// nxlive49: the live draw-path words of one command buffer (see the note at BIND_SHADOW).
struct LiveGpu {
    bool bind_shadow{false}, uniform_skip{false}, uniform_hash{false}, sparse_nohash{false}, state_reuse{false};
    bool dd_sref{false}, stencil_reset{false};
    nwii::nx::ureuse::Mode ureuse{nwii::nx::ureuse::Mode::off};
};
LiveGpu live_gpu_read() {
    namespace lw = nwii::runtime::livew;
    const lw::Registry& r = lw::registry();
    LiveGpu v;
    v.bind_shadow = r.value("NWIIU_NX_BIND_SHADOW").c_str()[0] == '1';
    v.uniform_skip = r.value("NWIIU_NX_UNIFORM_SKIP").c_str()[0] == '1';
    v.uniform_hash = r.value("NWIIU_NX_UNIFORM_HASH").c_str()[0] == '1';
    v.sparse_nohash = r.value("NWIIU_NX_UNIFORM_SPARSE_NOHASH").c_str()[0] == '1';
    v.state_reuse = nwii::nx::stateshadow::parse(r.value("NWIIU_NX_STATE_REUSE").c_str());
    v.ureuse = nwii::nx::ureuse::parse(r.value("NWIIU_NX_UNIFORM_REUSE").c_str());
    v.stencil_reset = nwii::nx::passreset::parse(r.value("NWIIU_NX_STENCIL_RESET").c_str());
    const std::string sref = r.value("NWIIU_NX_DD_SREF");  // unset = the NWIIU_NX_DRAW_DIRECT umbrella decides
    v.dd_sref = nwii::runtime::drawdirect::parse(std::getenv("NWIIU_NX_DRAW_DIRECT"), nullptr,
                                                 sref.empty() ? nullptr : sref.c_str(), nullptr).sref;
    return v;
}
LiveGpu g_lv = live_gpu_read();  // under NX_LOCK after boot (acquire)
nwii::runtime::livew::Watch g_lv_watch;
struct DrawFastStats {
    std::atomic<uint64_t> state_skips{0}, state_binds{0}, reuse_hits{0}, reuse_miss{0}, reuse_checked{0},
        reuse_bad{0}, reuse_bytes_saved{0}, cmd_flush_bytes{0}, cmd_flushes{0};
};
DrawFastStats g_dfast;

void set_error(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void set_error(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    SDL_SetError("%s", buf);
}

// ---------------------------------------------------------------- memory pools
struct Block {
    DkMemBlock mem{};
    uint8_t* cpu{};
    DkGpuAddr gpu{};
    uint32_t size{};
    dkmap::RangeAllocator alloc;
    bool dedicated{};
};

struct Alloc {
    Block* block{};
    uint64_t offset{};
    uint64_t size{};
    explicit operator bool() const { return block != nullptr; }
    uint8_t* cpu() const { return block->cpu ? block->cpu + offset : nullptr; }
    DkGpuAddr gpu() const { return block->gpu + offset; }
};

class Pool {
public:
    Pool(const char* name, uint32_t flags, uint32_t arena, uint32_t tail = 0)
        : name_(name), flags_(flags), arena_(arena), tail_(tail) {}
    Alloc allocate(DkDevice dev, uint64_t bytes, uint64_t align) {
        if (align < 4) align = 4;
        if (bytes + align + tail_ > arena_ / 2) {
            auto b = make_block(dev, uint32_t(align_up64(bytes + align + tail_, DK_MEMBLOCK_ALIGNMENT)), true);
            if (!b) return {};
            const uint64_t off = b->alloc.allocate(bytes, align);
            Block* raw = b.get();
            blocks_.push_back(std::move(b));
            live_ += bytes;
            return {raw, off, bytes};
        }
        for (auto& b : blocks_) {
            if (b->dedicated) continue;
            const uint64_t off = b->alloc.allocate(bytes, align);
            if (off != UINT64_MAX) {
                live_ += bytes;
                return {b.get(), off, bytes};
            }
        }
        auto b = make_block(dev, arena_, false);
        if (!b) return {};
        const uint64_t off = b->alloc.allocate(bytes, align);
        Block* raw = b.get();
        blocks_.push_back(std::move(b));
        live_ += bytes;
        return {raw, off, bytes};
    }
    void release(const Alloc& a) {
        if (!a.block) return;
        live_ -= std::min<uint64_t>(live_, a.size);
        a.block->alloc.release(a.offset, a.size);
        // nxm4: an emptied arena goes back to the heap (blocks live in the libnx malloc heap) unless it is the
        // pool's only arena, so a level's textures do not leave reserved-but-empty arenas behind.
        bool destroy = a.block->dedicated;
        if (!destroy && a.block->alloc.used() == 0) {
            size_t shared = 0;
            for (auto& b : blocks_) shared += b->dedicated ? 0 : 1;
            destroy = shared > 1;
        }
        if (destroy) {
            for (auto it = blocks_.begin(); it != blocks_.end(); ++it) {
                if (it->get() == a.block) {
                    reserved_ -= (*it)->size;
                    dkMemBlockDestroy((*it)->mem);
                    blocks_.erase(it);
                    break;
                }
            }
        }
    }
    uint64_t reserved() const { return reserved_; }
    uint64_t live() const { return live_; }
    const char* name() const { return name_; }

private:
    std::unique_ptr<Block> make_block(DkDevice dev, uint32_t size, bool dedicated) {
        DkMemBlockMaker maker;
        dkMemBlockMakerDefaults(&maker, dev, size);
        maker.flags = flags_;
        DkMemBlock mem = dkMemBlockCreate(&maker);
        if (!mem) {
            nwii::nx::log("nxgpu: pool %s: dkMemBlockCreate %u bytes failed (reserved %llu MiB)", name_, size,
                          static_cast<unsigned long long>(reserved_ >> 20));
            return nullptr;
        }
        auto b = std::make_unique<Block>();
        b->mem = mem;
        b->cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(mem));
        b->gpu = dkMemBlockGetGpuAddr(mem);
        b->size = size;
        b->alloc.reset(size - tail_);
        b->dedicated = dedicated;
        reserved_ += size;
        return b;
    }
    const char* name_;
    uint32_t flags_;
    uint32_t arena_;
    uint32_t tail_;
    std::vector<std::unique_ptr<Block>> blocks_;
    uint64_t reserved_{0};
    uint64_t live_{0};
};

class IndexPool {
public:
    explicit IndexPool(uint32_t n) : cap_(n) {}
    int acquire() {
        if (!free_.empty()) {
            const int i = free_.back();
            free_.pop_back();
            return i;
        }
        return next_ < cap_ ? int(next_++) : -1;
    }
    void release(int i) {
        if (i >= 0) free_.push_back(i);
    }
    uint32_t capacity() const { return cap_; }

private:
    uint32_t cap_;
    uint32_t next_{0};
    std::vector<int> free_;
};

constexpr uint32_t kImageDescriptors = 16384;
constexpr uint32_t kSamplerDescriptors = 2048;
constexpr uint32_t kUniformChunk = 1u << 20;
constexpr uint32_t kCmdChunk = 256u << 10;
constexpr uint32_t kComputeRwBase = 8;  // SSBO slot of read-write set 1 binding 0 (dk_glsl: set*8+binding)

}  // namespace

// ---------------------------------------------------------------- SDL object definitions
// nxvis NWIIU_NX_DRAW_VIS=profile (nx/draw_vis.h): what one command buffer records for the draw census.
struct VisRec {
    Alloc mem;  // drawvis::kBlockBytes of reports
    nwii::nx::drawvis::RecordBlock block;
    nwii::nx::drawvis::State state;
    struct Pass {
        nwii::nx::drawvis::Pass pass;
        int base{-1};
        std::vector<int> index;  // record of pass.draws[i]
    };
    std::vector<Pass> passes;
    int cur{-1};
};

struct SDL_GPUDevice {
    DkDevice dev{};
    nwii::nx::hwalpha::Table alpha_table;     // nxhwalpha: meta/alpha_hw of the pack (NWIIU_NX_HW_ALPHA)
    nwii::nx::hwalpha::Counters alpha_total;  // nxhwalpha verify: summed at command buffer acquire
    nwii::nx::hwalpha::Counters alpha_logged;
    DkQueue queue{};
    Pool images{"image", DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image, 16u << 20};
    Pool buffers{"buffer", DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached, 4u << 20};
    Pool host{"host", DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached, 4u << 20};
    Pool host_cached{"hostc", DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached, 4u << 20};  // nxrender R2c
    Pool code{"code", DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code, 4u << 20,
              DK_SHADER_CODE_UNUSABLE_SIZE};
    Alloc image_desc, sampler_desc;
    IndexPool image_ids{kImageDescriptors}, sampler_ids{kSamplerDescriptors};
    // nxspeed2: submits in flight (fence per submit) + deferred releases, NWIIU_NX_ASYNC_SUBMIT (nx/submit_ring.h).
    // Depth 0 = legacy: every submit waits for the queue to go idle.
    nwii::nx::submit::Ring<SDL_GPUCommandBuffer*> ring;
    int open_cmdbufs{0};
    std::vector<SDL_GPUCommandBuffer*> idle_cmdbufs;
    std::vector<SDL_GPUCommandBuffer*> all_cmdbufs;               // nxmembudget census
    std::vector<SDL_GPUTransferBuffer*> live_transfers;           // nxmembudget census + spare trim
    std::unordered_map<uint64_t, SDL_GPUShader*> shaders;  // by code hash + stage
    std::string dksh_dir;
    uint32_t queue_scratch = 0;  // nxshpack: per-warp scratch of the graphics queue
    filediag::OpenStats dksh_opens;  // nxshade: loose DKSH open times (hardware FAT lookups)
    SDL_PropertiesID props{0};
    NxGpuStats stats{};
    std::unordered_set<uint64_t> missing_dumped;
    nwii::runtime::nxaf::Resolver af;  // nxalphafold: `.af` DKSH variants (missing = plain)
    // nxsync NWIIU_NX_GPU_BUSY=1 (diag): timestamp reports, 32 B per command buffer (begin top-of-pipe, end)
    Alloc busy_mem;
    uint32_t busy_slots{0}, busy_next{0};
    nwii::nx::gpubusy::Merge busy;
    // nxgpu NWIIU_NX_GPU_PASS=1 (diag): per-pass timestamp pairs (32 B per pass: begin, end), ring of slots
    Alloc pass_mem;
    uint32_t pass_slots{0}, pass_next{0};
    nwii::nx::gpupass::Agg pass_agg;
    uint64_t pass_overrun{0};
    std::unique_ptr<nwii::nx::drawvis::Census> vis;  // nxvis: null = word off
    uint64_t vis_frame{1};
    // nxpredgate NWIIU_NX_PRED_CENSUS=1 (counters only): uniform-only predicate values per draw (nx/pred_census.h)
    bool pred_on{false};
    nwii::nx::predcensus::Table pred_table;
    nwii::nx::predcensus::Census pred_census;
    std::mutex pred_mu;  // draws may come from more than one thread (NWIIU_NX_NOLOCK)
    // nxpredgate item 1 NWIIU_NX_PRED_VARIANTS=1: variant DKSH per (fragment shader, predicate vector)
    bool predv_on{false};
    nwii::nx::predcensus::VariantList pred_variants;
    uint32_t predv_lo{0}, predv_hi{0};  // uniform window (every table offset)
    std::atomic<uint64_t> predv_hit{0}, predv_miss{0}, predv_unknown{0}, predv_binds{0}, predv_loaded{0};
};

struct SDL_GPUTexture {
    SDL_GPUTextureCreateInfo info{};
    dkmap::FormatInfo fmt{};
    DkImageLayout layout{};
    DkImage image{};
    Alloc mem;
    int desc{-1};
    uint32_t dk_flags{0};
};

struct SDL_GPUSampler {
    int desc{-1};
    uint8_t aniso{0};  // nxscalectl: nwii::nx::gpupass::aniso_slot
};

struct SDL_GPUBuffer {
    Alloc mem;
    uint32_t size{};
};

struct SDL_GPUTransferBuffer {
    Alloc mem;
    uint32_t size{};
    bool cached{false};       // nxxfer: memory comes from host_cached (flush ranges before submit)
    bool download{false};
    bool referenced{false};   // named by a command buffer that is still open (not yet submitted)
    uint64_t last_serial{0};  // nxspeed2: newest submit that names it (async: may still be in flight)
    struct Spare {
        Alloc mem;
        uint64_t serial;
    };
    std::vector<Spare> spares;  // nxspeed2: earlier memories kept for cycling (submit_ring.h choose_spare)
};

struct SDL_GPUShader {
    DkShader shader{};
    Alloc code;
    SDL_GPUShaderStage stage{};
    uint64_t key{};
    int refs{1};
    uint64_t hash{};  // nxpredgate: fnv1a64 of the SPIR-V (the DKSH name)
    const std::vector<nwii::nx::predcensus::Pred>* preds{};  // nxpredgate: census table entry (word on only)
    const nwii::nx::hwalpha::Entry* alpha{};  // nxhwalpha: alpha block removed by the pack tool (fragment only)
    struct Variant {  // nxpredgate item 1: the same shader with its uniform predicates fixed to `vec`
        uint64_t vec{0};
        DkShader shader{};
        Alloc code;
    };
    std::vector<Variant> variants;
    struct Alt {  // nxlive49 SHADER override: lazily loaded replacement (state 0 untried, 1 ok, -1 failed)
        int state{0};
        uint32_t serial{0};
        DkShader shader{};
        Alloc code;
    };
    Alt alt_base, alt_plain, alt_inj;
};

struct SDL_GPUGraphicsPipeline {
    SDL_GPUShader* vs{};
    SDL_GPUShader* fs{};
    DkPrimitive prim{DkPrimitive_Triangles};
    DkRasterizerState raster{};
    DkColorState color{};
    DkColorWriteState color_write{};
    DkBlendState blend[DK_MAX_RENDER_TARGETS]{};
    uint32_t num_targets{0};
    DkDepthStencilState ds{};
    uint8_t stencil_compare_mask{0xFF}, stencil_write_mask{0xFF};
    bool depth_bias{false};
    float bias_constant{0}, bias_clamp{0}, bias_slope{0};
    std::vector<DkVtxAttribState> attribs;
    std::vector<DkVtxBufferState> buffers;
    bool vis_dead{false};  // nxvis: state alone cannot write a target
};

struct SDL_GPUComputePipeline {
    SDL_GPUShader* shader{};
};

struct SDL_GPUFence {
    uint64_t serial{0};  // nxspeed2: the submit it belongs to (signalled once the ring has completed it)
};

struct SDL_GPUCommandBuffer {
    SDL_GPUDevice* device{};
    DkCmdBuf cmd{};
    std::vector<Alloc> cmd_mem;
    size_t cmd_used{0};
    std::vector<Alloc> uniform_mem;
    std::vector<uint32_t> uniform_used;  // nxrender R2c: bytes written per chunk since acquire (cache clean range)
    size_t uniform_index{0};
    uint32_t uniform_cursor{0};
    nwii::nx::zring::Dirty uni_dirty;  // nxrcpu2 NWIIU_NX_UNIFORM_ZERO_RING: ranges written since acquire
    SDL_GPUGraphicsPipeline* pipeline{};
    bool in_pass{false};
    bool in_compute{false};  // nxpic: a compute pass is open (compute pushes bind at once)
    uint8_t stencil_ref{0};
    struct Ubo {
        bool set{false};
        DkGpuAddr addr{};
        uint32_t size{};
        const uint8_t* cpu{};  // nxpredgate: CPU view of the bound bytes (pushes only; nullptr for block ranges)
    } ubo[3][16];  // [vertex, fragment, compute][slot]; nxublock: graphics slots 1..15 = bound guest blocks
    std::vector<SDL_GPUTransferBuffer*> transfers;
    nwii::nx::xfer::RangeTracker xfer;  // nxxfer: cached transfer ranges to clean before submit
    uint32_t draws{0};
    nwii::nx::shadow::BindShadow shadow;     // nxdraw: per pass
    nwii::nx::shadow::ByteShadow uni_shadow; // nxdraw: per command buffer
    nwii::nx::uhash::HashShadow uni_hash;    // nxrender: per command buffer (sparse pushes; R2c all pushes)
    std::atomic<std::thread::id> owner{};    // nxdraw: draw-path thread (NWIIU_NX_NOLOCK)
    DkFence fence{};  // nxspeed2: signalled when this submit has executed (async submit)
    int busy_slot{-1};    // nxsync NWIIU_NX_GPU_BUSY: report slot (-1 = none)
    bool busy_armed{false};
    struct PassRec {  // nxgpu NWIIU_NX_GPU_PASS: one timestamped pass of this submit
        uint32_t slot{0};
        uint32_t draws0{0}, draws{0};
        nwii::nx::gpupass::Key key{};
    };
    std::vector<PassRec> pass_recs;
    int cur_pass{-1};  // index into pass_recs of the open pass (-1 = none / not timestamped)
    std::unique_ptr<VisRec> vis;  // nxvis: null = word off
    // nxhwalpha NWIIU_NX_HW_ALPHA: the bound fragment slot-0 uniform data (CPU view of what the GPU reads) and the
    // alpha state this command buffer has bound
    const uint8_t* fs0_cpu{nullptr};
    uint32_t fs0_size{0};
    nwii::nx::hwalpha::Tracker alpha_t;
    nwii::nx::hwalpha::Counters alpha_c;
    // nxpredgate item 1: bytes of the last fragment UBO 0 push in the predicate window, and the fragment shader
    // bound now (generic or a variant)
    nwii::nx::predcensus::Window fs0;
    const DkShader* bound_fs{nullptr};
    const DkShader* bound_vs{nullptr};             // nxdrawfast STATE_REUSE: vertex shader bound now
    nwii::nx::stateshadow::Shadow st_shadow;       // nxdrawfast NWIIU_NX_STATE_REUSE: per pass
    nwii::nx::ureuse::Table ureuse{g_dd.reuse};                // nxdrawfast NWIIU_NX_UNIFORM_REUSE: per command buffer recording
    LiveGpu lv{};  // nxlive49: live words as of this buffer's acquire
    // nxlive49 SHADER override / inject + DRAWS dump (null / false = none: one test per bind / draw)
    std::shared_ptr<const nwii::nx::shovr::Table> ovr;
    bool ovr_skip{false};
    const DkShader* fs_override{nullptr};
    uint8_t fsv{0};
    bool dump{false};
    nwii::nx::shovr::DrawRec dpass{};
};

// Passes are views of their command buffer.
static SDL_GPUCommandBuffer* cb_of(void* pass) { return static_cast<SDL_GPUCommandBuffer*>(pass); }

namespace {

SDL_GPUDevice* g_device = nullptr;

// nxdraw: lock for a draw-path entry (a call that only touches its own command buffer). With NWIIU_NX_NOLOCK=1 the
// owner thread of the command buffer records without the global mutex; any other thread takes it (and is counted).
// Everything shared (allocators, stats, pools) is taken under the lock by its own code path (cmd_add_mem, the
// uniform ring growth, pass begin/end, create/release).
struct DrawLock {
    std::unique_lock<std::recursive_mutex> l;
    explicit DrawLock(SDL_GPUCommandBuffer* cb) : l(g_mutex, std::defer_lock) {
        if (g_nolock && cb->owner.load(std::memory_order_relaxed) == std::this_thread::get_id()) {
            nwii::nx::dkcount::counters().nolock_entries.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (g_nolock) nwii::nx::dkcount::counters().nolock_fallbacks.fetch_add(1, std::memory_order_relaxed);
        l.lock();
    }
};

void cmd_add_mem(void* user, DkCmdBuf cmd, size_t min_size) {
    NX_LOCK;  // nxdraw: shared allocator; recursive, so a locked caller is fine
    auto* cb = static_cast<SDL_GPUCommandBuffer*>(user);
    const uint32_t size = std::max<uint32_t>(kCmdChunk, align_up32(uint32_t(min_size), DK_MEMBLOCK_ALIGNMENT));
    Alloc a;
    if (cb->cmd_used < cb->cmd_mem.size() && cb->cmd_mem[cb->cmd_used].size >= size) {
        a = cb->cmd_mem[cb->cmd_used];
    } else {
        Pool& pool = g_cmd_cached ? cb->device->host_cached : cb->device->host;  // nxdrawfast NWIIU_NX_CMD_CACHED
        a = pool.allocate(cb->device->dev, size, DK_CMDMEM_ALIGNMENT * 64);
        if (!a) {
            nwii::nx::log("nxgpu: FATAL out of command memory");
            return;
        }
        cb->cmd_mem.insert(cb->cmd_mem.begin() + long(cb->cmd_used), a);
    }
    ++cb->cmd_used;
    dkCmdBufAddMemory(cmd, a.block->mem, uint32_t(a.offset), uint32_t(a.size));
    nwii::runtime::cnt::add(nwii::runtime::cnt::k_cmdchunk_b, a.size);  // nxcnt: capacity handed to deko3d
}

void vis_report(SDL_GPUCommandBuffer* cb, int index) {
    nwii::nx::drawvis::emit_record(index, [cb](nwii::nx::drawvis::Counter c, uint64_t off) {
        dkCmdBufReportCounter(cb->cmd, c == nwii::nx::drawvis::Counter::clipper ? DkCounter_ClipperOutputPrimitives
                                                                                  : DkCounter_SamplesPassed,
                              cb->vis->mem.gpu() + off);
    });
}

// nxvis: the submit executed; turn its cumulative reports into per-draw values and feed the census.
void vis_retire(SDL_GPUCommandBuffer* cb) {
    VisRec& v = *cb->vis;
    nwii::nx::drawvis::Census& census = *cb->device->vis;
    const auto value = [&v](int index, uint32_t which) {
        return *reinterpret_cast<const volatile uint64_t*>(v.mem.cpu() + size_t(index) * nwii::nx::drawvis::kRecordBytes +
                                                            which * nwii::nx::drawvis::kReportBytes);
    };
    std::vector<uint32_t> clip, samp;
    for (auto& p : v.passes) {
        clip.clear();
        samp.clear();
        int before = p.base;
        for (const int i : p.index) {
            clip.push_back(nwii::nx::drawvis::delta(value(before, 0), value(i, 0)));
            samp.push_back(nwii::nx::drawvis::delta(value(before, 1), value(i, 1)));
            before = i;
        }
        const std::string lines = census.add(std::move(p.pass), clip, samp);
        for (size_t at = 0; at < lines.size();) {
            const size_t nl = std::min(lines.find('\n', at), lines.size());
            nwii::nx::log("%s", lines.substr(at, nl - at).c_str());
            at = nl + 1;
        }
    }
    census.overflow(v.block.overflow());
    v.passes.clear();
    v.block.reset();
    v.cur = -1;
}

// nxvis: one draw with its two reports. Call right after the draw.
void vis_draw(SDL_GPUCommandBuffer* cb, const nwii::nx::drawvis::DrawArgs& a) {
    VisRec& v = *cb->vis;
    if (v.cur < 0) return;
    const int index = v.block.draw();
    if (index < 0) return;
    auto& p = v.passes[size_t(v.cur)];
    const uint64_t pipeline = reinterpret_cast<uintptr_t>(cb->pipeline);
    p.pass.draws.push_back({nwii::nx::drawvis::chain_hash(v.state, pipeline, a), pipeline, a.count, a.first,
                            cb->pipeline->vis_dead});
    p.index.push_back(index);
    vis_report(cb, index);
}

// nxspeed2: a finished command buffer goes back to the idle list (its command memory and uniform chunks are reused).
void retire_cmdbuf(SDL_GPUCommandBuffer* cb) {
    if (cb->busy_armed) {  // nxsync NWIIU_NX_GPU_BUSY: the submit executed, its two timestamps are written
        SDL_GPUDevice* d = cb->device;
        auto* r = reinterpret_cast<volatile uint64_t*>(d->busy_mem.cpu() + size_t(cb->busy_slot) * 32);
        const uint64_t b = r[1], e = r[3];  // four-word reports: {value, timestamp}
        d->busy.add(b ? dkTimestampToNs(b) : 0, e ? dkTimestampToNs(e) : 0);
        r[1] = 0;
        r[3] = 0;
        cb->busy_armed = false;
    }
    if (!cb->pass_recs.empty()) {  // nxgpu NWIIU_NX_GPU_PASS: every pass of this submit executed
        SDL_GPUDevice* d = cb->device;
        for (const auto& pr : cb->pass_recs) {
            auto* r = reinterpret_cast<volatile uint64_t*>(d->pass_mem.cpu() + size_t(pr.slot) * 32);
            const uint64_t b = r[1], e = r[3];
            d->pass_agg.add(pr.key, b ? dkTimestampToNs(b) : 0, e ? dkTimestampToNs(e) : 0, pr.draws);
            r[1] = 0;
            r[3] = 0;
        }
        cb->pass_recs.clear();
    }
    if (cb->vis) vis_retire(cb);
    dkCmdBufClear(cb->cmd);
    cb->device->idle_cmdbufs.push_back(cb);
}
bool cmdbuf_signalled(SDL_GPUCommandBuffer* cb) { return dkFenceWait(&cb->fence, 0) == DkResult_Success; }
void cmdbuf_wait(SDL_GPUCommandBuffer* cb) {
    const nwii::nx::selfbench::GpuWait timed;  // nxbench
    dkFenceWait(&cb->fence, -1);
}

// Deferred releases run once every submit that can name the object has completed (submit_ring.h seal/run_ready).
void run_deferred(SDL_GPUDevice* d) {
    if (d->open_cmdbufs == 0) d->ring.seal();
    if (d->ring.async() && d->ring.in_flight() != 0) d->ring.poll(cmdbuf_signalled, retire_cmdbuf);
    d->ring.run_ready();
}

void wait_serial(SDL_GPUDevice* d, uint64_t serial) {
    if (d->ring.done(serial)) return;
    d->ring.wait_for(serial, cmdbuf_wait, retire_cmdbuf);
    run_deferred(d);
}

// nxdgather NWIIU_NX_DEPTH_GATHER (nx/depth_gather.h): r32f = sample ZF32_X24S8 through an RG32_Float view
nwii::nx::depthgather::Mode depth_gather_mode() {
    static const nwii::nx::depthgather::Mode m = [] {
        bool known = true;
        const char* v = std::getenv("NWIIU_NX_DEPTH_GATHER");
        const auto mode = nwii::nx::depthgather::parse(v, &known);
        if (v && *v)
            nwii::nx::log("nxdgather: NWIIU_NX_DEPTH_GATHER=%s -> %s%s", v, nwii::nx::depthgather::name(mode),
                          known ? "" : " (unknown value: off)");
        return mode;
    }();
    return m;
}
std::atomic<uint32_t> g_depth_gather_views{0};
// fetch arm: the loose DKSH names in NWIIU_NX_DG_DIR (read once); a hit loads that file instead of the pack entry
struct DgOverride {
    std::string dir;
    std::unordered_set<std::string> names;
};
std::atomic<uint32_t> g_dg_hits{0};
DgOverride& dg_override() {
    static DgOverride o = [] {
        DgOverride r;
        if (depth_gather_mode() != nwii::nx::depthgather::Mode::fetch) return r;
        const char* dir = std::getenv("NWIIU_NX_DG_DIR");
        if (!dir || !*dir) {
            nwii::nx::log("nxdgather: fetch without NWIIU_NX_DG_DIR: no override DKSH (pack shaders unchanged)");
            return r;
        }
        // nxdgather2: only a set built for this run's pack + words (dg_build.txt) replaces pack shaders
        {
            std::string text;
            bool have = false;
            if (FILE* f = std::fopen((std::string(dir) + "/dg_build.txt").c_str(), "rb")) {
                char buf[1024];
                for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0 && text.size() < 16384;) text.append(buf, n);
                std::fclose(f);
                have = true;
            }
            const auto man = nwii::nx::depthgather::parse_manifest(have ? text.c_str() : nullptr);
            const auto* pk = nwii::runtime::nxpak::global();
            const bool rsw_on =
                nwii::runtime::rsw::decide(std::getenv("NWIIU_NX_RSW_VIEW"), pk && nwii::runtime::nxpak::pack_rsw_fold(*pk)).apply;
            if (const char* why = nwii::nx::depthgather::manifest_mismatch(man, g_hw_alpha, rsw_on)) {
                nwii::nx::log("nxdgather: fetch override %s NOT used: %s (alpha_hw=%d rsw_fold=%d; run hw_alpha=%d rsw_view=%d)",
                              dir, why, man.alpha_hw, man.rsw_fold, g_hw_alpha ? 1 : 0, rsw_on ? 1 : 0);
                return r;
            }
        }
        r.dir = dir;
        if (DIR* dd = opendir(dir)) {
            while (dirent* e = readdir(dd))
                if (nwii::nx::depthgather::override_name_ok(e->d_name)) r.names.insert(e->d_name);
            closedir(dd);
        }
        nwii::nx::log("nxdgather: fetch override %s: %zu DKSH", dir, r.names.size());
        return r;
    }();
    return o;
}
// true = `path`'s file name is in the override folder and was read whole into `out`
bool dg_read(const std::string& path, std::vector<uint8_t>& out) {
    if (depth_gather_mode() != nwii::nx::depthgather::Mode::fetch) return false;
    DgOverride& o = dg_override();
    const char* fname = nwii::nx::depthgather::file_name(path.c_str());
    if (o.names.empty() || !o.names.count(fname)) return false;
    out.clear();
    if (FILE* f = std::fopen((o.dir + "/" + fname).c_str(), "rb")) {
        uint8_t buf[16384];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) out.insert(out.end(), buf, buf + n);
        std::fclose(f);
    }
    if (out.empty()) return false;
    if (g_dg_hits.fetch_add(1, std::memory_order_relaxed) < 4) nwii::nx::log("nxdgather: override %s (%zu B)", fname, out.size());
    return true;
}

void write_image_descriptor(SDL_GPUDevice* d, SDL_GPUTexture* t, const uint8_t* swizzle = nullptr) {
    DkImageView view;
    dkImageViewDefaults(&view, &t->image);
    if (const uint32_t vf = nwii::nx::depthgather::view_format(depth_gather_mode(), uint32_t(t->fmt.dk))) {
        view.format = DkImageFormat(vf);  // same 8-byte texel, red = depth; the depth TIC swizzle R,R,R,1 below
        swizzle = nwii::nx::depthgather::kDepthLikeSwizzle;
        if (g_depth_gather_views.fetch_add(1, std::memory_order_relaxed) == 0)
            nwii::nx::log("nxdgather: r32f view on ZF32_X24S8 %ux%u (first; later ones silent)", t->info.width,
                          t->info.height);
    }
    if (swizzle) {  // nxrswview: 0-3 = R G B A, 4 = zero, 5 = one
        static constexpr DkImageSwizzle kSel[6] = {DkImageSwizzle_Red,  DkImageSwizzle_Green, DkImageSwizzle_Blue,
                                                   DkImageSwizzle_Alpha, DkImageSwizzle_Zero,  DkImageSwizzle_One};
        for (int i = 0; i < 4; ++i) view.swizzle[i] = kSel[swizzle[i] < 6 ? swizzle[i] : 4];
    }
    DkImageDescriptor desc;
    dkImageDescriptorInitialize(&desc, &view, false, false);
    std::memcpy(d->image_desc.cpu() + size_t(t->desc) * sizeof(DkImageDescriptor), &desc, sizeof desc);
}

DkImageView view_of(SDL_GPUTexture* t, uint32_t mip, uint32_t layer, bool single_layer) {
    DkImageView v;
    dkImageViewDefaults(&v, &t->image);
    v.mipLevelOffset = uint8_t(mip);
    v.mipLevelCount = 1;
    if (single_layer && t->info.type != SDL_GPU_TEXTURETYPE_2D) {
        v.layerOffset = uint16_t(layer);
        v.layerCount = 1;
        if (t->info.type == SDL_GPU_TEXTURETYPE_2D_ARRAY || t->info.type == SDL_GPU_TEXTURETYPE_CUBE ||
            t->info.type == SDL_GPU_TEXTURETYPE_CUBE_ARRAY)
            v.type = DkImageType_2D;
    }
    return v;
}

std::atomic<uint64_t> g_barriers{0};  // nxscalectl NWIIU_NX_GPU_PASS
std::array<std::atomic<uint64_t>, 5> g_live_aniso{};

void full_barrier(SDL_GPUCommandBuffer* cb) {
    g_barriers.fetch_add(1, std::memory_order_relaxed);
    dkCmdBufBarrier(cb->cmd, DkBarrier_Full,
                    DkInvalidateFlags_Image | DkInvalidateFlags_Shader | DkInvalidateFlags_Descriptors);
}

// Room for `size` bytes (aligned) in the command buffer's uniform ring; nullptr when the host pool is exhausted.
uint8_t* uniform_alloc(SDL_GPUCommandBuffer* cb, uint32_t size, DkGpuAddr& gpu) {
    for (;;) {
        if (cb->uniform_index < cb->uniform_mem.size() && cb->uniform_cursor + size <= kUniformChunk) break;
        if (cb->uniform_index < cb->uniform_mem.size()) {
            if (g_uniform_cached) cb->uniform_used[cb->uniform_index] = cb->uniform_cursor;
            ++cb->uniform_index;
            cb->uniform_cursor = 0;
            continue;
        }
        NX_LOCK;  // shared host allocator (only on ring growth)
        Pool& pool = g_uniform_cached ? cb->device->host_cached : cb->device->host;
        Alloc a = pool.allocate(cb->device->dev, kUniformChunk, DK_UNIFORM_BUF_ALIGNMENT);
        if (!a) return nullptr;
        if (g_zero_ring) {  // nxrcpu2: a new chunk starts all zero (pool memory may hold an earlier owner's bytes)
            std::memset(a.cpu(), 0, kUniformChunk);
            g_zring.fresh_chunks.fetch_add(1, std::memory_order_relaxed);
        }
        cb->uniform_mem.push_back(a);
        cb->uniform_used.push_back(0);
    }
    const Alloc& chunk = cb->uniform_mem[cb->uniform_index];
    uint8_t* cpu = chunk.cpu() + cb->uniform_cursor;
    gpu = chunk.gpu() + cb->uniform_cursor;
    cb->uniform_cursor += size;
    return cpu;
}

void uniform_bind(SDL_GPUCommandBuffer* cb, int stage, uint32_t slot, DkGpuAddr addr, uint32_t size) {
    auto& u = cb->ubo[stage][slot];
    u.set = true;
    u.addr = addr;
    u.size = size;
    nwii::nx::dkcount::uniform_push(size);
    // nxpic (nx/uniform_bind.h): a push inside an open pass of its stage reaches the next draw/dispatch.
    const auto pass = cb->in_pass ? nwii::nx::ubo::Pass::render
                                  : cb->in_compute ? nwii::nx::ubo::Pass::compute : nwii::nx::ubo::Pass::none;
    if (nwii::nx::ubo::bind_on_push(pass, stage))
        dkCmdBufBindUniformBuffer(cb->cmd, stage == 0 ? DkStage_Vertex : stage == 1 ? DkStage_Fragment : DkStage_Compute,
                                  slot, u.addr, u.size);
}

bool uniform_push(SDL_GPUCommandBuffer* cb, int stage, uint32_t slot, const void* data, uint32_t length) {
    if (slot >= 4) return false;
    if (stage == 1 && slot == 0 && cb->device->predv_on) {  // nxpredgate item 1: from the cached source bytes
        cb->fs0.lo = cb->device->predv_lo;
        cb->fs0.hi = cb->device->predv_hi;
        cb->fs0.from_plain(data, length);
    }
    bool trimmed = false;
    if (g_uniform_trim && stage < 2 && length > 16) {  // nxdraw: graphics stages only (see trimmed_length)
        const uint32_t t = nwii::nx::shadow::trimmed_length(data, length);
        nwii::nx::dkcount::counters().uniform_trim_saved.fetch_add(
            align_up32(length, DK_UNIFORM_BUF_ALIGNMENT) - align_up32(std::max<uint32_t>(t, 16), DK_UNIFORM_BUF_ALIGNMENT),
            std::memory_order_relaxed);
        trimmed = t < length;
        length = t;
    }
    const uint32_t size = align_up32(std::max<uint32_t>(length, 16), DK_UNIFORM_BUF_ALIGNMENT);
    if (size > DK_UNIFORM_BUF_MAX_SIZE) return false;
    // nxdraw: byte-equal to the previous push of this binding: the old address still holds these bytes and is still
    // the bound one (bind_uniforms rebinds the stored one at every pass begin), so nothing to do.
    const auto& holes = nwii::runtime::unirange::tl_push_holes();
    const bool holed = stage < 2 && holes.n != 0 && !g_zero_ring && !cb->lv.uniform_hash &&
                       cb->lv.ureuse == nwii::nx::ureuse::Mode::off && !g_hw_alpha && !trimmed;
    const uintptr_t hole_tag = holed ? reinterpret_cast<uintptr_t>(holes.holes) : 0;
    uint64_t h = 0;
    if (cb->vis && stage < 2) cb->vis->state.uni[stage][slot] = nwii::nx::uhash::hash(data, length);
    if (cb->lv.uniform_skip && cb->lv.uniform_hash)
        h = g_diet_hash ? nwii::nx::uhash::hash_xx(data, length) : nwii::nx::uhash::hash(data, length);
    if (cb->lv.uniform_skip && cb->ubo[stage][slot].set &&
        (cb->lv.uniform_hash ? cb->uni_hash.same(uint32_t(stage), slot, h, length)
                        : cb->uni_shadow.same_as_last(uint32_t(stage), slot, data, length, hole_tag))) {
        auto& c = nwii::nx::dkcount::counters();
        c.uniform_skips.fetch_add(1, std::memory_order_relaxed);
        c.uniform_bytes_saved.fetch_add(size, std::memory_order_relaxed);
        g_unipush.plain_skip.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    g_unipush.plain.fetch_add(1, std::memory_order_relaxed);
    // nxdrawfast NWIIU_NX_UNIFORM_REUSE: the same bytes already sit in this command buffer's ring (append-only until
    // the next acquire): bind that slot. Graphics stages only (compute pushes bind at once and are rare).
    const nwii::nx::ureuse::Entry* reuse = nullptr;
    uint64_t rh = 0;
    if (cb->lv.ureuse != nwii::nx::ureuse::Mode::off && stage < 2) {
        rh = (cb->lv.uniform_skip && cb->lv.uniform_hash) ? h
             : g_diet_hash                      ? nwii::nx::uhash::hash_xx(data, length)
                                                : nwii::nx::uhash::hash(data, length);
        reuse = cb->ureuse.find(rh, length);
        if (reuse != nullptr && reuse->size != size) reuse = nullptr;
        if (reuse != nullptr && cb->lv.ureuse == nwii::nx::ureuse::Mode::on) {
            g_dfast.reuse_hits.fetch_add(1, std::memory_order_relaxed);
            g_dfast.reuse_bytes_saved.fetch_add(size, std::memory_order_relaxed);
            uint8_t* old = reuse->cpu;
            if (g_hw_alpha && stage == 1 && slot == 0) {  // nxhwalpha: `at` is read from the bound bytes
                cb->fs0_cpu = old;
                cb->fs0_size = size;
                cb->alpha_t.on_uniform_moved();
            }
            if (cb->lv.uniform_skip && cb->lv.uniform_hash) {
                cb->uni_hash.record(uint32_t(stage), slot, h, length);
            } else {
                if (cb->lv.uniform_skip) cb->uni_shadow.record(uint32_t(stage), slot, data, length, hole_tag);
                cb->uni_hash.forget(uint32_t(stage), slot);
            }
            uniform_bind(cb, stage, slot, reuse->gpu, size);
            cb->ubo[stage][slot].cpu = old;
            return true;
        }
        if (reuse == nullptr) g_dfast.reuse_miss.fetch_add(1, std::memory_order_relaxed);
    }
    DkGpuAddr gpu{};
    uint8_t* cpu = uniform_alloc(cb, size, gpu);
    if (cpu == nullptr) return false;
    const uint32_t zero_to = nwii::nx::shadow::zero_fill_to(length, size, cb->lv.uniform_skip, trimmed);
    if (holed) {
        const auto copied = nwii::runtime::unirange::copy_skipping(
            cpu, static_cast<const uint8_t*>(data), length, holes.holes, holes.n);
        nwii::nx::dkcount::counters().uniform_trim_saved.fetch_add(length - copied, std::memory_order_relaxed);
        if (zero_to > length) std::memset(cpu + length, 0, zero_to - length);
    } else {
        const auto saved = nwii::nx::zring::write_plain(cpu, uint32_t(cb->uniform_index), cb->uniform_cursor - size, data,
                                                        length, zero_to, g_zero_ring, &cb->uni_dirty);
        if (saved.pad != 0) g_zring.pad_skipped.fetch_add(saved.pad, std::memory_order_relaxed);
    }
    if (g_hw_alpha && stage == 1 && slot == 0) {  // nxhwalpha: `at` is read from here at the next draw
        cb->fs0_cpu = cpu;
        cb->fs0_size = size;
        cb->alpha_t.on_uniform_moved();
    }
    if (cb->lv.uniform_skip && cb->lv.uniform_hash) {
        cb->uni_hash.record(uint32_t(stage), slot, h, length);
    } else {
        if (cb->lv.uniform_skip) cb->uni_shadow.record(uint32_t(stage), slot, data, length);
        cb->uni_hash.forget(uint32_t(stage), slot);
    }
    if (cb->lv.ureuse != nwii::nx::ureuse::Mode::off && stage < 2) {
        if (reuse != nullptr) {  // verify: the earlier slot must hold exactly the bytes just written
            g_dfast.reuse_checked.fetch_add(1, std::memory_order_relaxed);
            const uint32_t defined = g_zero_ring ? size : zero_to;  // past zero_to a fresh slot holds stale bytes too
            if (std::memcmp(reuse->cpu, cpu, defined) != 0) {
                if (g_dfast.reuse_bad.fetch_add(1, std::memory_order_relaxed) < 8)
                    nwii::nx::log("nxdrawfast: UNIFORM_REUSE verify MISMATCH stage=%d len=%u size=%u", stage, length,
                                  size);
            }
        }
        cb->ureuse.put(rh, length, size, gpu, cpu);
    }
    uniform_bind(cb, stage, slot, gpu, size);
    cb->ubo[stage][slot].cpu = cpu;
    return true;
}

}  // namespace

// nxublock step 1 (runtime/wiiu_gpu.h bind_ublocks): a block slot the renderer keeps resident, bound as uniform buffer
// `slot` of a graphics stage. Same shadow as a push (rebound at every pass begin); an unchanged (address, size) is
// not bound again inside the pass.
bool nx_gpu_bind_uniform_range(SDL_GPUCommandBuffer* cb, int stage, uint32_t slot, uint64_t gpu, uint32_t size) {
    DrawLock nx_lock_(cb);
    if (slot == 0 || slot >= 16 || stage < 0 || stage > 1 || size == 0 || size > DK_UNIFORM_BUF_MAX_SIZE || gpu == 0)
        return false;  // nxreview1225: address 0 = no memory behind it
    auto& u = cb->ubo[stage][slot];
    if (cb->vis) cb->vis->state.uni[stage][slot] = gpu ^ (uint64_t{size} << 48);
    if (u.set && u.addr == gpu && u.size == size) return true;
    u.set = true;
    u.addr = gpu;
    u.size = size;
    u.cpu = nullptr;
    if (cb->in_pass)
        dkCmdBufBindUniformBuffer(cb->cmd, stage == 0 ? DkStage_Vertex : DkStage_Fragment, slot, u.addr, u.size);
    return true;
}

// nxublock step 1: GPU-visible memory for block slots (ublock::ChunkBacking), from the uniform ring's host pool
// (CPU write-combined, GPU uncached: the same memory type every uniform push uses, so no cache maintenance).
uint8_t* nx_gpu_ublock_chunk(SDL_GPUDevice* d, uint32_t bytes, uint64_t* gpu) {
    NX_LOCK;
    if (d == nullptr || gpu == nullptr) return nullptr;
    Alloc a = d->host.allocate(d->dev, bytes, DK_UNIFORM_BUF_ALIGNMENT);
    if (!a) return nullptr;
    *gpu = a.gpu();
    return a.cpu();
}

// nxrender R2b NWIIU_NX_UNIFORM_SPARSE (runtime/wiiu_gpu.h push_uniform): head + hole + tail, the hole never read
// from the CPU side; zero_hole writes it as zeros (exact), else it keeps what the ring slot held.
bool nx_gpu_push_uniform_sparse(SDL_GPUCommandBuffer* cb, int stage, uint32_t slot, const void* head,
                                uint32_t head_bytes, uint32_t hole_bytes, const void* tail, uint32_t tail_bytes,
                                bool zero_hole) {
    DrawLock nx_lock_(cb);
    if (slot >= 4 || stage < 0 || stage > 1) return false;
    const auto l = nwii::nx::uhash::sparse_layout(head_bytes, hole_bytes, tail, tail_bytes, zero_hole, g_uniform_trim);
    if (stage == 1 && slot == 0 && cb->device->predv_on) {  // nxpredgate item 1
        cb->fs0.lo = cb->device->predv_lo;
        cb->fs0.hi = cb->device->predv_hi;
        cb->fs0.from_sparse(head, head_bytes, l.zero_to > l.zero_from, l.length, tail, l.tail_at, l.tail_len);
    }
    const uint32_t size = align_up32(std::max<uint32_t>(l.length, 16), DK_UNIFORM_BUF_ALIGNMENT);
    if (size > DK_UNIFORM_BUF_MAX_SIZE) return false;
    auto& c = nwii::nx::dkcount::counters();
    if (g_uniform_trim)
        c.uniform_trim_saved.fetch_add(align_up32(head_bytes + hole_bytes + tail_bytes, DK_UNIFORM_BUF_ALIGNMENT) - size,
                                       std::memory_order_relaxed);
    const uint32_t hashed_hole = l.length > head_bytes ? hole_bytes : 0;
    const uint64_t h = cb->lv.sparse_nohash ? 0
                       : g_diet_hash
                           ? nwii::nx::uhash::sparse_hash_xx(head, head_bytes, hashed_hole, tail, l.tail_len)
                           : nwii::nx::uhash::sparse_hash(head, head_bytes, hashed_hole, tail, l.tail_len);
    if (cb->vis)
        cb->vis->state.uni[stage][slot] = nwii::nx::uhash::sparse_hash(
            head, head_bytes, l.length > head_bytes ? hole_bytes : 0, tail, l.tail_len);
    if (!cb->lv.sparse_nohash && cb->lv.uniform_skip && cb->ubo[stage][slot].set &&
        cb->uni_hash.same(uint32_t(stage), slot, h, l.length)) {
        c.uniform_skips.fetch_add(1, std::memory_order_relaxed);
        c.uniform_bytes_saved.fetch_add(size, std::memory_order_relaxed);
        g_unipush.sparse_skip.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    g_unipush.sparse.fetch_add(1, std::memory_order_relaxed);
    // nxdrawfast NWIIU_NX_UNIFORM_REUSE: an earlier slot of this command buffer holds the same image (zero ring only:
    // there the hole and the padding of every slot are zero, so equal hashes mean equal bound bytes)
    const nwii::nx::ureuse::Entry* reuse = nullptr;
    const uint64_t rkey = h ^ 0x5bd1e9955bd1e995ull;  // sparse images never match plain ones by accident
    const bool reuse_on = cb->lv.ureuse != nwii::nx::ureuse::Mode::off && g_zero_ring && !cb->lv.sparse_nohash;
    if (reuse_on) {
        reuse = cb->ureuse.find(rkey, l.length);
        if (reuse != nullptr && reuse->size != size) reuse = nullptr;
        if (reuse != nullptr && cb->lv.ureuse == nwii::nx::ureuse::Mode::on) {
            g_dfast.reuse_hits.fetch_add(1, std::memory_order_relaxed);
            g_dfast.reuse_bytes_saved.fetch_add(size, std::memory_order_relaxed);
            cb->uni_shadow.forget(uint32_t(stage), slot);
            if (g_hw_alpha && stage == 1 && slot == 0) {
                cb->fs0_cpu = reuse->cpu;
                cb->fs0_size = size;
                cb->alpha_t.on_uniform_moved();
            }
            cb->uni_hash.record(uint32_t(stage), slot, h, l.length);
            uniform_bind(cb, stage, slot, reuse->gpu, size);
            cb->ubo[stage][slot].cpu = reuse->cpu;
            return true;
        }
        if (reuse == nullptr) g_dfast.reuse_miss.fetch_add(1, std::memory_order_relaxed);
    }
    DkGpuAddr gpu{};
    uint8_t* cpu = uniform_alloc(cb, size, gpu);
    if (cpu == nullptr) return false;
    const uint32_t end = l.tail_len != 0 ? l.tail_at + l.tail_len : head_bytes;
    // nxface (best4 merge): a trimmed sparse push also zeroes the whole bound range (same stale-ring rule as uniform_push).
    const bool trimmed = g_uniform_trim && l.length < head_bytes + hole_bytes + tail_bytes;
    const uint32_t zero_to = nwii::nx::shadow::zero_fill_to(std::max(end, l.length), size, cb->lv.uniform_skip, trimmed);
    // nxrcpu2: head, hole zeros, tail, padding zeros (or, NWIIU_NX_UNIFORM_ZERO_RING, head + tail into a zero slot)
    const auto saved = nwii::nx::zring::write_sparse(cpu, uint32_t(cb->uniform_index), cb->uniform_cursor - size, l,
                                                     head, head_bytes, tail, end, zero_to, g_zero_ring, &cb->uni_dirty);
    if (g_zero_ring) {
        g_zring.hole_skipped.fetch_add(saved.hole, std::memory_order_relaxed);
        g_zring.pad_skipped.fetch_add(saved.pad, std::memory_order_relaxed);
    } else {
        g_zring.hole_written.fetch_add(l.zero_to - l.zero_from, std::memory_order_relaxed);
    }
    cb->uni_shadow.forget(uint32_t(stage), slot);
    if (g_hw_alpha && stage == 1 && slot == 0) {  // nxhwalpha
        cb->fs0_cpu = cpu;
        cb->fs0_size = size;
        cb->alpha_t.on_uniform_moved();
    }
    if (cb->lv.sparse_nohash) {  // nxL1A: no hash = nothing a later push may match
        cb->uni_hash.forget(uint32_t(stage), slot);
        g_unipush.sparse_unhashed.fetch_add(1, std::memory_order_relaxed);
    } else {
        cb->uni_hash.record(uint32_t(stage), slot, h, l.length);
    }
    if (reuse_on) {
        if (reuse != nullptr) {  // verify: the earlier slot holds exactly the bytes just written
            g_dfast.reuse_checked.fetch_add(1, std::memory_order_relaxed);
            if (std::memcmp(reuse->cpu, cpu, size) != 0 && g_dfast.reuse_bad.fetch_add(1, std::memory_order_relaxed) < 8)
                nwii::nx::log("nxdrawfast: UNIFORM_REUSE verify MISMATCH (sparse) stage=%d len=%u size=%u", stage,
                              l.length, size);
        }
        cb->ureuse.put(rkey, l.length, size, gpu, cpu);
    }
    uniform_bind(cb, stage, slot, gpu, size);
    cb->ubo[stage][slot].cpu = cpu;
    return true;
}

// nxregspan NWIIU_NX_UNIFORM_REGSPAN (runtime/uniform_regspan.h): only the non-zero parts of a stage image, into a
// zero-ring slot; `length` = the image's bytes (the bound size is its 256-byte padding, as for the whole push).
// ref (verify) = the whole image: the bound range is compared with it. 0 = not pushed (the caller pushes the old
// way), 1 = pushed or skipped as unchanged, 2 = pushed and equal to ref, 3 = pushed and DIFFERENT from ref.
int nx_gpu_push_uniform_spans(SDL_GPUCommandBuffer* cb, int stage, uint32_t slot,
                              const nwii::runtime::regspan::Piece* pieces, int n, uint32_t length, const void* ref) {
    DrawLock nx_lock_(cb);
    if (!g_zero_ring || g_uniform_trim || slot >= 4 || stage < 0 || stage > 1 || n < 0) return 0;
    const uint32_t size = align_up32(std::max<uint32_t>(length, 16), DK_UNIFORM_BUF_ALIGNMENT);
    if (size > DK_UNIFORM_BUF_MAX_SIZE) return 0;
    auto& c = nwii::nx::dkcount::counters();
    const uint64_t h = cb->lv.sparse_nohash ? 0 : nwii::nx::zring::pieces_hash(pieces, n);
    if (!cb->lv.sparse_nohash && cb->lv.uniform_skip && cb->ubo[stage][slot].set &&
        cb->uni_hash.same(uint32_t(stage), slot, h, length)) {
        c.uniform_skips.fetch_add(1, std::memory_order_relaxed);
        c.uniform_bytes_saved.fetch_add(size, std::memory_order_relaxed);
        g_unipush.sparse_skip.fetch_add(1, std::memory_order_relaxed);
        return 1;
    }
    g_unipush.sparse.fetch_add(1, std::memory_order_relaxed);
    DkGpuAddr gpu{};
    uint8_t* cpu = uniform_alloc(cb, size, gpu);
    if (cpu == nullptr) return 0;
    nwii::nx::zring::write_pieces(cpu, uint32_t(cb->uniform_index), cb->uniform_cursor - size, pieces, n, &cb->uni_dirty);
    uint64_t written = 0;
    for (int i = 0; i < n; ++i) written += pieces[i].bytes;
    g_zring.hole_skipped.fetch_add(length > written ? length - written : 0, std::memory_order_relaxed);
    cb->uni_shadow.forget(uint32_t(stage), slot);
    if (cb->lv.sparse_nohash) {
        cb->uni_hash.forget(uint32_t(stage), slot);
        g_unipush.sparse_unhashed.fetch_add(1, std::memory_order_relaxed);
    } else {
        cb->uni_hash.record(uint32_t(stage), slot, h, length);
    }
    uniform_bind(cb, stage, slot, gpu, size);
    if (ref == nullptr) return 1;
    return nwii::nx::zring::slot_matches(cpu, ref, length, size) ? 2 : 3;
}

namespace {

void bind_uniforms(SDL_GPUCommandBuffer* cb) {
    for (int s = 0; s < 2; ++s)
        for (uint32_t slot = 0; slot < 16; ++slot)
            if (cb->ubo[s][slot].set)
                dkCmdBufBindUniformBuffer(cb->cmd, s == 0 ? DkStage_Vertex : DkStage_Fragment, slot,
                                          cb->ubo[s][slot].addr, cb->ubo[s][slot].size);
}

bool env_flag(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && v[0] == '1';
}

void release_texture_now(SDL_GPUDevice* d, SDL_GPUTexture* t) {
    if (t->mem) d->images.release(t->mem);  // nxrswview: a swizzled view owns a descriptor only
    d->image_ids.release(t->desc);
    delete t;
}

}  // namespace

// ---------------------------------------------------------------- stats
NxGpuStats nx_sdl_gpu_stats() {
    NX_LOCK;
    if (!g_device) return NxGpuStats{};
    NxGpuStats s = g_device->stats;
    s.gpu_busy_ns = g_device->busy.busy_ns();  // nxsync NWIIU_NX_GPU_BUSY
    s.gpu_busy_spans = g_device->busy.spans();
    s.barriers = g_barriers.load(std::memory_order_relaxed);  // nxscalectl
    for (size_t i = 0; i < s.live_aniso.size(); ++i) s.live_aniso[i] = g_live_aniso[i].load(std::memory_order_relaxed);
    {
        auto& c = nwii::nx::dkcount::counters();
        s.dk_cmds = c.cmds.load(std::memory_order_relaxed);
        s.uniform_bytes = c.uniform_bytes.load(std::memory_order_relaxed);
        s.uniform_pushes = c.uniform_pushes.load(std::memory_order_relaxed);
        s.ubo_binds = c.ubo_binds.load(std::memory_order_relaxed);
        s.pipeline_skips = c.pipeline_skips.load(std::memory_order_relaxed);
    }
    s.image_reserved_mib = g_device->images.reserved() >> 20;
    s.image_live_mib = g_device->images.live() >> 20;
    s.buffer_reserved_mib = g_device->buffers.reserved() >> 20;
    s.buffer_live_mib = g_device->buffers.live() >> 20;
    s.host_reserved_mib = g_device->host.reserved() >> 20;
    s.host_live_mib = g_device->host.live() >> 20;
    s.code_reserved_mib = g_device->code.reserved() >> 20;
    return s;
}

NxGpuMemStats nx_sdl_gpu_mem_stats() {
    NX_LOCK;
    NxGpuMemStats m;
    if (!g_device) return m;
    auto* d = g_device;
    m.cmdbufs = d->all_cmdbufs.size();
    m.idle_cmdbufs = d->idle_cmdbufs.size();
    const auto sum = [](const std::vector<Alloc>& v) {
        uint64_t b = 0;
        for (const auto& a : v) b += a.size;
        return b;
    };
    for (auto* cb : d->all_cmdbufs) {
        m.cmd_bytes += sum(cb->cmd_mem);
        m.uniform_bytes += sum(cb->uniform_mem);
    }
    for (auto* cb : d->idle_cmdbufs) {
        m.idle_cmd_bytes += sum(cb->cmd_mem);
        m.idle_uniform_bytes += sum(cb->uniform_mem);
    }
    m.transfers = d->live_transfers.size();
    for (auto* t : d->live_transfers) {
        m.transfer_bytes += t->mem.size;
        m.spares += t->spares.size();
        for (const auto& sp : t->spares) {
            m.spare_bytes += sp.mem.size;
            if (d->ring.done(sp.serial)) m.idle_spare_bytes += sp.mem.size;
        }
    }
    m.image_reserved = d->images.reserved();
    m.buffer_reserved = d->buffers.reserved();
    m.host_reserved = d->host.reserved();
    m.code_reserved = d->code.reserved();
    return m;
}

static Pool& xpool(SDL_GPUDevice* d, const SDL_GPUTransferBuffer* t) { return t->cached ? d->host_cached : d->host; }

uint64_t nx_sdl_trim_spares(uint64_t want) {
    NX_LOCK;
    if (!g_device) return 0;
    auto* d = g_device;
    run_deferred(d);  // retire finished submits first so their serials count as done
    const uint64_t before = (d->host.reserved() + d->host_cached.reserved());
    uint64_t picked = 0;
    for (auto* t : d->live_transfers) {
        if (picked >= want) break;
        auto& sp = t->spares;
        for (size_t i = 0; i < sp.size() && picked < want;) {
            if (d->ring.done(sp[i].serial)) {  // no submit in flight reads it; spares are never named by open cmdbufs
                picked += sp[i].mem.size;
                xpool(d, t).release(sp[i].mem);
                sp.erase(sp.begin() + long(i));
            } else {
                ++i;
            }
        }
    }
    const uint64_t after = (d->host.reserved() + d->host_cached.reserved());
    return before > after ? before - after : 0;
}

uint64_t nx_sdl_trim_rings(uint64_t want, unsigned keep_uniform_chunks) {
    NX_LOCK;
    if (!g_device) return 0;
    auto* d = g_device;
    run_deferred(d);
    const uint64_t before = d->host.reserved();
    uint64_t picked = 0;
    for (auto* cb : d->idle_cmdbufs) {  // retired (fence passed) or cancelled: nothing reads their memory
        if (picked >= want) break;
        while (cb->uniform_mem.size() > keep_uniform_chunks) {
            picked += cb->uniform_mem.back().size;
            (g_uniform_cached ? d->host_cached : d->host).release(cb->uniform_mem.back());  // nxdrawfast: its own pool
            cb->uniform_mem.pop_back();
        }
        while (cb->cmd_mem.size() > 1) {  // dkCmdBufClear dropped them; acquire re-adds chunk 0 and grows again
            picked += cb->cmd_mem.back().size;
            (g_cmd_cached ? d->host_cached : d->host).release(cb->cmd_mem.back());  // nxdrawfast: its own pool
            cb->cmd_mem.pop_back();
        }
    }
    const uint64_t after = d->host.reserved();
    return before > after ? before - after : 0;
}

// ---------------------------------------------------------------- device
extern "C" {

SDL_GPUDevice* SDL_CreateGPUDevice(SDL_GPUShaderFormat format_flags, bool debug_mode, const char* name) {
    (void)debug_mode;
    (void)name;
    NX_LOCK;
    if (!(format_flags & SDL_GPU_SHADERFORMAT_SPIRV)) {
        set_error("nx: only SPIR-V input (looked up as DKSH) is supported");
        return nullptr;
    }
    if (g_device) return g_device;
    auto* d = new SDL_GPUDevice;
    DkDeviceMaker maker;
    dkDeviceMakerDefaults(&maker);  // OriginUpperLeft, NDC +Y up, depth 0..1 = SDL_GPU convention
    nwii::nx::boot_mark("gpu: dkDeviceCreate ...");
    d->dev = dkDeviceCreate(&maker);
    nwii::nx::boot_mark("gpu: device created; dkQueueCreate (4 MiB cmd memory) ...");
    const char* dir = std::getenv("NWIIU_NX_DKSH_DIR");
    d->dksh_dir = dir && dir[0] ? std::string(dir) : nwii::nx::title::path("dksh");
    mkdir("sdmc:/nxport/spv", 0777);
    if (const auto* pk = nwii::runtime::nxpak::init_for(d->dksh_dir))  // shaders.nxpak next to the DKSH folder (NWIIU_NX_PAK=0 disables)
        nwii::nx::log("nxpak: %s/shaders.nxpak open, %zu entries, %llu bytes", pk->root().string().c_str(), pk->count(),
                      static_cast<unsigned long long>(pk->file_size()));
    else
        nwii::nx::log("nxpak: no pack (loose files only)");
    // nxhwalpha: NWIIU_NX_HW_ALPHA needs the pack's meta/alpha_hw (nxpak refused a pack with the record but no word)
    {
        namespace ha = nwii::nx::hwalpha;
        const char* word = std::getenv("NWIIU_NX_HW_ALPHA");
        const ha::Mode mode = ha::parse(word);
        const auto* apk = nwii::runtime::nxpak::global();
        const std::string rec = apk ? nwii::runtime::nxpak::pack_alpha_hw(*apk) : std::string();
        if (const std::string note = nwii::runtime::nxpak::init_note(); !note.empty())
            nwii::nx::log("nxhwalpha: %s", note.c_str());
        switch (ha::boot(mode, !rec.empty())) {
        case ha::Boot::use:
            d->alpha_table.parse(rec);
            g_hw_alpha = !d->alpha_table.empty();
            g_hw_alpha_verify = g_hw_alpha && mode == ha::Mode::verify;
            nwii::runtime::feat::set_used(nwii::runtime::feat::hw_alpha_shaders, d->alpha_table.size());  // featlog
            nwii::nx::log("nxhwalpha: %s (%s): %zu fragment shaders run the GPU alpha test, %zu bad rows",
                          g_hw_alpha ? "on" : "off, empty record", word, d->alpha_table.size(), d->alpha_table.bad());
            break;
        case ha::Boot::ignore_word:
            nwii::runtime::feat::ignore("NWIIU_NX_HW_ALPHA", "pack has no meta/alpha_hw");  // featlog
            nwii::nx::log("nxhwalpha: NWIIU_NX_HW_ALPHA=%s but the pack has no meta/alpha_hw: off (shaders test alpha "
                          "themselves)", word);
            break;
        case ha::Boot::refuse_pack:
            nwii::nx::log("nxhwalpha: pack holds meta/alpha_hw without NWIIU_NX_HW_ALPHA (not refused at open?)");
            break;
        case ha::Boot::off:
            break;
        }
    }
    // nxshpack: deko3d's default is 2048 B per warp; shaders ask for up to 6656 B and nothing checks it. Size the
    // queue to the largest request the pack records (a pack without the record: 8 KiB).
    namespace dkinfo = nwii::runtime::dksh;
    const auto* scratch_pack = nwii::runtime::nxpak::global();
    const uint32_t pack_max = scratch_pack ? nwii::runtime::nxpak::pack_scratch(*scratch_pack) : 0;
    d->queue_scratch = dkinfo::queue_scratch_bytes(pack_max);
    nwii::nx::log("nxgpu: per-warp scratch %u B (pack max %u)", d->queue_scratch, pack_max);
    DkQueueMaker qmaker;
    dkQueueMakerDefaults(&qmaker, d->dev);
    qmaker.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
    qmaker.commandMemorySize = 4u << 20;
    qmaker.flushThreshold = 512u << 10;
    qmaker.perWarpScratchMemorySize = d->queue_scratch;
    d->queue = dkQueueCreate(&qmaker);
    nwii::nx::boot_mark("gpu: queue created", true);
    d->image_desc = d->host.allocate(d->dev, kImageDescriptors * sizeof(DkImageDescriptor), DK_IMAGE_DESCRIPTOR_ALIGNMENT);
    d->sampler_desc =
        d->host.allocate(d->dev, kSamplerDescriptors * sizeof(DkSamplerDescriptor), DK_SAMPLER_DESCRIPTOR_ALIGNMENT);
    std::memset(d->image_desc.cpu(), 0, d->image_desc.size);
    std::memset(d->sampler_desc.cpu(), 0, d->sampler_desc.size);
    if (g_xfer_mode != 0)
        nwii::nx::log("nxxfer: upload transfer buffers in CPU-cached memory%s (NWIIU_NX_XFER_CACHED=%d)",
                      g_xfer_mode == 2 ? " + downloads" : "", g_xfer_mode);
    if (g_xfer_bench) {  // nxxfer: MB/s of memcpy into uncached vs cached transfer memory (HW proof)
        constexpr uint32_t kN = 4u << 20;
        std::vector<uint8_t> src(kN, 0x5A);
        for (int pass = 0; pass < 2; ++pass) {
            Pool& pl = pass == 0 ? d->host : d->host_cached;
            Alloc a = pl.allocate(d->dev, kN, 256);
            if (!a) continue;
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 4; ++i) std::memcpy(a.cpu(), src.data(), kN);
            if (pass == 1) dkMemBlockFlushCpuCache(a.block->mem, uint32_t(a.offset), kN);
            const auto ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now() - t0).count());
            nwii::nx::log("nxxfer: bench %s memcpy 4x4MiB%s = %.0f MB/s", pass == 0 ? "uncached" : "cached",
                          pass == 1 ? "+flush" : "", nwii::nx::xfer::mbps(4ull * kN, ns));
            pl.release(a);
        }
    }
    d->ring.set_depth(nwii::nx::submit::depth_from_env(std::getenv("NWIIU_NX_ASYNC_SUBMIT"), 0));
    // nxscalectl: NWIIU_NX_RENDER_SCALE=auto reads GPU busy, so it needs the timestamps
    if (nwii::nx::gpubusy::enabled_from_env(std::getenv("NWIIU_NX_GPU_BUSY")) ||
        nwii::runtime::dynres::parse(std::getenv("NWIIU_NX_RENDER_SCALE")).on) {
        d->busy_mem = d->host.allocate(d->dev, 32u * 1024u, 32);
        if (d->busy_mem && d->busy_mem.cpu()) {
            std::memset(d->busy_mem.cpu(), 0, d->busy_mem.size);
            d->busy_slots = 1024;
            nwii::nx::log("nxsync: GPU busy timestamps on (NWIIU_NX_GPU_BUSY, %u slots)", d->busy_slots);
        }
    }
    if (nwii::nx::drawvis::enabled_from_env(std::getenv("NWIIU_NX_DRAW_VIS"))) {
        d->vis = std::make_unique<nwii::nx::drawvis::Census>();
        nwii::nx::log("nxvis: draw census on (NWIIU_NX_DRAW_VIS=profile, counters only, %u draws per submit)",
                      nwii::nx::drawvis::kMaxDraws);
    }
    const bool want_census = nwii::nx::predcensus::enabled_from_env(std::getenv("NWIIU_NX_PRED_CENSUS"));
    const bool want_variants = nwii::nx::predcensus::enabled_from_env(std::getenv("NWIIU_NX_PRED_VARIANTS"));
    auto meta_text = [&](const char* key, const char* file, const char** from) {
        std::string text;
        *from = "none";
        if (const auto* pk = nwii::runtime::nxpak::global()) {
            text = nwii::runtime::nxpak::pack_text(*pk, key);
            if (!text.empty()) *from = "pack";
        }
        if (text.empty()) {
            if (FILE* f = std::fopen((d->dksh_dir + "/" + file).c_str(), "rb")) {
                char buf[16384];
                for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
                std::fclose(f);
                if (!text.empty()) *from = "loose";
            }
        }
        return text;
    };
    if (want_census || want_variants) {
        // nxpredgate: one table for the census and the variants (pack entry meta/pred_table, else the loose
        // <dksh dir>/pred_table.tsv), parsed before either (best35: census + variants left the variants without it)
        const char* table_from = nullptr;
        const char* list_from = "none";
        const std::string table_text =
            meta_text(nwii::runtime::nxpak::kPredTableKey, nwii::runtime::nxpak::kPredTableFile, &table_from);
        const std::string list_text =
            want_variants
                ? meta_text(nwii::runtime::nxpak::kPredVariantsKey, nwii::runtime::nxpak::kPredVariantsFile, &list_from)
                : std::string();
        auto st = nwii::nx::predcensus::setup(want_census, want_variants, table_text, list_text);
        d->pred_table = std::move(st.table);
        d->pred_variants = std::move(st.variants);
        d->pred_on = st.census;
        d->predv_on = st.variants_on;
        d->predv_lo = st.lo;
        d->predv_hi = st.hi;
        if (want_variants && !d->predv_on)  // featlog
            nwii::runtime::feat::ignore("NWIIU_NX_PRED_VARIANTS", st.range_ok ? "variants off: list/table missing"
                                                                              : "variants off: window too wide");
        if (want_variants)
            nwii::nx::log("nxpred: variants %s (NWIIU_NX_PRED_VARIANTS), list %s: %zu shaders, %zu lines, %zu bad; "
                          "table %s: %zu shaders; window %u..%u%s",
                          d->predv_on ? "on" : "OFF", list_from, d->pred_variants.by_hash.size(),
                          d->pred_variants.lines, d->pred_variants.bad, table_from, d->pred_table.by_hash.size(),
                          st.lo, st.hi, st.range_ok ? "" : " (too wide)");
        if (want_census)
            nwii::nx::log("nxpred: census on (NWIIU_NX_PRED_CENSUS), table %s: %zu shaders, %zu lines, %zu bad, %zu "
                          "over 64",
                          table_from, d->pred_table.by_hash.size(), d->pred_table.lines, d->pred_table.bad,
                          d->pred_table.over);
    }
    if (nwii::nx::gpupass::enabled_from_env(std::getenv("NWIIU_NX_GPU_PASS"))) {
        d->pass_mem = d->host.allocate(d->dev, 4096u * 32u, 32);
        if (d->pass_mem && d->pass_mem.cpu()) {
            std::memset(d->pass_mem.cpu(), 0, d->pass_mem.size);
            d->pass_slots = 4096;
            nwii::nx::log("nxgpu: per-pass GPU timestamps on (NWIIU_NX_GPU_PASS, %u slots)", d->pass_slots);
        }
    }
    nwii::nx::log("nxspeed2: async submit depth=%u (NWIIU_NX_ASYNC_SUBMIT, 0 = wait idle per submit)", d->ring.depth());
    g_device = d;
    nwii::nx::log("nxgpu: deko3d SDL_GPU device up; DKSH dir %s", d->dksh_dir.c_str());
    return d;
}

void SDL_DestroyGPUDevice(SDL_GPUDevice* device) {
    NX_LOCK;
    if (!device) return;
    {
        const nwii::nx::selfbench::GpuWait timed;  // nxbench
        dkQueueWaitIdle(device->queue);
    }
    device->ring.all_idle(retire_cmdbuf);
    run_deferred(device);
    // Process exit follows; the memblocks go with the process.
}

const char* SDL_GetGPUDeviceDriver(SDL_GPUDevice*) { return "deko3d"; }

SDL_PropertiesID SDL_GetGPUDeviceProperties(SDL_GPUDevice* device) {
    if (!device) return 0;
    if (!device->props) device->props = SDL_CreateProperties();
    return device->props;
}

// nxpic: kBc* bit of a BCn format (0 = not BC), for the NWIIU_NX_BC_FORMATS diagnostic mask (nx/bc_mask.h).
static uint32_t bc_bit(SDL_GPUTextureFormat f) {
    using namespace nwii::nx::bcmask;
    switch (f) {
    case SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM: case SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB: return kBc1;
    case SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM: case SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM_SRGB: return kBc2;
    case SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM: case SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB: return kBc3;
    case SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM: return kBc4;
    case SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM: return kBc5;
    case SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM: case SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB: return kBc7;
    default: return 0;
    }
}

bool SDL_GPUTextureSupportsFormat(SDL_GPUDevice*, SDL_GPUTextureFormat format, SDL_GPUTextureType type,
                                  SDL_GPUTextureUsageFlags usage) {
    const auto f = dkmap::format(format);
    if (f.dk == DkImageFormat_None) return false;
    static const uint32_t bc_mask = nwii::nx::bcmask::parse(std::getenv("NWIIU_NX_BC_FORMATS"));
    if (!nwii::nx::bcmask::allowed(bc_mask, bc_bit(format))) return false;
    if (type == SDL_GPU_TEXTURETYPE_CUBE_ARRAY) return false;
    const uint32_t caps = dkImageFormatGetFlags(f.dk);
    if ((usage & (SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) &&
        !(caps & DkImageFlags_UsageRender))
        return false;
    if ((usage & SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET) && (!f.depth || type == SDL_GPU_TEXTURETYPE_3D)) return false;
    return true;
}

bool SDL_WaitForGPUIdle(SDL_GPUDevice* device) {
    NX_LOCK;
    {
        const nwii::nx::selfbench::GpuWait timed;  // nxbench
        dkQueueWaitIdle(device->queue);
    }
    ++device->stats.idle_waits;
    device->ring.all_idle(retire_cmdbuf);
    run_deferred(device);
    return true;
}

// ---------------------------------------------------------------- resources
SDL_GPUTexture* SDL_CreateGPUTexture(SDL_GPUDevice* d, const SDL_GPUTextureCreateInfo* info) {
    NX_LOCK;
    auto* t = new SDL_GPUTexture;
    t->info = *info;
    t->fmt = dkmap::format(info->format);
    if (t->fmt.dk == DkImageFormat_None) {
        set_error("nx: texture format %d unsupported", int(info->format));
        delete t;
        return nullptr;
    }
    const uint32_t caps = dkImageFormatGetFlags(t->fmt.dk);
    uint32_t flags = DkImageFlags_BlockLinear;
    if (info->usage & (SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET))
        flags |= DkImageFlags_UsageRender;
    if ((caps & DkImageFlags_Usage2DEngine) && info->type != SDL_GPU_TEXTURETYPE_3D && t->fmt.block_dim == 1 &&
        !t->fmt.depth)
        flags |= DkImageFlags_Usage2DEngine;  // mip generation (BlitImage)
    flags &= caps | DkImageFlags_PitchLinear | DkImageFlags_CustomTileSize | DkImageFlags_HwCompression;
    // nxpic (nx/tile_pick.h): a level-0 GOB block height the Maxwell per-level rule keeps, so the copy engine and
    // every sampler (console, Ryujinx) agree; deko3d's 1.5x pick gives 2 GOBs to 6-8 block rows (BC menu stripes).
    static const bool tile_clamp = nwii::nx::tile::enabled_from_env(std::getenv("NWIIU_NX_TILE_CLAMP"));
    const bool tile_2d = info->type != SDL_GPU_TEXTURETYPE_3D;
    if (tile_clamp && tile_2d) flags |= DkImageFlags_CustomTileSize;
    t->dk_flags = flags;
    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, d->dev);
    if (tile_clamp && tile_2d)
        maker.tileSize = DkTileSize(nwii::nx::tile::pick_log2(dkmap::row_count(t->fmt, info->height)));
    maker.type = dkmap::image_type(info->type);
    maker.flags = flags;
    maker.format = t->fmt.dk;
    maker.dimensions[0] = info->width;
    maker.dimensions[1] = info->height;
    maker.dimensions[2] = info->type == SDL_GPU_TEXTURETYPE_2D ? 1 : info->layer_count_or_depth;
    if (info->type == SDL_GPU_TEXTURETYPE_CUBE) maker.dimensions[2] = 6;
    maker.mipLevels = std::max<uint32_t>(1, info->num_levels);
    dkImageLayoutInitialize(&t->layout, &maker);
    const uint64_t size = dkImageLayoutGetSize(&t->layout);
    const uint32_t align = dkImageLayoutGetAlignment(&t->layout);
    t->mem = d->images.allocate(d->dev, size, align);
    t->desc = d->image_ids.acquire();
    if (!t->mem || t->desc < 0) {
        set_error("nx: out of image memory/descriptors (%llu bytes, pool %llu MiB)",
                  static_cast<unsigned long long>(size), static_cast<unsigned long long>(d->images.reserved() >> 20));
        if (t->mem) d->images.release(t->mem);
        d->image_ids.release(t->desc);
        delete t;
        return nullptr;
    }
    dkImageInitialize(&t->image, &t->layout, t->mem.block->mem, uint32_t(t->mem.offset));
    write_image_descriptor(d, t);
    ++d->stats.textures;
    return t;
}

// nxrswview: a second descriptor of `base` with a view swizzle. Release it with SDL_ReleaseGPUTexture, before the
// base. Only ever bound for sampling.
extern "C++" SDL_GPUTexture* nx_gpu_swizzle_view(SDL_GPUDevice* d, SDL_GPUTexture* base, const uint8_t swizzle[4]) {
    NX_LOCK;
    if (!d || !base) return nullptr;
    auto* t = new SDL_GPUTexture{};
    t->info = base->info;
    t->fmt = base->fmt;
    t->layout = base->layout;
    t->image = base->image;
    t->dk_flags = base->dk_flags;
    t->desc = d->image_ids.acquire();
    if (t->desc < 0) {
        delete t;
        return nullptr;
    }
    write_image_descriptor(d, t, swizzle);
    ++d->stats.textures;
    return t;
}

void SDL_ReleaseGPUTexture(SDL_GPUDevice* d, SDL_GPUTexture* t) {
    NX_LOCK;
    if (!t) return;
    --d->stats.textures;
    d->ring.defer([d, t] { release_texture_now(d, t); });
    run_deferred(d);
}

SDL_GPUSampler* SDL_CreateGPUSampler(SDL_GPUDevice* d, const SDL_GPUSamplerCreateInfo* info) {
    NX_LOCK;
    auto* s = new SDL_GPUSampler;
    s->desc = d->sampler_ids.acquire();
    if (s->desc < 0) {
        set_error("nx: out of sampler descriptors");
        delete s;
        return nullptr;
    }
    s->aniso = uint8_t(nwii::nx::gpupass::aniso_slot(info->enable_anisotropy ? info->max_anisotropy : 1.0f));
    g_live_aniso[s->aniso].fetch_add(1, std::memory_order_relaxed);
    const DkSampler ds = dkmap::sampler(*info);
    DkSamplerDescriptor desc;
    dkSamplerDescriptorInitialize(&desc, &ds);
    std::memcpy(d->sampler_desc.cpu() + size_t(s->desc) * sizeof desc, &desc, sizeof desc);
    return s;
}

void SDL_ReleaseGPUSampler(SDL_GPUDevice* d, SDL_GPUSampler* s) {
    NX_LOCK;
    if (!s) return;
    g_live_aniso[s->aniso].fetch_sub(1, std::memory_order_relaxed);
    d->ring.defer([d, s] {
        d->sampler_ids.release(s->desc);
        delete s;
    });
    run_deferred(d);
}

SDL_GPUBuffer* SDL_CreateGPUBuffer(SDL_GPUDevice* d, const SDL_GPUBufferCreateInfo* info) {
    NX_LOCK;
    auto* b = new SDL_GPUBuffer;
    b->size = info->size;
    b->mem = d->buffers.allocate(d->dev, std::max<uint32_t>(info->size, 4), 256);
    if (!b->mem) {
        set_error("nx: out of buffer memory");
        delete b;
        return nullptr;
    }
    return b;
}

void SDL_ReleaseGPUBuffer(SDL_GPUDevice* d, SDL_GPUBuffer* b) {
    NX_LOCK;
    if (!b) return;
    d->ring.defer([d, b] {
        d->buffers.release(b->mem);
        delete b;
    });
    run_deferred(d);
}

SDL_GPUTransferBuffer* SDL_CreateGPUTransferBuffer(SDL_GPUDevice* d, const SDL_GPUTransferBufferCreateInfo* info) {
    NX_LOCK;
    auto* t = new SDL_GPUTransferBuffer;
    t->size = info->size;
    t->download = info->usage == SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    t->cached = g_xfer_mode == 2 || (g_xfer_mode == 1 && !t->download);
    t->mem = xpool(d, t).allocate(d->dev, std::max<uint32_t>(info->size, 4), 256);
    if (!t->mem) {
        set_error("nx: out of transfer memory");
        delete t;
        return nullptr;
    }
    d->live_transfers.push_back(t);
    return t;
}

void SDL_ReleaseGPUTransferBuffer(SDL_GPUDevice* d, SDL_GPUTransferBuffer* t) {
    NX_LOCK;
    if (!t) return;
    if (auto it = std::find(d->live_transfers.begin(), d->live_transfers.end(), t); it != d->live_transfers.end()) {
        *it = d->live_transfers.back();
        d->live_transfers.pop_back();
    }
    d->ring.defer([d, t] {
        xpool(d, t).release(t->mem);
        for (auto& sp : t->spares) xpool(d, t).release(sp.mem);
        delete t;
    });
    run_deferred(d);
}

void* SDL_MapGPUTransferBuffer(SDL_GPUDevice* d, SDL_GPUTransferBuffer* t, bool cycle) {
    NX_LOCK;
    const bool pending = !d->ring.done(t->last_serial);  // async: a submit in flight still uses the bytes
    if (cycle && !t->referenced && pending) {
        // nxspeed2: submitted copies still read the bytes: swap in an idle spare (or a new one, up to the cap).
        using nwii::nx::submit::SpareChoice;
        auto choice = nwii::nx::submit::choose_spare(t->spares, [d](uint64_t s) { return d->ring.done(s); });
        if (choice.kind == SpareChoice::wait_oldest) {
            ++d->stats.map_waits;
            wait_serial(d, t->spares[choice.index].serial);
            choice.kind = SpareChoice::reuse;
        }
        if (choice.kind == SpareChoice::reuse) {
            std::swap(t->mem, t->spares[choice.index].mem);
            t->spares[choice.index].serial = t->last_serial;
        } else {
            Alloc fresh = xpool(d, t).allocate(d->dev, std::max<uint32_t>(t->size, 4), 256);
            if (!fresh) {
                set_error("nx: out of transfer memory (cycle)");
                return nullptr;
            }
            t->spares.push_back({t->mem, t->last_serial});
            t->mem = fresh;
            ++d->stats.cycle_allocs;
        }
        t->last_serial = 0;
    } else if (cycle && (t->referenced || pending)) {
        // Recorded copies still read the old bytes: give the buffer fresh memory (SDL cycling).
        Alloc old = t->mem;
        const bool cached = t->cached;
        d->ring.defer([d, old, cached] { (cached ? d->host_cached : d->host).release(old); });
        t->mem = xpool(d, t).allocate(d->dev, std::max<uint32_t>(t->size, 4), 256);
        t->referenced = false;
        t->last_serial = 0;
        if (!t->mem) {
            set_error("nx: out of transfer memory (cycle)");
            return nullptr;
        }
    } else if (pending) {
        // nxspeed2: the CPU needs these bytes (download) or overwrites them (upload): wait for that submit only.
        ++d->stats.map_waits;
        wait_serial(d, t->last_serial);
    }
    if (g_xfer_mode == 2 && t->cached && t->download)  // nxxfer: GPU wrote these bytes: drop stale cache lines (clean+invalidate)
        dkMemBlockFlushCpuCache(t->mem.block->mem, uint32_t(t->mem.offset), uint32_t(t->mem.size));
    return t->mem.cpu();
}

void SDL_UnmapGPUTransferBuffer(SDL_GPUDevice*, SDL_GPUTransferBuffer*) {}

// ---------------------------------------------------------------- shaders / pipelines
// nxprewarm (default off): NWIIU_NX_SHADER_PREFETCH=1 hashes the SPIR-V and reads the packed DKSH BEFORE the global
// lock (SDL_CreateGPUShader from the prewarm threads), so the SD read of one worker no longer blocks the others' pipeline
// creation; the lock only covers the code allocation + dkShaderInitialize. NWIIU_NX_PREWARM_STATS=1 logs the lock wait /
// hold, the unlocked prefetch time and the pack reader counters ("nxprewarm:" lines).
namespace {
const bool g_shader_prefetch = nx_env_on("NWIIU_NX_SHADER_PREFETCH");
const bool g_prewarm_stats = nx_env_on("NWIIU_NX_PREWARM_STATS");
struct PrewarmStats {
    std::atomic<uint64_t> calls{0}, lock_wait_us{0}, lock_hold_us{0}, prefetch_us{0}, prefetched{0}, dup{0};
};
PrewarmStats g_pws;
struct ShaderPrefetch {  // the packed DKSH read ahead of the lock (whole entry decoded, control + code)
    bool have = false;
    uint64_t hash = 0, key = 0;
    std::vector<uint8_t> file;
    size_t total = 0;
};
uint64_t pws_us() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch()).count());
}
}  // namespace

static uint64_t shader_key_of(uint64_t hash, int kind) {
    return hash ^ (kind == 0 ? 0 : kind == 1 ? 0x9e3779b97f4a7c15ull : 0xc2b2ae3d27d4eb4full);
}

// kind: 0 vertex, 1 fragment, 2 compute. The DKSH is <fnv1a64(SPIR-V)>.<vert|frag|comp>.dksh.
// nxpredgate item 1: the variant DKSH of a fragment shader (<hex>.p<bits>.frag.dksh, pack or loose). A variant
// that does not load is left out: its vector keeps the generic shader.
static void load_variants(SDL_GPUDevice* d, SDL_GPUShader* s, const char* hex) {
    const auto* list = d->pred_variants.find(s->hash);
    if (list == nullptr) return;
    for (const auto& item : *list) {
        if (item.bits.size() != s->preds->size()) continue;  // table and list disagree: never guess
        const std::string path = d->dksh_dir + "/" + hex + ".p" + item.bits + ".frag.dksh";
        std::vector<uint8_t> file;
        if (!dg_read(path, file) && !nwii::runtime::nxpak::read_path(path, file)) {  // nxdgather override first
            if (FILE* f = std::fopen(path.c_str(), "rb")) {
                std::fseek(f, 0, SEEK_END);
                file.resize(size_t(std::ftell(f)));
                std::fseek(f, 0, SEEK_SET);
                if (std::fread(file.data(), 1, file.size(), f) != file.size()) file.clear();
                std::fclose(f);
            }
        }
        uint32_t h[6] = {};
        if (file.size() < sizeof h) continue;
        std::memcpy(h, file.data(), sizeof h);  // magic, header_sz, control_sz, code_sz, ...
        if (uint64_t(h[2]) + h[3] > file.size()) continue;
        SDL_GPUShader::Variant v;
        v.vec = item.vec;
        v.code = d->code.allocate(d->dev, h[3], DK_SHADER_CODE_ALIGNMENT);
        if (!v.code) continue;
        std::memcpy(v.code.cpu(), file.data() + h[2], h[3]);
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, v.code.block->mem, uint32_t(v.code.offset));
        maker.control = file.data();
        maker.programId = 0;
        dkShaderInitialize(&v.shader, &maker);
        if (!dkShaderIsValid(&v.shader)) {
            d->code.release(v.code);
            continue;
        }
        s->variants.push_back(std::move(v));
        ++d->predv_loaded;
    }
}

// nxalphafold: variant_path / variant_key given = load that DKSH under that cache key instead (no miss dump).
static SDL_GPUShader* load_shader(SDL_GPUDevice* d, const uint8_t* code, size_t code_size, int kind,
                                  ShaderPrefetch* pre = nullptr, const std::string* variant_path = nullptr,
                                  uint64_t variant_key = 0) {
    const bool vertex = kind == 0;
    if (code_size == 0) {
        ++d->stats.shader_misses;
        set_error("nx: empty SPIR-V (GLSL not compiled offline yet, see sdmc:/switch/<title>/logs/glsl)");
        return nullptr;
    }
    const uint64_t hash = pre ? pre->hash : dkmap::code_hash({code, code_size});
    const uint64_t key = variant_path ? variant_key : shader_key_of(hash, kind);
    if (auto it = d->shaders.find(key); it != d->shaders.end()) {
        ++it->second->refs;
        if (pre) g_pws.dup.fetch_add(1, std::memory_order_relaxed);
        return it->second;
    }
    char hex[17];
    dkmap::hex16(hash, hex);
    const char* stage = kind == 0 ? "vert" : kind == 1 ? "frag" : "comp";
    const std::string path = variant_path ? *variant_path : d->dksh_dir + "/" + hex + "." + stage + ".dksh";
    // nxpak: shaders.nxpak next to the DKSH folder (nxpak.h). Raw entries are read by range straight into the deko3d
    // code block; zstd entries are decoded into `file`. A missing pack / key falls back to the loose file below.
    namespace pk = nwii::runtime::nxpak;
    const pk::Reader* pak = pk::global();
    const pk::Entry* pe = nullptr;
    const bool prefetched = pre != nullptr && pre->have;
    // nxdgather fetch arm: a DKSH named in NWIIU_NX_DG_DIR wins over the pack and the prefetch
    std::vector<uint8_t> dg_file;
    const bool dg_hit = dg_read(path, dg_file);
    if (dg_hit) {
        // loaded below like a loose / zstd file
    } else if (prefetched) {
        // read ahead of the lock: whole decoded entry, handled like a zstd / loose file below
    } else if (pak) {
        const std::string k = pak->key_for(path);
        if (!k.empty()) pe = pak->find(k);
        if (!pe) pak->note_miss();
    }
    std::vector<uint8_t> file;       // whole DKSH (loose / zstd) or just header+control (raw pack entry)
    size_t total = 0;                // full DKSH size
    bool raw_pack = false;
    if (dg_hit) {
        file = std::move(dg_file);
        total = file.size();
    } else if (prefetched) {
        file = std::move(pre->file);
        total = pre->total;
    } else if (pe) {
        raw_pack = pk::Reader::is_raw(*pe);
        total = pe->raw_len;
        if (raw_pack) {
            uint32_t h[6] = {};
            if (total < sizeof h || !pak->read_range(*pe, 0, sizeof h, reinterpret_cast<uint8_t*>(h)) ||
                h[2] > total) {
                set_error("nx: bad packed DKSH %s", path.c_str());
                return nullptr;
            }
            file.resize(h[2]);  // control section
            if (!pak->read_range(*pe, 0, file.size(), file.data())) {
                set_error("nx: short packed DKSH %s", path.c_str());
                return nullptr;
            }
        } else if (!pak->read(*pe, file)) {
            set_error("nx: damaged packed DKSH %s", path.c_str());
            return nullptr;
        }
    } else {
        // nxshade: time every loose open; on a failure log errno + the raw FS Result and retry once (first hardware
        // run: files present on the FAT32 card failed fopen, see platform/switch/include/nx/file_diag.h).
        const uint64_t t0 = armGetSystemTick();
        FILE* f = std::fopen(path.c_str(), "rb");
        const int open_errno = f ? 0 : errno;
        if (!f) {
            svcSleepThread(2'000'000);
            f = std::fopen(path.c_str(), "rb");
            if (f) ++d->dksh_opens.retries_ok;
        }
        const uint64_t open_us = armTicksToNs(armGetSystemTick() - t0) / 1000;
        if (d->dksh_opens.note(open_us, f != nullptr))
            nwii::nx::log("nxgpu: slow DKSH open %llu us (%s, slow #%llu, opens=%llu mean=%llu us max=%llu us)",
                          static_cast<unsigned long long>(open_us), f ? "ok" : "failed",
                          static_cast<unsigned long long>(d->dksh_opens.slow),
                          static_cast<unsigned long long>(d->dksh_opens.opens),
                          static_cast<unsigned long long>(d->dksh_opens.mean_us()),
                          static_cast<unsigned long long>(d->dksh_opens.max_us));
        if (f && open_errno != 0)
            nwii::nx::log("nxgpu: DKSH %s opened on the retry (first errno %d)", path.c_str(), open_errno);
        if (!f && d->dksh_opens.fails <= 20) {
            char res[40] = "n/a";
            if (FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc")) {
                char fp[FS_MAX_PATH];
                std::snprintf(fp, sizeof fp, "%s", filediag::device_path(path.c_str()));
                FsFile ff;
                const Result rc = fsFsOpenFile(fs, fp, FsOpenMode_Read, &ff);
                if (R_SUCCEEDED(rc)) {
                    fsFileClose(&ff);
                    std::snprintf(res, sizeof res, "fsFsOpenFile OK");
                } else {
                    filediag::format_result(rc, res, sizeof res);
                }
            }
            struct stat st{};
            const int sr = ::stat(path.c_str(), &st);
            nwii::nx::log("nxgpu: DKSH open failed %s errno=%d (%s) retry errno=%d fs=%s stat=%d size=%lld",
                          path.c_str(), open_errno, std::strerror(open_errno), errno, res, sr,
                          sr == 0 ? static_cast<long long>(st.st_size) : -1LL);
        }
        if (!f && variant_path) {  // nxalphafold: the caller falls back to the plain DKSH
            set_error("nx: no DKSH variant %s", path.c_str());
            return nullptr;
        }
        if (!f) {
            ++d->stats.shader_misses;
            if (d->missing_dumped.insert(key).second) {
                char spv[96];
                std::snprintf(spv, sizeof spv, "sdmc:/nxport/spv/%s.%s.spv", hex, stage);
                if (FILE* o = std::fopen(spv, "wb")) {
                    std::fwrite(code, 1, code_size, o);
                    std::fclose(o);
                }
                if (d->stats.shader_misses <= 20 || d->stats.shader_misses % 100 == 0)
                    nwii::nx::log("nxgpu: no DKSH %s (miss %llu), SPIR-V dumped", path.c_str(),
                                  static_cast<unsigned long long>(d->stats.shader_misses));
            }
            set_error("nx: no DKSH for %s.%s", hex, stage);
            return nullptr;
        }
        std::fseek(f, 0, SEEK_END);
        file.resize(size_t(std::ftell(f)));
        std::fseek(f, 0, SEEK_SET);
        const size_t got = std::fread(file.data(), 1, file.size(), f);
        std::fclose(f);
        if (got != file.size()) {
            set_error("nx: short DKSH %s", path.c_str());
            return nullptr;
        }
        total = file.size();
    }
    struct DkshHeader {
        uint32_t magic, header_sz, control_sz, code_sz, programs_off, num_programs;
    } hdr{};
    if (file.size() < sizeof hdr) {
        set_error("nx: short DKSH %s", path.c_str());
        return nullptr;
    }
    std::memcpy(&hdr, file.data(), sizeof hdr);
    if (hdr.control_sz + uint64_t(hdr.code_sz) > total) {
        set_error("nx: bad DKSH %s", path.c_str());
        return nullptr;
    }
    if (const auto info = nwii::runtime::dksh::parse(file.data(), file.size());
        info.ok && info.scratch > d->queue_scratch) {
        nwii::nx::log("nxgpu: DKSH %s asks %u B scratch per warp, queue has %u", path.c_str(), info.scratch,
                      d->queue_scratch);
    }
    auto* s = new SDL_GPUShader;
    s->stage = kind == 0 ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
    s->key = key;
    s->hash = hash;
    if ((d->pred_on || d->predv_on) && kind == 1) s->preds = d->pred_table.find(hash);
    if (g_hw_alpha && kind == 1) s->alpha = d->alpha_table.find(hash);  // nxhwalpha
    s->code = d->code.allocate(d->dev, hdr.code_sz, DK_SHADER_CODE_ALIGNMENT);
    if (!s->code) {
        delete s;
        set_error("nx: out of code memory");
        return nullptr;
    }
    if (raw_pack) {
        // no extra copy, no decode: the code section goes from the pack file into the GPU-visible block
        if (!pak->read_range(*pe, hdr.control_sz, hdr.code_sz, static_cast<uint8_t*>(s->code.cpu()))) {
            d->code.release(s->code);
            delete s;
            set_error("nx: short packed DKSH code %s", path.c_str());
            return nullptr;
        }
    } else {
        std::memcpy(s->code.cpu(), file.data() + hdr.control_sz, hdr.code_sz);
    }
    DkShaderMaker maker;
    dkShaderMakerDefaults(&maker, s->code.block->mem, uint32_t(s->code.offset));
    maker.control = file.data();
    maker.programId = 0;
    dkShaderInitialize(&s->shader, &maker);
    if (!dkShaderIsValid(&s->shader)) {
        d->code.release(s->code);
        delete s;
        set_error("nx: invalid DKSH %s", path.c_str());
        return nullptr;
    }
    if (d->predv_on && kind == 1 && s->preds != nullptr) load_variants(d, s, hex);
    d->shaders[key] = s;
    ++d->stats.shaders_loaded;
    if (d->stats.shaders_loaded % 500 == 0) {
        const auto st = pak ? pak->stats() : pk::Reader::Stats{};
        nwii::nx::log("nxpak: shaders_loaded=%llu pack hits=%llu misses=%llu bytes=%llu loose_opens=%llu fails=%llu "
                      "retry_ok=%llu mean=%llu us max=%llu us",
                      static_cast<unsigned long long>(d->stats.shaders_loaded), static_cast<unsigned long long>(st.hits),
                      static_cast<unsigned long long>(st.misses), static_cast<unsigned long long>(st.bytes),
                      static_cast<unsigned long long>(d->dksh_opens.opens),
                      static_cast<unsigned long long>(d->dksh_opens.fails),
                      static_cast<unsigned long long>(d->dksh_opens.retries_ok),
                      static_cast<unsigned long long>(d->dksh_opens.mean_us()),
                      static_cast<unsigned long long>(d->dksh_opens.max_us));
    }
    return s;
}

static void pws_log(const char* why) {
    const auto st = nwii::runtime::nxpak::global() ? nwii::runtime::nxpak::global()->stats()
                                                  : nwii::runtime::nxpak::Reader::Stats{};
    nwii::nx::log("nxprewarm: %s calls=%llu prefetched=%llu dup=%llu lock_wait_ms=%llu lock_hold_ms=%llu prefetch_ms=%llu "
                  "pack reads=%llu read_ms=%llu read_max_ms=%llu reader_wait_ms=%llu bytes=%llu",
                  why, static_cast<unsigned long long>(g_pws.calls.load()),
                  static_cast<unsigned long long>(g_pws.prefetched.load()), static_cast<unsigned long long>(g_pws.dup.load()),
                  static_cast<unsigned long long>(g_pws.lock_wait_us.load() / 1000),
                  static_cast<unsigned long long>(g_pws.lock_hold_us.load() / 1000),
                  static_cast<unsigned long long>(g_pws.prefetch_us.load() / 1000),
                  static_cast<unsigned long long>(st.reads), static_cast<unsigned long long>(st.read_us / 1000),
                  static_cast<unsigned long long>(st.read_max_us / 1000),
                  static_cast<unsigned long long>(st.wait_us / 1000), static_cast<unsigned long long>(st.bytes));
}

extern "C++" void nx_sdl_gpu_prewarm_stats(const char* why) {
    if (g_prewarm_stats) pws_log(why);
}

SDL_GPUShader* SDL_CreateGPUShader(SDL_GPUDevice* d, const SDL_GPUShaderCreateInfo* info) {
    const int kind = info->stage == SDL_GPU_SHADERSTAGE_VERTEX ? 0 : 1;
    if (!g_shader_prefetch && !g_prewarm_stats) {
        NX_LOCK;
        return load_shader(d, info->code, info->code_size, kind);
    }
    ShaderPrefetch pre;
    const uint64_t t0 = pws_us();
    if (g_shader_prefetch && info->code_size != 0) {
        pre.hash = dkmap::code_hash({info->code, info->code_size});
        pre.key = shader_key_of(pre.hash, kind);
        bool known;
        {
            NX_LOCK;
            known = d->shaders.count(pre.key) != 0;
        }
        namespace pk = nwii::runtime::nxpak;
        if (!known) {
            if (const pk::Reader* pak = pk::global()) {
                char hex[17];
                dkmap::hex16(pre.hash, hex);
                const std::string path = d->dksh_dir + "/" + hex + "." + (kind == 0 ? "vert" : "frag") + ".dksh";
                const std::string k = pak->key_for(path);
                if (const pk::Entry* pe = k.empty() ? nullptr : pak->find(k)) {
                    if (pak->read(*pe, pre.file)) {
                        pre.total = pe->raw_len;
                        pre.have = true;
                        g_pws.prefetched.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        }
    }
    const uint64_t t1 = pws_us();
    g_pws.prefetch_us.fetch_add(t1 - t0, std::memory_order_relaxed);
    NX_LOCK;
    const uint64_t t2 = pws_us();
    SDL_GPUShader* s = load_shader(d, info->code, info->code_size, kind, pre.hash != 0 ? &pre : nullptr);
    const uint64_t t3 = pws_us();
    g_pws.lock_wait_us.fetch_add(t2 - t1, std::memory_order_relaxed);
    g_pws.lock_hold_us.fetch_add(t3 - t2, std::memory_order_relaxed);
    if (g_prewarm_stats && g_pws.calls.fetch_add(1, std::memory_order_relaxed) % 2000 == 1999) pws_log("progress");
    return s;
}

// nxalphafold NWIIU_NX_ALPHA_FOLD (wiiu_gpu.h NWIIU_NX_SHADER_VARIANT_API): the fragment shader in its `af` variant,
// <hash>.af.frag.dksh (nx_dksh_build --alpha-fold), where <hash> names the unchanged SPIR-V. Pack loaded: only the
// pack is asked (a miss never opens the card). Missing or unloadable variant: the plain DKSH, counted, never an error.
extern "C++" SDL_GPUShader* nx_gpu_create_shader_variant(SDL_GPUDevice* d, const SDL_GPUShaderCreateInfo* info, const char* variant) {
    NX_LOCK;
    namespace af = nwii::runtime::nxaf;
    const int kind = info->stage == SDL_GPU_SHADERSTAGE_VERTEX ? 0 : 1;
    if (kind != 1 || variant == nullptr || std::strcmp(variant, "af") != 0 || info->code_size == 0)
        return load_shader(d, info->code, info->code_size, kind);
    const uint64_t hash = dkmap::code_hash({info->code, info->code_size});
    const uint64_t plain_key = shader_key_of(hash, 1), vkey = af::variant_key(plain_key);
    if (auto it = d->shaders.find(vkey); it != d->shaders.end()) {
        ++it->second->refs;
        return it->second;
    }
    char hex[17];
    dkmap::hex16(hash, hex);
    const std::string path = af::variant_path(d->dksh_dir, hex, "frag");
    namespace pk = nwii::runtime::nxpak;
    const pk::Reader* pak = pk::global();
    const auto src = d->af.resolve(
        plain_key, path, pak != nullptr,
        [&](const std::string& p) {
            const std::string k = pak->key_for(p);
            return !k.empty() && pak->find(k) != nullptr;
        },
        [](const std::string& p) {
            struct stat st{};
            return ::stat(p.c_str(), &st) == 0;
        });
    SDL_GPUShader* s = nullptr;
    if (src != af::Resolver::Source::plain) {
        s = load_shader(d, info->code, info->code_size, 1, nullptr, &path, vkey);
        if (!s) d->af.note_failed(plain_key);
    }
    const auto st = d->af.stats();
    static uint64_t last_n = 0;  // under NX_LOCK
    if (const uint64_t n = st.found + st.missing + st.failed;
        n != last_n && (last_n = n, n <= 4 || (n & (n - 1)) == 0 || n % 512 == 0))
        nwii::nx::log("nxaf: variants found=%llu missing=%llu failed=%llu (last %s %s)",
                      static_cast<unsigned long long>(st.found), static_cast<unsigned long long>(st.missing),
                      static_cast<unsigned long long>(st.failed), hex, s ? "variant" : "plain");
    return s ? s : load_shader(d, info->code, info->code_size, 1);
}

void SDL_ReleaseGPUShader(SDL_GPUDevice*, SDL_GPUShader* s) {
    NX_LOCK;
    // Shaders stay resident by hash (pipelines keep using the same code); the cache owns them.
    if (s) --s->refs;
}

SDL_GPUGraphicsPipeline* SDL_CreateGPUGraphicsPipeline(SDL_GPUDevice* d, const SDL_GPUGraphicsPipelineCreateInfo* info) {
    nwii::runtime::cnt::add(nwii::runtime::cnt::k_pipe_create);  // nxcnt
    NX_LOCK;
    if (!info->vertex_shader || !info->fragment_shader) {
        ++d->stats.pipelines_failed;
        set_error("nx: pipeline without shaders");
        return nullptr;
    }
    auto* p = new SDL_GPUGraphicsPipeline;
    p->vs = info->vertex_shader;
    p->fs = info->fragment_shader;
    ++p->vs->refs;
    ++p->fs->refs;
    p->prim = dkmap::primitive(info->primitive_type);
    const auto& r = info->rasterizer_state;
    dkRasterizerStateDefaults(&p->raster);
    p->raster.cullMode = dkmap::cull(r.cull_mode);
    static const bool invert_front = env_flag("NWIIU_NX_FLIP_FRONT");
    p->raster.frontFace = dkmap::front_face(r.front_face, invert_front);
    p->raster.polygonModeFront = p->raster.polygonModeBack =
        r.fill_mode == SDL_GPU_FILLMODE_LINE ? DkPolygonMode_Line : DkPolygonMode_Fill;
    p->raster.depthClampEnable = r.enable_depth_clip ? 0 : 1;
    p->raster.depthBiasEnableMask = r.enable_depth_bias ? DkPolygonFlag_All : 0;
    p->depth_bias = r.enable_depth_bias;
    p->bias_constant = r.depth_bias_constant_factor;
    p->bias_clamp = r.depth_bias_clamp;
    p->bias_slope = r.depth_bias_slope_factor;

    dkColorStateDefaults(&p->color);
    dkColorWriteStateDefaults(&p->color_write);
    p->num_targets = std::min<uint32_t>(info->target_info.num_color_targets, DK_MAX_RENDER_TARGETS);
    for (uint32_t i = 0; i < p->num_targets; ++i) {
        const auto& b = info->target_info.color_target_descriptions[i].blend_state;
        dkColorStateSetBlendEnable(&p->color, i, b.enable_blend);
        dkColorWriteStateSetMask(&p->color_write, i, dkmap::color_mask(b));
        p->blend[i] = dkmap::blend_state(b);
    }

    const auto& z = info->depth_stencil_state;
    dkDepthStencilStateDefaults(&p->ds);
    p->ds.depthTestEnable = z.enable_depth_test;
    p->ds.depthWriteEnable = z.enable_depth_write;
    p->ds.depthCompareOp = dkmap::compare(z.compare_op);
    p->ds.stencilTestEnable = z.enable_stencil_test;
    p->ds.stencilFrontFailOp = dkmap::stencil(z.front_stencil_state.fail_op);
    p->ds.stencilFrontPassOp = dkmap::stencil(z.front_stencil_state.pass_op);
    p->ds.stencilFrontDepthFailOp = dkmap::stencil(z.front_stencil_state.depth_fail_op);
    p->ds.stencilFrontCompareOp = dkmap::compare(z.front_stencil_state.compare_op);
    p->ds.stencilBackFailOp = dkmap::stencil(z.back_stencil_state.fail_op);
    p->ds.stencilBackPassOp = dkmap::stencil(z.back_stencil_state.pass_op);
    p->ds.stencilBackDepthFailOp = dkmap::stencil(z.back_stencil_state.depth_fail_op);
    p->ds.stencilBackCompareOp = dkmap::compare(z.back_stencil_state.compare_op);
    p->stencil_compare_mask = z.compare_mask;
    p->stencil_write_mask = z.write_mask;
    if (!info->target_info.has_depth_stencil_target) {
        p->ds.depthTestEnable = 0;
        p->ds.depthWriteEnable = 0;
        p->ds.stencilTestEnable = 0;
    }

    static const float prepass_units = [] {
        const char* value = std::getenv("NWIIU_NX_PREPASS_UNITS");
        if (!value) return 0.0f;
        char* end = nullptr;
        long units = std::strtol(value, &end, 10);
        return end != value && !*end && units > 0 && units <= 32 ? float(units) : 0.0f;
    }();
    if (prepass_units && dkmap::masked_prepass(*info)) {
        p->raster.depthBiasEnableMask = DkPolygonFlag_All;
        p->depth_bias = true;
        p->bias_constant = prepass_units;
        p->bias_clamp = p->bias_slope = 0.0f;
    }

    {
        nwii::nx::drawvis::DeadIn dead;  // nxvis
        dead.targets = p->num_targets;
        dead.color_masks = p->color_write.masks;
        dead.depth_target = info->target_info.has_depth_stencil_target;
        dead.depth_test = p->ds.depthTestEnable;
        dead.depth_write = p->ds.depthWriteEnable;
        dead.stencil_test = p->ds.stencilTestEnable;
        dead.stencil_write_mask = p->stencil_write_mask;
        const DkStencilOp ops[6] = {p->ds.stencilFrontFailOp, p->ds.stencilFrontPassOp,
                                    p->ds.stencilFrontDepthFailOp, p->ds.stencilBackFailOp,
                                    p->ds.stencilBackPassOp, p->ds.stencilBackDepthFailOp};
        for (const DkStencilOp op : ops) dead.stencil_ops_keep &= op == DkStencilOp_Keep;
        dead.cull_both = p->raster.cullMode == DkFace_FrontAndBack;
        dead.triangles = p->prim == DkPrimitive_Triangles || p->prim == DkPrimitive_TriangleStrip ||
                         p->prim == DkPrimitive_TriangleFan;
        dead.raster_off = !p->raster.rasterizerEnable;
        p->vis_dead = nwii::nx::drawvis::dead_state(dead);
    }

    const auto& vi = info->vertex_input_state;
    uint32_t max_slot = 0;
    for (uint32_t i = 0; i < vi.num_vertex_buffers; ++i) max_slot = std::max(max_slot, vi.vertex_buffer_descriptions[i].slot + 1);
    p->buffers.assign(max_slot, DkVtxBufferState{0, 0});
    for (uint32_t i = 0; i < vi.num_vertex_buffers; ++i) {
        const auto& b = vi.vertex_buffer_descriptions[i];
        p->buffers[b.slot].stride = b.pitch;
        p->buffers[b.slot].divisor = b.input_rate == SDL_GPU_VERTEXINPUTRATE_INSTANCE ? std::max<uint32_t>(1, b.instance_step_rate) : 0;
    }
    uint32_t max_loc = 0;
    for (uint32_t i = 0; i < vi.num_vertex_attributes; ++i) max_loc = std::max(max_loc, vi.vertex_attributes[i].location + 1);
    DkVtxAttribState unused{};
    unused.bufferId = 0;
    unused.isFixed = 1;
    unused.offset = 0;
    unused.size = DkVtxAttribSize_1x32;
    unused.type = DkVtxAttribType_Float;
    p->attribs.assign(max_loc, unused);
    for (uint32_t i = 0; i < vi.num_vertex_attributes; ++i) {
        const auto& a = vi.vertex_attributes[i];
        const auto vf = dkmap::vertex_format(a.format);
        if (vf.type == DkVtxAttribType_None || a.offset >= (1u << 14)) {
            ++d->stats.pipelines_failed;
            set_error("nx: vertex attribute format %d / offset %u unsupported", int(a.format), a.offset);
            --p->vs->refs;
            --p->fs->refs;
            delete p;
            return nullptr;
        }
        DkVtxAttribState s{};
        s.bufferId = a.buffer_slot;
        s.isFixed = 0;
        s.offset = a.offset;
        s.size = vf.size;
        s.type = vf.type;
        s.isBgra = 0;
        p->attribs[a.location] = s;
    }
    ++d->stats.pipelines;
    return p;
}

void SDL_ReleaseGPUGraphicsPipeline(SDL_GPUDevice* d, SDL_GPUGraphicsPipeline* p) {
    NX_LOCK;
    if (!p) return;
    d->ring.defer([p] {
        --p->vs->refs;
        --p->fs->refs;
        delete p;
    });
    run_deferred(d);
}

SDL_GPUComputePipeline* SDL_CreateGPUComputePipeline(SDL_GPUDevice* d, const SDL_GPUComputePipelineCreateInfo* info) {
    nwii::runtime::cnt::add(nwii::runtime::cnt::k_pipe_create);  // nxcnt
    NX_LOCK;
    if (info->code_size == 0 || info->format != SDL_GPU_SHADERFORMAT_SPIRV) {
        set_error("nx: compute pipeline needs SPIR-V");
        return nullptr;
    }
    SDL_GPUShader* sh = load_shader(d, info->code, info->code_size, 2);
    if (!sh) return nullptr;
    auto* p = new SDL_GPUComputePipeline;
    p->shader = sh;
    return p;
}
void SDL_ReleaseGPUComputePipeline(SDL_GPUDevice*, SDL_GPUComputePipeline* p) {
    NX_LOCK;
    delete p;  // the DKSH stays resident in the shader cache, as for graphics pipelines
}

// ---------------------------------------------------------------- command buffers
// nxhwalpha: before a draw, bind the pipeline's colour state with the alpha func of the pushed `at` (and the ref)
// when they differ from what this command buffer has bound (nx/hw_alpha.h before_draw).
static void hw_alpha_draw(SDL_GPUCommandBuffer* cb) {
    struct Gpu {
        SDL_GPUCommandBuffer* cb;
        void bind_color(uint32_t op) {
            DkColorState c = cb->pipeline->color;
            c.alphaCompareOp = DkCompareOp(op);
            dkCmdBufBindColorState(cb->cmd, &c);
            cb->st_shadow.forget(nwii::nx::stateshadow::kColor);  // nxdrawfast: not the pipeline's block any more
        }
        void set_ref(float r) { dkCmdBufSetAlphaRef(cb->cmd, r); }
    } gpu{cb};
    const SDL_GPUShader* fs = cb->pipeline->fs;
    nwii::nx::hwalpha::before_draw(cb->alpha_t, g_hw_alpha_verify ? &cb->alpha_c : nullptr, fs ? fs->alpha : nullptr,
                                   cb->fs0_cpu, cb->fs0_size, gpu);
}

// nxhwalpha: a fresh command buffer has bound nothing; verify: sum its counters, one `nxhwalpha:` line per 1024
// acquires (deltas). Caller holds the shim lock.
static void hw_alpha_acquire(SDL_GPUDevice* d, SDL_GPUCommandBuffer* cb) {
    cb->fs0_cpu = nullptr;
    cb->fs0_size = 0;
    cb->alpha_t.reset();
    if (!g_hw_alpha_verify) return;
    auto& t = d->alpha_total;
    const auto& c = cb->alpha_c;
    for (int i = 0; i < 9; ++i) t.draws_by_op[i] += c.draws_by_op[i];
    t.color_binds += c.color_binds;
    t.ref_sets += c.ref_sets;
    t.native += c.native;
    t.at_reads += c.at_reads;
    cb->alpha_c = {};
    static uint64_t acquires = 0;
    if (++acquires % 1024 != 0) return;
    auto& l = d->alpha_logged;
    auto dv = [&](uint64_t a, uint64_t b) { return static_cast<unsigned long long>(a - b); };
    nwii::nx::log("nxhwalpha: acquires=%llu draws notab=%llu never=%llu less=%llu equal=%llu lequal=%llu greater=%llu "
                  "notequal=%llu gequal=%llu always=%llu color_binds=%llu ref_changes=%llu hwalpha_native=%llu "
                  "at_reads=%llu",
                  static_cast<unsigned long long>(acquires), dv(t.draws_by_op[0], l.draws_by_op[0]),
                  dv(t.draws_by_op[1], l.draws_by_op[1]), dv(t.draws_by_op[2], l.draws_by_op[2]),
                  dv(t.draws_by_op[3], l.draws_by_op[3]), dv(t.draws_by_op[4], l.draws_by_op[4]),
                  dv(t.draws_by_op[5], l.draws_by_op[5]), dv(t.draws_by_op[6], l.draws_by_op[6]),
                  dv(t.draws_by_op[7], l.draws_by_op[7]), dv(t.draws_by_op[8], l.draws_by_op[8]),
                  dv(t.color_binds, l.color_binds), dv(t.ref_sets, l.ref_sets), dv(t.native, l.native),
                  dv(t.at_reads, l.at_reads));
    l = t;
}

// ---------------------------------------------------------------- nxlive49 shader override / inject / draws dump
namespace {
namespace so = nwii::nx::shovr;
uint32_t g_ovr_seen = 0;                      // under NX_LOCK (acquire)
std::shared_ptr<const so::Table> g_ovr_snap;  // under NX_LOCK
std::atomic<uint64_t> g_dump_present{0};      // present count whose command buffers are dumped (0 = off)
std::mutex g_dump_mu;
std::vector<so::DrawRec> g_dump_recs;
std::atomic<uint32_t> g_dump_passes{0};
constexpr size_t kDumpMax = 16384;
struct OvrStats {
    std::atomic<uint64_t> binds{0}, skipped_draws{0}, base_ok{0}, base_missing{0}, inj_ok{0}, inj_bad{0}, plain{0};
};
OvrStats g_ovst;
std::unique_ptr<nwii::runtime::nxpak::Reader> g_alt_pak;  // NWIIU_NX_SHADER_ALT=<file>.nxpak (under NX_LOCK)
int g_alt_state = 0;                                     // 0 undecided, 1 pack, 2 folder, -1 none
std::string g_alt_dir;

void ovr_acquire(SDL_GPUCommandBuffer* cb) {
    so::Store& st = so::store();
    if (const uint32_t g = st.gen(); g != g_ovr_seen) [[unlikely]] {
        g_ovr_snap = st.snapshot();
        g_ovr_seen = g;
        nwii::nx::log("nxlive: shader overrides now %zu", g_ovr_snap ? g_ovr_snap->size() : size_t{0});
    }
    cb->ovr = g_ovr_snap;
    cb->ovr_skip = false;
    cb->fs_override = nullptr;
    cb->fsv = 0;
    const uint64_t dp = g_dump_present.load(std::memory_order_relaxed);
    cb->dump = dp != 0 && nx_sdl_presents() + 1 == dp;  // the buffers that end in present dp
}

// DKSH bytes -> a DkShader in the device's code memory. Caller holds NX_LOCK.
bool dksh_init(SDL_GPUDevice* d, const std::vector<uint8_t>& file, DkShader& out, Alloc& code) {
    uint32_t h[6] = {};
    if (file.size() < sizeof h) return false;
    std::memcpy(h, file.data(), sizeof h);
    if (h[0] != so::kDkshMagic || uint64_t{h[2]} + h[3] > file.size()) return false;
    code = d->code.allocate(d->dev, h[3], DK_SHADER_CODE_ALIGNMENT);
    if (!code) return false;
    std::memcpy(code.cpu(), file.data() + h[2], h[3]);
    DkShaderMaker maker;
    dkShaderMakerDefaults(&maker, code.block->mem, uint32_t(code.offset));
    maker.control = file.data();
    maker.programId = 0;
    dkShaderInitialize(&out, &maker);
    if (!dkShaderIsValid(&out)) {
        d->code.release(code);
        code = {};
        return false;
    }
    return true;
}

bool slurp_file(const std::string& path, std::vector<uint8_t>& out) {
    out.clear();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t buf[16384];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) out.insert(out.end(), buf, buf + n);
    std::fclose(f);
    return !out.empty();
}

// stock DKSH of `name` (<hex>.<stage>.dksh) from NWIIU_NX_SHADER_ALT
bool alt_read(SDL_GPUDevice* d, const std::string& name, std::vector<uint8_t>& out) {
    if (g_alt_state == 0) {
        const char* v = std::getenv("NWIIU_NX_SHADER_ALT");
        g_alt_state = -1;
        if (v && v[0]) {
            const std::string p = v;
            if (p.size() > 6 && p.compare(p.size() - 6, 6, ".nxpak") == 0) {
                g_alt_pak = nwii::runtime::nxpak::Reader::open(p);
                if (g_alt_pak) g_alt_state = 1;
            } else {
                g_alt_dir = p;
                g_alt_state = 2;
            }
        }
        nwii::nx::log("nxlive: NWIIU_NX_SHADER_ALT=%s -> %s", v ? v : "(unset)",
                      g_alt_state == 1 ? "pack" : g_alt_state == 2 ? "folder" : "none (SHADER base = plain)");
    }
    if (g_alt_state == 2) return slurp_file(g_alt_dir + "/" + name, out);
    if (g_alt_state != 1) return false;
    const std::string sub = d->dksh_dir.substr(d->dksh_dir.find_last_of('/') + 1);
    for (const std::string& dir : {sub, std::string("dksh_cg"), std::string("dksh_fc"), std::string("dksh")}) {
        if (const auto* e = g_alt_pak->find(dir + "/" + name)) return g_alt_pak->read(*e, out);
    }
    return false;
}

const DkShader* alt_load(SDL_GPUDevice* d, SDL_GPUShader* s, SDL_GPUShader::Alt& a, so::Mode m, int kind,
                         const std::vector<uint8_t>* pay, uint32_t serial) {
    NX_LOCK;
    if (m == so::Mode::inject && a.state != 0 && a.serial != serial) {
        if (a.state == 1) d->code.release(a.code);  // a newer payload for this key (old one unused from here)
        a = SDL_GPUShader::Alt{};
    }
    if (a.state == 0) {
        char hex[17];
        dkmap::hex16(s->hash, hex);
        const std::string name = std::string(hex) + (kind == 0 ? ".vert" : ".frag") + ".dksh";
        std::vector<uint8_t> file;
        bool have = false;
        if (m == so::Mode::inject) {
            if (pay) file = *pay, have = true;
        } else if (m == so::Mode::base) {
            have = alt_read(d, name, file);
        } else {  // plain: the pack's (or loose) plain DKSH of this hash
            have = nwii::runtime::nxpak::read_path(d->dksh_dir + "/" + name, file) ||
                   slurp_file(d->dksh_dir + "/" + name, file);
        }
        a.state = have && dksh_init(d, file, a.shader, a.code) ? 1 : -1;
        a.serial = serial;
        nwii::nx::log("nxlive: shader %s %s -> %s", name.c_str(), so::mode_name(m), a.state == 1 ? "loaded" : "NOT loaded");
    }
    return a.state == 1 ? &a.shader : nullptr;
}

// The plain DkShader of a fragment shader object: itself, or (alpha-fold variant object) the plain one of its hash.
const DkShader* plain_of(SDL_GPUDevice* d, SDL_GPUShader* s, int kind) {
    if (s->key == shader_key_of(s->hash, kind)) return &s->shader;
    {
        NX_LOCK;
        if (auto it = d->shaders.find(shader_key_of(s->hash, kind)); it != d->shaders.end()) return &it->second->shader;
    }
    return alt_load(d, s, s->alt_plain, so::Mode::plain, kind, nullptr, 0);
}

// Pipeline bind with overrides: replaces shaders[] entries, sets skip / fs_override / fsv.
void ovr_bind(SDL_GPUCommandBuffer* cb, SDL_GPUGraphicsPipeline* p, const DkShader* shaders[2]) {
    SDL_GPUDevice* d = cb->device;
    const so::Table& t = *cb->ovr;
    cb->ovr_skip = false;
    cb->fs_override = nullptr;
    cb->fsv = (p->fs && p->fs->key != shader_key_of(p->fs->hash, 1)) ? 2 : 0;
    g_ovst.binds.fetch_add(1, std::memory_order_relaxed);
    SDL_GPUShader* st[2] = {p->vs, p->fs};
    for (int k = 0; k < 2; ++k) {
        if (!st[k]) continue;
        const std::vector<uint8_t>* pay = nullptr;
        uint32_t serial = 0;
        const so::Mode m = t.find(st[k]->hash, k, &pay, &serial);
        if (m == so::Mode::none) continue;
        if (m == so::Mode::off) {
            cb->ovr_skip = true;
            cb->fsv = 4;
            continue;
        }
        const DkShader* rep = nullptr;
        if (m == so::Mode::inject) {
            rep = alt_load(d, st[k], st[k]->alt_inj, m, k, pay, serial);
            (rep ? g_ovst.inj_ok : g_ovst.inj_bad).fetch_add(1, std::memory_order_relaxed);
        } else if (m == so::Mode::base) {
            rep = alt_load(d, st[k], st[k]->alt_base, m, k, nullptr, 0);
            (rep ? g_ovst.base_ok : g_ovst.base_missing).fetch_add(1, std::memory_order_relaxed);
        }
        if (!rep) {  // plain, or base / inject that did not load
            if (k == 0) continue;  // vertex: no variants, the bound one is the plain one
            rep = plain_of(d, st[k], k);
            g_ovst.plain.fetch_add(1, std::memory_order_relaxed);
        }
        if (!rep) continue;
        shaders[k] = rep;
        if (k == 1) {
            cb->fs_override = rep;
            if (cb->fsv != 4) cb->fsv = m == so::Mode::plain ? 0 : 3;
        }
    }
}

void dump_draw(SDL_GPUCommandBuffer* cb, bool indexed, uint32_t count, uint32_t inst) {
    so::DrawRec r = cb->dpass;
    const SDL_GPUGraphicsPipeline* p = cb->pipeline;
    r.vs = p->vs ? p->vs->hash : 0;
    r.fs = p->fs ? p->fs->hash : 0;
    r.fsv = cb->fsv;
    if (r.fsv == 0 && !cb->fs_override && p->fs && cb->bound_fs != &p->fs->shader) r.fsv = 1;  // predicate variant
    r.prim = uint8_t(p->prim);
    r.indexed = indexed;
    r.count = count;
    r.inst = inst;
    r.hwalpha = p->fs && p->fs->alpha != nullptr;
    r.blend = (p->color.blendEnableMask & 1u) != 0;
    std::lock_guard<std::mutex> l(g_dump_mu);
    if (g_dump_recs.size() < kDumpMax) g_dump_recs.push_back(r);
}
}  // namespace

// Server side (nx_absrv.cpp): arm a dump of the command buffers of present `n`, take the records.
extern "C++" void nx_gpu_dump_arm(uint64_t present) {
    {
        std::lock_guard<std::mutex> l(g_dump_mu);
        g_dump_recs.clear();
    }
    g_dump_passes.store(0, std::memory_order_relaxed);
    g_dump_present.store(present, std::memory_order_relaxed);
}
extern "C++" std::vector<nwii::nx::shovr::DrawRec> nx_gpu_dump_take() {
    g_dump_present.store(0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> l(g_dump_mu);
    return std::move(g_dump_recs);
}
extern "C++" std::string nx_gpu_ovr_stats() {
    char b[256];
    std::snprintf(b, sizeof b, "binds=%llu skipped_draws=%llu base_ok=%llu base_missing=%llu inject_ok=%llu inject_bad=%llu plain=%llu",
                  (unsigned long long)g_ovst.binds.load(), (unsigned long long)g_ovst.skipped_draws.load(),
                  (unsigned long long)g_ovst.base_ok.load(), (unsigned long long)g_ovst.base_missing.load(),
                  (unsigned long long)g_ovst.inj_ok.load(), (unsigned long long)g_ovst.inj_bad.load(),
                  (unsigned long long)g_ovst.plain.load());
    return b;
}

SDL_GPUCommandBuffer* SDL_AcquireGPUCommandBuffer(SDL_GPUDevice* d) {
    NX_LOCK;
    SDL_GPUCommandBuffer* cb;
    if (!d->idle_cmdbufs.empty()) {
        cb = d->idle_cmdbufs.back();
        d->idle_cmdbufs.pop_back();
    } else if (d->ring.async() && d->ring.in_flight() != 0 &&
               d->ring.poll(cmdbuf_signalled, retire_cmdbuf) != 0) {  // nxspeed2: recycle a finished one first
        cb = d->idle_cmdbufs.back();
        d->idle_cmdbufs.pop_back();
    } else {
        cb = new SDL_GPUCommandBuffer;
        cb->device = d;
        DkCmdBufMaker maker;
        dkCmdBufMakerDefaults(&maker, d->dev);
        maker.userData = cb;
        maker.cbAddMem = cmd_add_mem;
        cb->cmd = dkCmdBufCreate(&maker);
        d->all_cmdbufs.push_back(cb);
    }
    // nxlive49: frame boundary for the gpu live words (one relaxed load when nothing was SET)
    g_lv_watch.poll(nwii::runtime::livew::Dom::gpu, [] {
        g_lv = live_gpu_read();
        nwii::nx::log("nxlive: gpu words bind_shadow=%d uniform_skip=%d uniform_hash=%d sparse_nohash=%d state_reuse=%d "
                      "uniform_reuse=%d dd_sref=%d stencil_reset=%d",
                      g_lv.bind_shadow, g_lv.uniform_skip, g_lv.uniform_hash, g_lv.sparse_nohash, g_lv.state_reuse,
                      int(g_lv.ureuse), g_lv.dd_sref, g_lv.stencil_reset);
    });
    cb->lv = g_lv;
    ovr_acquire(cb);
    cb->cmd_used = 0;
    cb->uniform_index = 0;
    cb->uniform_cursor = 0;
    std::fill(cb->uniform_used.begin(), cb->uniform_used.end(), 0u);
    if (g_zero_ring) {  // nxrcpu2: this buffer's fence has passed (or it was never submitted): zero what it wrote
        const uint64_t z = cb->uni_dirty.clear(cb->uniform_mem.size(), [cb](uint32_t chunk, uint32_t off, uint32_t len) {
            std::memset(cb->uniform_mem[chunk].cpu() + off, 0, len);
        });
        g_zring.zeroed.fetch_add(z, std::memory_order_relaxed);
    }
    if (const uint64_t n = g_zring.acquires.fetch_add(1, std::memory_order_relaxed) + 1; n % 4096 == 0)
        nwii::nx::log("nxrcpu2: zring on=%d acquires=%llu zeroed_kb=%llu hole_skipped_kb=%llu pad_skipped_kb=%llu "
                      "hole_written_kb=%llu fresh_chunks=%llu",
                      g_zero_ring ? 1 : 0, (unsigned long long)n, (unsigned long long)(g_zring.zeroed.load() >> 10),
                      (unsigned long long)(g_zring.hole_skipped.load() >> 10),
                      (unsigned long long)(g_zring.pad_skipped.load() >> 10),
                      (unsigned long long)(g_zring.hole_written.load() >> 10),
                      (unsigned long long)g_zring.fresh_chunks.load());
    if (const uint64_t n = g_zring.acquires.load(std::memory_order_relaxed); n % 1024 == 0)
        nwii::nx::log("nxL1A: uni acquires=%llu plain=%llu plain_skip=%llu sparse=%llu sparse_skip=%llu "
                      "sparse_unhashed=%llu nohash=%d zring=%d",
                      (unsigned long long)n, (unsigned long long)g_unipush.plain.load(),
                      (unsigned long long)g_unipush.plain_skip.load(), (unsigned long long)g_unipush.sparse.load(),
                      (unsigned long long)g_unipush.sparse_skip.load(),
                      (unsigned long long)g_unipush.sparse_unhashed.load(), cb->lv.sparse_nohash ? 1 : 0,
                      g_zero_ring ? 1 : 0);
    if (const uint64_t n = g_zring.acquires.load(std::memory_order_relaxed);
        n % 1024 == 0 && (g_cmd_cached || cb->lv.state_reuse || cb->lv.ureuse != nwii::nx::ureuse::Mode::off || g_uniform_cached ||
                          g_xfer_mode != 0))
        nwii::nx::log("nxdrawfast: acquires=%llu state_reuse=%d skips=%llu binds=%llu uniform_reuse=%d hits=%llu "
                      "miss=%llu saved_kb=%llu checked=%llu bad=%llu cmd_cached=%d cmd_flush_kb=%llu flushes=%llu "
                      "uniform_cached=%d xfer_cached=%d",
                      (unsigned long long)n, cb->lv.state_reuse ? 1 : 0, (unsigned long long)g_dfast.state_skips.load(),
                      (unsigned long long)g_dfast.state_binds.load(), int(cb->lv.ureuse),
                      (unsigned long long)g_dfast.reuse_hits.load(), (unsigned long long)g_dfast.reuse_miss.load(),
                      (unsigned long long)(g_dfast.reuse_bytes_saved.load() >> 10),
                      (unsigned long long)g_dfast.reuse_checked.load(), (unsigned long long)g_dfast.reuse_bad.load(),
                      g_cmd_cached ? 1 : 0, (unsigned long long)(g_dfast.cmd_flush_bytes.load() >> 10),
                      (unsigned long long)g_dfast.cmd_flushes.load(), g_uniform_cached ? 1 : 0, g_xfer_mode);
    cb->pipeline = nullptr;
    cb->in_pass = false;
    cb->in_compute = false;
    cb->stencil_ref = 0;
    cb->shadow.reset();
    cb->uni_shadow.reset();
    const auto& plan = nwii::nx::trial::plan();
    const char test = plan.length ? plan.at(nwii::nx::trial::ordinal.load(std::memory_order_acquire)) : '-';
    if (test != '-') {
        cb->lv.bind_shadow = test == 'B';
        cb->lv.uniform_skip = test == 'U';
    }
    cb->uni_hash.reset();
    cb->st_shadow.reset();  // nxdrawfast
    cb->bound_vs = nullptr;
    cb->ureuse.clear();     // nxdrawfast: the ring starts over
    cb->owner.store(std::this_thread::get_id(), std::memory_order_relaxed);
    for (auto& s : cb->ubo)
        for (auto& u : s) u = {};
    cb->transfers.clear();
    cb->draws = 0;
    cb->pass_recs.clear();
    cb->cur_pass = -1;
    if (d->vis) {
        if (!cb->vis) {
            auto v = std::make_unique<VisRec>();
            v->mem = d->host.allocate(d->dev, nwii::nx::drawvis::kBlockBytes, 32);
            if (v->mem && v->mem.cpu()) cb->vis = std::move(v);
        }
        if (cb->vis) {
            cb->vis->block.reset();
            cb->vis->state = {};
            cb->vis->passes.clear();
            cb->vis->cur = -1;
        }
    }
    if (g_hw_alpha) hw_alpha_acquire(d, cb);
    ++d->open_cmdbufs;
    cmd_add_mem(cb, cb->cmd, kCmdChunk);
    if (d->busy_slots != 0) {  // nxsync NWIIU_NX_GPU_BUSY: top-of-pipe timestamp at the start of the buffer
        if (cb->busy_slot < 0 && d->busy_next < d->busy_slots) cb->busy_slot = int(d->busy_next++);
        if (cb->busy_slot >= 0)
            dkCmdBufReportCounter(cb->cmd, DkCounter_TimestampPipelineTop,
                                  d->busy_mem.gpu() + uint64_t(cb->busy_slot) * 32);
    }
    dkCmdBufBindImageDescriptorSet(cb->cmd, d->image_desc.gpu(), kImageDescriptors);
    dkCmdBufBindSamplerDescriptorSet(cb->cmd, d->sampler_desc.gpu(), kSamplerDescriptors);
    return cb;
}

// Returns the submit's serial (SDL fences wait for it).
static uint64_t finish(SDL_GPUCommandBuffer* cb) {
    SDL_GPUDevice* d = cb->device;
    if (g_uniform_cached && !cb->uniform_mem.empty()) {  // nxrender R2c: CPU-cached uniform chunks to memory first
        const size_t last = std::min(cb->uniform_index, cb->uniform_mem.size() - 1);
        cb->uniform_used[last] = std::max(cb->uniform_used[last], cb->uniform_index < cb->uniform_mem.size()
                                                                     ? cb->uniform_cursor : 0u);
        for (size_t i = 0; i <= last; ++i) {
            const Alloc& a = cb->uniform_mem[i];
            if (cb->uniform_used[i] != 0)
                dkMemBlockFlushCpuCache(a.block->mem, uint32_t(a.offset), cb->uniform_used[i]);
            cb->uniform_used[i] = 0;
        }
    }
    if (d->busy_slots != 0 && cb->busy_slot >= 0) {  // nxsync NWIIU_NX_GPU_BUSY: end-of-pipe timestamp
        dkCmdBufReportCounter(cb->cmd, DkCounter_Timestamp, d->busy_mem.gpu() + uint64_t(cb->busy_slot) * 32 + 16);
        cb->busy_armed = true;
    }
    if (cb->xfer.pending() != 0) {  // nxxfer: CPU-cached upload ranges to memory before the GPU reads them
        const uint64_t bytes = cb->xfer.flush([](uintptr_t key, uint32_t off, uint32_t len) {
            dkMemBlockFlushCpuCache(reinterpret_cast<Block*>(key)->mem, off, len);
        });
        d->stats.xfer_flush_bytes += bytes;
        ++d->stats.xfer_flushes;
    }
    const DkCmdList list = dkCmdBufFinishList(cb->cmd);
    if (g_cmd_cached) {  // nxdrawfast NWIIU_NX_CMD_CACHED: the command words to memory before the GPU fetches them
        for (size_t i = 0; i < cb->cmd_used && i < cb->cmd_mem.size(); ++i) {
            const Alloc& a = cb->cmd_mem[i];
            dkMemBlockFlushCpuCache(a.block->mem, uint32_t(a.offset), uint32_t(a.size));
            g_dfast.cmd_flush_bytes.fetch_add(a.size, std::memory_order_relaxed);
        }
        g_dfast.cmd_flushes.fetch_add(1, std::memory_order_relaxed);
    }
    dkQueueSubmitCommands(d->queue, list);
    const bool async = d->ring.async();
    if (async) dkQueueSignalFence(d->queue, &cb->fence, true);  // flush: the CPU may read results after the fence
    dkQueueFlush(d->queue);
    const uint64_t serial = d->ring.push(cb);
    for (auto* t : cb->transfers) {
        t->referenced = false;
        t->last_serial = serial;
    }
    d->stats.draws += cb->draws;
    ++d->stats.submits;
    --d->open_cmdbufs;
    if (!async) {
        {
            const nwii::nx::selfbench::GpuWait timed;  // nxbench
            dkQueueWaitIdle(d->queue);
        }
        ++d->stats.idle_waits;
        d->ring.all_idle(retire_cmdbuf);
    } else {
        d->ring.throttle(cmdbuf_wait, retire_cmdbuf);  // at most NWIIU_NX_ASYNC_SUBMIT in flight
    }
    d->stats.fence_waits = d->ring.blocking_waits();
    d->stats.inflight_max = d->ring.max_in_flight();
    const bool error = dkQueueIsInErrorState(d->queue);
    run_deferred(d);
    if (error) {
        static bool logged = false;
        if (!logged) nwii::nx::log("nxgpu: QUEUE ERROR STATE after submit %llu",
                                   static_cast<unsigned long long>(d->stats.submits));
        logged = true;
        ++d->stats.queue_errors;
    }
    return serial;
}

bool SDL_SubmitGPUCommandBuffer(SDL_GPUCommandBuffer* cb) {
    NX_LOCK;
    finish(cb);
    return true;
}

SDL_GPUFence* SDL_SubmitGPUCommandBufferAndAcquireFence(SDL_GPUCommandBuffer* cb) {
    NX_LOCK;
    auto* f = new SDL_GPUFence;
    f->serial = finish(cb);
    return f;
}

bool SDL_CancelGPUCommandBuffer(SDL_GPUCommandBuffer* cb) {
    NX_LOCK;
    dkCmdBufClear(cb->cmd);
    for (auto* t : cb->transfers) t->referenced = false;
    cb->xfer.clear();
    --cb->device->open_cmdbufs;
    cb->device->idle_cmdbufs.push_back(cb);
    run_deferred(cb->device);
    return true;
}

bool SDL_QueryGPUFence(SDL_GPUDevice* d, SDL_GPUFence* f) {
    NX_LOCK;
    if (!f || d->ring.done(f->serial)) return true;
    run_deferred(d);  // polls the in-flight fences
    return d->ring.done(f->serial);
}
bool SDL_WaitForGPUFences(SDL_GPUDevice* d, bool wait_all, SDL_GPUFence* const* fences, Uint32 n) {
    NX_LOCK;
    uint64_t target = 0;
    for (Uint32 i = 0; i < n; ++i) {
        if (!fences[i]) continue;
        const uint64_t s = fences[i]->serial;
        target = (wait_all || target == 0) ? std::max(target, s) : std::min(target, s);
    }
    if (target != 0 && !d->ring.done(target)) {
        ++d->stats.sdl_fence_waits;
        wait_serial(d, target);
    }
    return true;
}
void SDL_ReleaseGPUFence(SDL_GPUDevice*, SDL_GPUFence* f) { delete f; }

void SDL_PushGPUVertexUniformData(SDL_GPUCommandBuffer* cb, Uint32 slot, const void* data, Uint32 length) {
    DrawLock nx_lock_(cb);
    uniform_push(cb, 0, slot, data, length);
}
void SDL_PushGPUFragmentUniformData(SDL_GPUCommandBuffer* cb, Uint32 slot, const void* data, Uint32 length) {
    DrawLock nx_lock_(cb);
    uniform_push(cb, 1, slot, data, length);
}
void SDL_PushGPUComputeUniformData(SDL_GPUCommandBuffer* cb, Uint32 slot, const void* data, Uint32 length) {
    DrawLock nx_lock_(cb);
    uniform_push(cb, 2, slot, data, length);
}
void SDL_PushGPUDebugGroup(SDL_GPUCommandBuffer*, const char*) {}
void SDL_PopGPUDebugGroup(SDL_GPUCommandBuffer*) {}

// ---------------------------------------------------------------- render pass
// nxgpu NWIIU_NX_GPU_PASS: open a timestamped pass record (begin end-of-pipe report). Caller holds the shim lock.
static void pass_begin_ts(SDL_GPUCommandBuffer* cb, const nwii::nx::gpupass::Key& key) {
    SDL_GPUDevice* d = cb->device;
    cb->cur_pass = -1;
    if (d->pass_slots == 0) return;
    const uint32_t slot = d->pass_next++ % d->pass_slots;
    SDL_GPUCommandBuffer::PassRec pr;
    pr.slot = slot;
    pr.draws0 = cb->draws;
    pr.key = key;
    cb->pass_recs.push_back(pr);
    cb->cur_pass = int(cb->pass_recs.size()) - 1;
    dkCmdBufReportCounter(cb->cmd, DkCounter_Timestamp, d->pass_mem.gpu() + uint64_t(slot) * 32);
}
static void pass_end_ts(SDL_GPUCommandBuffer* cb) {
    if (cb->cur_pass < 0) return;
    auto& pr = cb->pass_recs[size_t(cb->cur_pass)];
    pr.draws = cb->draws - pr.draws0;
    dkCmdBufReportCounter(cb->cmd, DkCounter_Timestamp, cb->device->pass_mem.gpu() + uint64_t(pr.slot) * 32 + 16);
    cb->cur_pass = -1;
}

SDL_GPURenderPass* SDL_BeginGPURenderPass(SDL_GPUCommandBuffer* cb, const SDL_GPUColorTargetInfo* colors,
                                          Uint32 num_colors, const SDL_GPUDepthStencilTargetInfo* depth) {
    NX_LOCK;
    full_barrier(cb);
    DkImageView views[DK_MAX_RENDER_TARGETS];
    const DkImageView* view_ptrs[DK_MAX_RENDER_TARGETS];
    DkImageView depth_view;
    uint32_t w = 0, h = 0;
    num_colors = std::min<Uint32>(num_colors, DK_MAX_RENDER_TARGETS);
    for (Uint32 i = 0; i < num_colors; ++i) {
        SDL_GPUTexture* t = colors[i].texture;
        views[i] = view_of(t, colors[i].mip_level, colors[i].layer_or_depth_plane, true);
        view_ptrs[i] = &views[i];
        if (i == 0 || w == 0) {
            w = std::max<uint32_t>(1, t->info.width >> colors[i].mip_level);
            h = std::max<uint32_t>(1, t->info.height >> colors[i].mip_level);
        }
    }
    if (depth && depth->texture) {
        depth_view = view_of(depth->texture, depth->mip_level, depth->layer, true);
        if (w == 0) {
            w = std::max<uint32_t>(1, depth->texture->info.width >> depth->mip_level);
            h = std::max<uint32_t>(1, depth->texture->info.height >> depth->mip_level);
        }
    }
    dkCmdBufBindRenderTargets(cb->cmd, view_ptrs, num_colors, depth && depth->texture ? &depth_view : nullptr);
    const DkViewport vp{0, 0, float(w), float(h), 0.0f, 1.0f};
    const DkScissor sc{0, 0, w, h};
    dkCmdBufSetViewports(cb->cmd, 0, &vp, 1);
    dkCmdBufSetScissors(cb->cmd, 0, &sc, 1);
    // A clear writes every channel regardless of the last pipeline's write mask.
    DkColorWriteState all;
    dkColorWriteStateDefaults(&all);
    dkCmdBufBindColorWriteState(cb->cmd, &all);
    for (Uint32 i = 0; i < num_colors; ++i) {
        if (colors[i].load_op != SDL_GPU_LOADOP_CLEAR) continue;
        const SDL_FColor c = colors[i].clear_color;
        if (dkImageFormatGetFlags(colors[i].texture->fmt.dk) & DkImageFormatFlags_IsInt) {
            const uint32_t v[4] = {uint32_t(c.r), uint32_t(c.g), uint32_t(c.b), uint32_t(c.a)};
            dkCmdBufClearColor(cb->cmd, i, DkColorMask_RGBA, v);
        } else {
            dkCmdBufClearColorFloat(cb->cmd, i, DkColorMask_RGBA, c.r, c.g, c.b, c.a);
        }
    }
    if (depth && depth->texture) {
        const bool cd = depth->load_op == SDL_GPU_LOADOP_CLEAR;
        const bool cs = depth->texture->fmt.stencil && depth->stencil_load_op == SDL_GPU_LOADOP_CLEAR;
        if (cd || cs) {
            DkDepthStencilState ds;
            dkDepthStencilStateDefaults(&ds);  // depth write on for the clear
            dkCmdBufBindDepthStencilState(cb->cmd, &ds);
            dkCmdBufClearDepthStencil(cb->cmd, cd, depth->clear_depth, cs ? 0xFF : 0, depth->clear_stencil);
        }
    }
    if (cb->device->pass_slots != 0) {
        nwii::nx::gpupass::Key k;
        k.w = w;
        k.h = h;
        k.ncolors = uint8_t(num_colors);
        k.depth = depth && depth->texture;
        k.fmt = num_colors != 0 ? int32_t(colors[0].texture->info.format)
                                : (k.depth ? int32_t(depth->texture->info.format) : 0);
        pass_begin_ts(cb, k);
    }
    cb->in_pass = true;
    cb->pipeline = nullptr;
    if (cb->dump) [[unlikely]] {  // nxlive49 DRAWS dump: target of the draws that follow
        cb->dpass = {};
        cb->dpass.pass = g_dump_passes.fetch_add(1, std::memory_order_relaxed);
        cb->dpass.tw = w;
        cb->dpass.th = h;
        cb->dpass.ncol = uint8_t(num_colors);
        cb->dpass.depth = depth && depth->texture;
        cb->dpass.tfmt = num_colors != 0 ? int32_t(colors[0].texture->info.format)
                                         : (cb->dpass.depth ? int32_t(depth->texture->info.format) : 0);
    }
    // A fresh SDL pass starts with reference zero. The stream's BindState
    // omits SetGPUStencilReference for a first draw that wants zero, so
    // carrying the previous pass's value here can skip a masked clear.
    // kavintake: behind NWIIU_NX_STENCIL_RESET=1 (default off, nx/pass_reset.h).
    cb->stencil_ref = nwii::nx::passreset::stencil_ref_at_pass_start(cb->stencil_ref, cb->lv.stencil_reset);  // nxlive49
    cb->shadow.reset();  // nxdraw: nothing bound before this pass is assumed
    cb->st_shadow.reset();  // nxdrawfast: the pass begin bound clear state (colour write, depth-stencil)
    if (cb->lv.bind_shadow) {
        const float vpf[6] = {0, 0, float(w), float(h), 0.0f, 1.0f};
        cb->shadow.note_pass_viewport(vpf, w, h);
    }
    bind_uniforms(cb);
    if (cb->vis) {
        VisRec& v = *cb->vis;
        v.state.reset_pass();
        v.cur = -1;
        if (const int base = v.block.base(); base >= 0) {
            VisRec::Pass p;
            p.base = base;
            p.pass.frame = cb->device->vis_frame;
            p.pass.cls = {w, h,
                          num_colors != 0 ? int32_t(colors[0].texture->info.format)
                          : (depth && depth->texture) ? int32_t(depth->texture->info.format) : 0,
                          uint8_t(num_colors), depth && depth->texture};
            v.passes.push_back(std::move(p));
            v.cur = int(v.passes.size()) - 1;
            vis_report(cb, base);  // after the clears: the draws' values start here
        }
    }
    ++cb->device->stats.passes;
    return reinterpret_cast<SDL_GPURenderPass*>(cb);
}

void SDL_EndGPURenderPass(SDL_GPURenderPass* pass) {
    NX_LOCK;
    pass_end_ts(cb_of(pass));
    if (cb_of(pass)->vis) cb_of(pass)->vis->cur = -1;
    cb_of(pass)->in_pass = false;
}

void SDL_BindGPUGraphicsPipeline(SDL_GPURenderPass* pass, SDL_GPUGraphicsPipeline* p) {
    nwii::runtime::cnt::add(nwii::runtime::cnt::k_pipe_bind);  // nxcnt
    auto* cb = cb_of(pass);
    DrawLock nx_lock_(cb);
    if (cb->pipeline == p) { nwii::nx::dkcount::pipeline_skip(); return; }  // shadow: same pipeline in this pass, all its state is already bound
    cb->pipeline = p;
    if (cb->cur_pass >= 0 && p->fs && cb->pass_recs[size_t(cb->cur_pass)].key.fs == 0)  // nxgpu: first fragment shader labels the pass
        cb->pass_recs[size_t(cb->cur_pass)].key.fs = p->fs->key;
    const DkShader* shaders[2] = {&p->vs->shader, &p->fs->shader};
    if (cb->ovr) [[unlikely]] ovr_bind(cb, p, shaders);  // nxlive49 SHADER override / inject
    if (cb->lv.state_reuse) {  // nxdrawfast NWIIU_NX_STATE_REUSE: emit only the blocks that differ from the bound ones
        namespace ss = nwii::nx::stateshadow;
        auto& sh = cb->st_shadow;
        const uint64_t skips0 = sh.total_skips(), binds0 = sh.total_binds();
        // the shader pair as bound now (pred_bind may have put a fragment variant in place: bound_fs tracks it)
        const void* pair[2] = {cb->bound_vs, cb->bound_fs};
        const void* want[2] = {shaders[0], shaders[1]};
        if (!(sh.valid(ss::kShaders) && pair[0] == want[0] && pair[1] == want[1])) {
            dkCmdBufBindShaders(cb->cmd, DkStageFlag_GraphicsMask, shaders, 2);
            sh.update(ss::kShaders, want, sizeof want);
        } else {
            ++sh.skips[ss::kShaders];
        }
        cb->bound_vs = shaders[0];
        cb->bound_fs = shaders[1];
        if (sh.update(ss::kRaster, &p->raster, sizeof p->raster)) dkCmdBufBindRasterizerState(cb->cmd, &p->raster);
        if (sh.update(ss::kColor, &p->color, sizeof p->color)) dkCmdBufBindColorState(cb->cmd, &p->color);
        if (g_hw_alpha) cb->alpha_t.on_pipeline_bound();  // the bound colour state is the pipeline's (test off)
        if (sh.update(ss::kColorWrite, &p->color_write, sizeof p->color_write))
            dkCmdBufBindColorWriteState(cb->cmd, &p->color_write);
        if (p->num_targets && sh.update(ss::kBlend, p->blend, sizeof(DkBlendState) * p->num_targets))
            dkCmdBufBindBlendStates(cb->cmd, 0, p->blend, p->num_targets);
        if (sh.update(ss::kDepthStencil, &p->ds, sizeof p->ds)) dkCmdBufBindDepthStencilState(cb->cmd, &p->ds);
        if (!p->attribs.empty() &&
            sh.update(ss::kVtxAttrib, p->attribs.data(), p->attribs.size() * sizeof(DkVtxAttribState)))
            dkCmdBufBindVtxAttribState(cb->cmd, p->attribs.data(), uint32_t(p->attribs.size()));
        if (!p->buffers.empty() &&
            sh.update(ss::kVtxBuffer, p->buffers.data(), p->buffers.size() * sizeof(DkVtxBufferState)))
            dkCmdBufBindVtxBufferState(cb->cmd, p->buffers.data(), uint32_t(p->buffers.size()));
        if (p->depth_bias) {
            const float bias[3] = {p->bias_constant, p->bias_clamp, p->bias_slope};
            if (sh.update(ss::kDepthBias, bias, sizeof bias))
                dkCmdBufSetDepthBias(cb->cmd, p->bias_constant, p->bias_clamp, p->bias_slope);
        }
        const uint32_t st[3] = {p->stencil_write_mask, cb->stencil_ref, p->stencil_compare_mask};
        if (sh.update(ss::kStencil, st, sizeof st))
            dkCmdBufSetStencil(cb->cmd, DkFace_FrontAndBack, p->stencil_write_mask, cb->stencil_ref,
                               p->stencil_compare_mask);
        g_dfast.state_skips.fetch_add(sh.total_skips() - skips0, std::memory_order_relaxed);
        g_dfast.state_binds.fetch_add(sh.total_binds() - binds0, std::memory_order_relaxed);
        return;
    }
    dkCmdBufBindShaders(cb->cmd, DkStageFlag_GraphicsMask, shaders, 2);
    cb->bound_vs = shaders[0];
    cb->bound_fs = shaders[1];
    dkCmdBufBindRasterizerState(cb->cmd, &p->raster);
    dkCmdBufBindColorState(cb->cmd, &p->color);
    if (g_hw_alpha) cb->alpha_t.on_pipeline_bound();  // nxhwalpha: the pipeline's colour state has the test off
    dkCmdBufBindColorWriteState(cb->cmd, &p->color_write);
    if (p->num_targets) dkCmdBufBindBlendStates(cb->cmd, 0, p->blend, p->num_targets);
    dkCmdBufBindDepthStencilState(cb->cmd, &p->ds);
    if (!p->attribs.empty()) dkCmdBufBindVtxAttribState(cb->cmd, p->attribs.data(), uint32_t(p->attribs.size()));
    if (!p->buffers.empty()) dkCmdBufBindVtxBufferState(cb->cmd, p->buffers.data(), uint32_t(p->buffers.size()));
    if (p->depth_bias) dkCmdBufSetDepthBias(cb->cmd, p->bias_constant, p->bias_clamp, p->bias_slope);
    dkCmdBufSetStencil(cb->cmd, DkFace_FrontAndBack, p->stencil_write_mask, cb->stencil_ref, p->stencil_compare_mask);
}

void SDL_SetGPUViewport(SDL_GPURenderPass* pass, const SDL_GPUViewport* v) {
    auto* cb = cb_of(pass);
    DrawLock nx_lock_(cb);
    const DkViewport vp = dkmap::viewport(*v);
    if (cb->vis) cb->vis->state.dyn[0] = nwii::nx::uhash::hash(&vp, sizeof vp);
    if (cb->lv.bind_shadow) {
        const float f[6] = {vp.x, vp.y, vp.width, vp.height, vp.near, vp.far};
        if (!cb->shadow.viewport(f)) { nwii::nx::dkcount::counters().bind_skips.fetch_add(1, std::memory_order_relaxed); return; }
    }
    dkCmdBufSetViewports(cb->cmd, 0, &vp, 1);
}

void SDL_SetGPUScissor(SDL_GPURenderPass* pass, const SDL_Rect* r) {
    auto* cb = cb_of(pass);
    DrawLock nx_lock_(cb);
    const DkScissor sc{uint32_t(std::max(0, r->x)), uint32_t(std::max(0, r->y)), uint32_t(std::max(0, r->w)),
                       uint32_t(std::max(0, r->h))};
    if (cb->vis) cb->vis->state.dyn[1] = nwii::nx::uhash::hash(&sc, sizeof sc);
    if (cb->lv.bind_shadow && !cb->shadow.scissor(sc.x, sc.y, sc.width, sc.height)) {
        nwii::nx::dkcount::counters().bind_skips.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    dkCmdBufSetScissors(cb->cmd, 0, &sc, 1);
}

void SDL_SetGPUBlendConstants(SDL_GPURenderPass* pass, SDL_FColor c) {
    auto* cb = cb_of(pass);
    DrawLock nx_lock_(cb);
    if (cb->vis) cb->vis->state.dyn[2] = nwii::nx::uhash::hash(&c, sizeof c);
    if (cb->lv.bind_shadow) {
        const float f[4] = {c.r, c.g, c.b, c.a};
        if (!cb->shadow.blend_const(f)) { nwii::nx::dkcount::counters().bind_skips.fetch_add(1, std::memory_order_relaxed); return; }
    }
    dkCmdBufSetBlendConst(cb->cmd, c.r, c.g, c.b, c.a);
}

void SDL_SetGPUStencilReference(SDL_GPURenderPass* pass, Uint8 ref) {
    auto* cb = cb_of(pass);
    DrawLock nx_lock_(cb);
    cb->stencil_ref = ref;
    if (cb->vis) cb->vis->state.dyn[3] = ref;
    if (cb->pipeline && cb->lv.state_reuse && cb->lv.dd_sref) {  // nxdrawdirect NWIIU_NX_DD_SREF: same block as bound = nothing
        const uint32_t st[3] = {cb->pipeline->stencil_write_mask, ref, cb->pipeline->stencil_compare_mask};
        if (cb->st_shadow.update(nwii::nx::stateshadow::kStencil, st, sizeof st))
            dkCmdBufSetStencil(cb->cmd, DkFace_FrontAndBack, cb->pipeline->stencil_write_mask, ref,
                               cb->pipeline->stencil_compare_mask);
        else
            g_dfast.state_skips.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (cb->pipeline) {
        dkCmdBufSetStencil(cb->cmd, DkFace_FrontAndBack, cb->pipeline->stencil_write_mask, ref,
                           cb->pipeline->stencil_compare_mask);
        cb->st_shadow.forget(nwii::nx::stateshadow::kStencil);  // nxdrawfast
    }
}

void SDL_BindGPUVertexBuffers(SDL_GPURenderPass* pass, Uint32 first, const SDL_GPUBufferBinding* b, Uint32 n) {
    auto* cb = cb_of(pass);
    DrawLock nx_lock_(cb);
    for (Uint32 i = 0; i < n; ++i) {
        const auto* buf = b[i].buffer;
        const uint64_t addr = buf->mem.gpu() + b[i].offset;
        const uint32_t size = buf->size > b[i].offset ? buf->size - b[i].offset : 0;
        if (cb->vis && first + i < 16) cb->vis->state.vtx[first + i] = {addr, size};
        if (cb->lv.bind_shadow && !cb->shadow.vtx(first + i, addr, size)) {
            nwii::nx::dkcount::counters().bind_skips.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        dkCmdBufBindVtxBuffer(cb->cmd, first + i, addr, size);
    }
}

void SDL_BindGPUIndexBuffer(SDL_GPURenderPass* pass, const SDL_GPUBufferBinding* b, SDL_GPUIndexElementSize size) {
    auto* cb = cb_of(pass);
    DrawLock nx_lock_(cb);
    const DkIdxFormat fmt = size == SDL_GPU_INDEXELEMENTSIZE_32BIT ? DkIdxFormat_Uint32 : DkIdxFormat_Uint16;
    const uint64_t addr = b->buffer->mem.gpu() + b->offset;
    if (cb->vis) cb->vis->state.idx = addr ^ (uint64_t{fmt} << 56);
    if (cb->lv.bind_shadow && !cb->shadow.idx(uint32_t(fmt), addr)) {
        nwii::nx::dkcount::counters().bind_skips.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    dkCmdBufBindIdxBuffer(cb->cmd, fmt, addr);
}

static void bind_samplers(SDL_GPURenderPass* pass, DkStage stage, Uint32 first, const SDL_GPUTextureSamplerBinding* b,
                          Uint32 n) {
    DkResHandle handles[DK_NUM_TEXTURE_BINDINGS];
    n = std::min<Uint32>(n, DK_NUM_TEXTURE_BINDINGS);
    for (Uint32 i = 0; i < n; ++i)
        handles[i] = dkMakeTextureHandle(uint32_t(b[i].texture->desc), uint32_t(b[i].sampler->desc));
    auto* cb = cb_of(pass);
    if (cb->vis)
        for (uint32_t i = 0; i < n && first + i < 32; ++i) cb->vis->state.tex[stage == DkStage_Vertex ? 0 : 1][first + i] = handles[i];
    if (cb->lv.bind_shadow) {
        const auto w = cb->shadow.tex(stage == DkStage_Vertex ? 0 : 1, first, handles, n);
        if (w.count == 0) {
            nwii::nx::dkcount::counters().bind_skips.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        dkCmdBufBindTextures(cb->cmd, stage, w.first, handles + (w.first - first), w.count);
        return;
    }
    dkCmdBufBindTextures(cb->cmd, stage, first, handles, n);
}

void SDL_BindGPUVertexSamplers(SDL_GPURenderPass* pass, Uint32 first, const SDL_GPUTextureSamplerBinding* b, Uint32 n) {
    DrawLock nx_lock_(cb_of(pass));
    bind_samplers(pass, DkStage_Vertex, first, b, n);
}

void SDL_BindGPUFragmentSamplers(SDL_GPURenderPass* pass, Uint32 first, const SDL_GPUTextureSamplerBinding* b,
                                 Uint32 n) {
    DrawLock nx_lock_(cb_of(pass));
    bind_samplers(pass, DkStage_Fragment, first, b, n);
}

// nxpredgate NWIIU_NX_PRED_CENSUS: predicate vector of this draw's fragment shader from the bytes the GPU reads in
// fragment uniform buffer 0 (PsRegs). Counters only; the draw itself is untouched.
static void pred_note(SDL_GPUCommandBuffer* cb) {
    SDL_GPUDevice* d = cb->device;
    const SDL_GPUShader* fs = cb->pipeline ? cb->pipeline->fs : nullptr;
    std::lock_guard<std::mutex> lock(d->pred_mu);
    if (fs == nullptr || fs->preds == nullptr || fs->preds->empty()) {
        d->pred_census.note_untabled();
        return;
    }
    const auto& u = cb->ubo[1][0];
    if (!u.set || u.cpu == nullptr) {
        d->pred_census.note_no_ubo(fs->hash);
        return;
    }
    d->pred_census.note(fs->hash, unsigned(std::min<size_t>(fs->preds->size(), nwii::nx::predcensus::kMaxPreds)),
                        nwii::nx::predcensus::vector_of(*fs->preds, u.cpu, u.size));
}

// nxpredgate item 1 NWIIU_NX_PRED_VARIANTS: bind the variant of this draw's fragment shader whose predicate vector
// equals the one the pushed bytes give; otherwise (no variant, bytes not known) the generic shader.
static void pred_bind(SDL_GPUCommandBuffer* cb) {
    SDL_GPUDevice* d = cb->device;
    const SDL_GPUShader* fs = cb->pipeline->fs;
    if (fs == nullptr) return;
    const DkShader* want = &fs->shader;
    if (cb->fs_override) {  // nxlive49: an overridden fragment shader never takes a predicate variant
        want = cb->fs_override;
    } else if (!fs->variants.empty()) {
        const auto& u = cb->ubo[1][0];
        if (!u.set || u.cpu == nullptr || !cb->fs0.valid || cb->fs0.lo != d->predv_lo || cb->fs0.hi != d->predv_hi) {
            d->predv_unknown.fetch_add(1, std::memory_order_relaxed);
        } else {
            const uint64_t vec = cb->fs0.vector(*fs->preds);
            const SDL_GPUShader::Variant* hit = nullptr;
            for (const auto& v : fs->variants)
                if (v.vec == vec) { hit = &v; break; }
            if (hit) {
                want = &hit->shader;
                d->predv_hit.fetch_add(1, std::memory_order_relaxed);
                nwii::runtime::feat::use(nwii::runtime::feat::pred_variant_hits);  // featlog
            } else {
                d->predv_miss.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
    if (want != cb->bound_fs) {
        dkCmdBufBindShaders(cb->cmd, DkStageFlag_Fragment, &want, 1);
        cb->bound_fs = want;
        d->predv_binds.fetch_add(1, std::memory_order_relaxed);
    }
}

void SDL_DrawGPUIndexedPrimitives(SDL_GPURenderPass* pass, Uint32 num_indices, Uint32 num_instances, Uint32 first_index,
                                  Sint32 vertex_offset, Uint32 first_instance) {
    auto* cb = cb_of(pass);
    DrawLock nx_lock_(cb);
    if (!cb->pipeline) return;
    if (cb->ovr_skip) [[unlikely]] {  // nxlive49 SHADER override off
        g_ovst.skipped_draws.fetch_add(1, std::memory_order_relaxed);
        if (cb->dump) dump_draw(cb, true, num_indices, num_instances);
        return;
    }
    if (g_hw_alpha) hw_alpha_draw(cb);
    if (cb->device->predv_on) pred_bind(cb);
    if (cb->dump) [[unlikely]] dump_draw(cb, true, num_indices, num_instances);
    dkCmdBufDrawIndexed(cb->cmd, cb->pipeline->prim, num_indices, num_instances, first_index, vertex_offset,
                        first_instance);
    ++cb->draws;
    if (cb->vis) vis_draw(cb, {true, num_indices, num_instances, first_index, vertex_offset, first_instance});
    if (cb->device->pred_on) pred_note(cb);
}

void SDL_DrawGPUPrimitives(SDL_GPURenderPass* pass, Uint32 num_vertices, Uint32 num_instances, Uint32 first_vertex,
                           Uint32 first_instance) {
    auto* cb = cb_of(pass);
    DrawLock nx_lock_(cb);
    if (!cb->pipeline) return;
    if (cb->ovr_skip) [[unlikely]] {  // nxlive49 SHADER override off
        g_ovst.skipped_draws.fetch_add(1, std::memory_order_relaxed);
        if (cb->dump) dump_draw(cb, false, num_vertices, num_instances);
        return;
    }
    if (g_hw_alpha) hw_alpha_draw(cb);
    if (cb->device->predv_on) pred_bind(cb);
    if (cb->dump) [[unlikely]] dump_draw(cb, false, num_vertices, num_instances);
    dkCmdBufDraw(cb->cmd, cb->pipeline->prim, num_vertices, num_instances, first_vertex, first_instance);
    ++cb->draws;
    if (cb->vis) vis_draw(cb, {false, num_vertices, num_instances, first_vertex, 0, first_instance});
    if (cb->device->pred_on) pred_note(cb);
}

// ---------------------------------------------------------------- compute
// SDL_GPU compute SPIR-V sets: 0 = read-only storage, 1 = read-write storage, 2 = uniform buffers. dk_glsl maps
// storage buffer (set, binding) -> deko3d SSBO slot set*8+binding (kComputeRwBase), uniform binding N -> UBO slot N.
// Storage texture bindings are not used by this title's kernels (stream-out only) and are refused.
SDL_GPUComputePass* SDL_BeginGPUComputePass(SDL_GPUCommandBuffer* cb, const SDL_GPUStorageTextureReadWriteBinding*,
                                            Uint32 num_tex, const SDL_GPUStorageBufferReadWriteBinding* rw,
                                            Uint32 num_rw) {
    NX_LOCK;
    full_barrier(cb);
    cb->st_shadow.reset();  // nxdrawfast: graphics state is re-emitted after a compute pass
    if (num_tex != 0) set_error("nx: compute storage textures are not supported");
    for (Uint32 i = 0; i < num_rw; ++i) {
        SDL_GPUBuffer* b = rw[i].buffer;
        dkCmdBufBindStorageBuffer(cb->cmd, DkStage_Compute, kComputeRwBase + i, b->mem.gpu(), align_up32(b->size, 4));
    }
    for (uint32_t slot = 0; slot < 4; ++slot)
        if (cb->ubo[2][slot].set)
            dkCmdBufBindUniformBuffer(cb->cmd, DkStage_Compute, slot, cb->ubo[2][slot].addr, cb->ubo[2][slot].size);
    if (cb->device->pass_slots != 0) {
        nwii::nx::gpupass::Key k;
        k.compute = true;
        pass_begin_ts(cb, k);
    }
    cb->in_compute = true;
    ++cb->device->stats.compute_passes;
    return reinterpret_cast<SDL_GPUComputePass*>(cb);
}
void SDL_BindGPUComputePipeline(SDL_GPUComputePass* pass, SDL_GPUComputePipeline* p) {
    nwii::runtime::cnt::add(nwii::runtime::cnt::k_pipe_bind);  // nxcnt
    NX_LOCK;
    auto* cb = cb_of(pass);
    const DkShader* sh = &p->shader->shader;
    dkCmdBufBindShaders(cb->cmd, DkStageFlag_Compute, &sh, 1);
}
void SDL_BindGPUComputeStorageBuffers(SDL_GPUComputePass* pass, Uint32 first, SDL_GPUBuffer* const* bufs, Uint32 n) {
    NX_LOCK;
    auto* cb = cb_of(pass);
    for (Uint32 i = 0; i < n; ++i)
        dkCmdBufBindStorageBuffer(cb->cmd, DkStage_Compute, first + i, bufs[i]->mem.gpu(), align_up32(bufs[i]->size, 4));
}
void SDL_DispatchGPUCompute(SDL_GPUComputePass* pass, Uint32 x, Uint32 y, Uint32 z) {
    NX_LOCK;
    auto* cb = cb_of(pass);
    if (x == 0 || y == 0 || z == 0) return;
    dkCmdBufDispatchCompute(cb->cmd, x, y, z);
    ++cb->device->stats.dispatches;
}
void SDL_EndGPUComputePass(SDL_GPUComputePass* pass) {
    NX_LOCK;
    pass_end_ts(cb_of(pass));
    cb_of(pass)->in_compute = false;
    full_barrier(cb_of(pass));  // the next copy pass reads the storage writes
}

// ---------------------------------------------------------------- copy pass
SDL_GPUCopyPass* SDL_BeginGPUCopyPass(SDL_GPUCommandBuffer* cb) {
    NX_LOCK;
    full_barrier(cb);
    nwii::nx::gpupass::Key k{};  // nxscalectl: copy passes are timestamped too
    k.op = 1;
    pass_begin_ts(cb, k);
    return reinterpret_cast<SDL_GPUCopyPass*>(cb);
}

void SDL_EndGPUCopyPass(SDL_GPUCopyPass* pass) {
    NX_LOCK;
    pass_end_ts(cb_of(pass));
    full_barrier(cb_of(pass));
}

static void note_transfer(SDL_GPUCommandBuffer* cb, SDL_GPUTransferBuffer* t) {
    if (!t->referenced) {
        t->referenced = true;
        cb->transfers.push_back(t);
    }
}

// nxxfer: the CPU wrote [offset, offset+len) of this transfer buffer's current memory and a copy reads it.
static void note_xfer_read(SDL_GPUCommandBuffer* cb, const SDL_GPUTransferBuffer* t, uint64_t offset, uint64_t len) {
    if (!t->cached || !t->mem.block) return;
    cb->xfer.add(reinterpret_cast<uintptr_t>(t->mem.block), t->mem.offset + offset, len, t->mem.block->size);
}

static DkCopyBuf copy_buf(SDL_GPUTransferBuffer* t, uint32_t offset, const dkmap::FormatInfo& f, uint32_t ppr,
                          uint32_t rpl, uint32_t w, uint32_t h) {
    DkCopyBuf c{};
    c.addr = t->mem.gpu() + offset;
    c.rowLength = dkmap::row_bytes(f, ppr ? ppr : w);
    c.imageHeight = c.rowLength * dkmap::row_count(f, rpl ? rpl : h);
    return c;
}

static DkImageRect rect_of(SDL_GPUTexture* t, uint32_t layer, uint32_t x, uint32_t y, uint32_t z, uint32_t w,
                           uint32_t h, uint32_t d) {
    if (t->info.type == SDL_GPU_TEXTURETYPE_2D) return DkImageRect{x, y, 0, w, h, 1};
    if (t->info.type == SDL_GPU_TEXTURETYPE_3D) return DkImageRect{x, y, z, w, h, std::max<uint32_t>(1, d)};
    return DkImageRect{x, y, layer, w, h, 1};
}

void SDL_UploadToGPUTexture(SDL_GPUCopyPass* pass, const SDL_GPUTextureTransferInfo* src,
                            const SDL_GPUTextureRegion* dst, bool) {
    NX_LOCK;
    auto* cb = cb_of(pass);
    SDL_GPUTexture* t = dst->texture;
    note_transfer(cb, src->transfer_buffer);
    const DkCopyBuf c =
        copy_buf(src->transfer_buffer, src->offset, t->fmt, src->pixels_per_row, src->rows_per_layer, dst->w, dst->h);
    {
        const uint32_t layers = t->info.type == SDL_GPU_TEXTURETYPE_3D ? std::max<uint32_t>(1, dst->d) : 1;
        const uint64_t one = uint64_t(c.rowLength) * dkmap::row_count(t->fmt, dst->h);
        note_xfer_read(cb, src->transfer_buffer, src->offset, uint64_t(layers - 1) * c.imageHeight + one);
    }
    DkImageView v = view_of(t, dst->mip_level, 0, false);
    const DkImageRect r = rect_of(t, dst->layer, dst->x, dst->y, dst->z, dst->w, dst->h, dst->d);
    dkCmdBufCopyBufferToImage(cb->cmd, &c, &v, &r, 0);
    ++cb->device->stats.uploads;
    nwii::runtime::cnt::add(nwii::runtime::cnt::k_tex_up_n);  // nxcnt
    nwii::runtime::cnt::add(nwii::runtime::cnt::k_tex_up_b, uint64_t{c.imageHeight} * std::max<uint32_t>(1, dst->d));
}

void SDL_DownloadFromGPUTexture(SDL_GPUCopyPass* pass, const SDL_GPUTextureRegion* src,
                                const SDL_GPUTextureTransferInfo* dst) {
    NX_LOCK;
    auto* cb = cb_of(pass);
    SDL_GPUTexture* t = src->texture;
    note_transfer(cb, dst->transfer_buffer);
    const DkCopyBuf c =
        copy_buf(dst->transfer_buffer, dst->offset, t->fmt, dst->pixels_per_row, dst->rows_per_layer, src->w, src->h);
    DkImageView v = view_of(t, src->mip_level, 0, false);
    const DkImageRect r = rect_of(t, src->layer, src->x, src->y, src->z, src->w, src->h, src->d);
    dkCmdBufCopyImageToBuffer(cb->cmd, &v, &r, &c, 0);
    ++cb->device->stats.downloads;
}

void SDL_UploadToGPUBuffer(SDL_GPUCopyPass* pass, const SDL_GPUTransferBufferLocation* src,
                           const SDL_GPUBufferRegion* dst, bool) {
    NX_LOCK;
    auto* cb = cb_of(pass);
    note_transfer(cb, src->transfer_buffer);
    note_xfer_read(cb, src->transfer_buffer, src->offset, dst->size);
    if (dst->size)
        dkCmdBufCopyBuffer(cb->cmd, src->transfer_buffer->mem.gpu() + src->offset, dst->buffer->mem.gpu() + dst->offset,
                           dst->size);
}

void SDL_DownloadFromGPUBuffer(SDL_GPUCopyPass* pass, const SDL_GPUBufferRegion* src,
                               const SDL_GPUTransferBufferLocation* dst) {
    NX_LOCK;
    auto* cb = cb_of(pass);
    note_transfer(cb, dst->transfer_buffer);
    if (src->size)
        dkCmdBufCopyBuffer(cb->cmd, src->buffer->mem.gpu() + src->offset, dst->transfer_buffer->mem.gpu() + dst->offset,
                           src->size);
}

void SDL_CopyGPUTextureToTexture(SDL_GPUCopyPass* pass, const SDL_GPUTextureLocation* src,
                                 const SDL_GPUTextureLocation* dst, Uint32 w, Uint32 h, Uint32 depth, bool) {
    NX_LOCK;
    auto* cb = cb_of(pass);
    DkImageView sv = view_of(src->texture, src->mip_level, 0, false);
    DkImageView dv = view_of(dst->texture, dst->mip_level, 0, false);
    const DkImageRect sr = rect_of(src->texture, src->layer, src->x, src->y, src->z, w, h, depth);
    const DkImageRect dr = rect_of(dst->texture, dst->layer, dst->x, dst->y, dst->z, w, h, depth);
    dkCmdBufCopyImage(cb->cmd, &sv, &sr, &dv, &dr, 0);
    ++cb->device->stats.copies;
}

// NWIIU_NX_RENDER_SCALE: 2D-engine stretch of a colour image (no depth).
void SDL_BlitGPUTexture(SDL_GPUCommandBuffer* cb, const SDL_GPUBlitInfo* info) {
    NX_LOCK;
    auto* src = info->source.texture;
    auto* dst = info->destination.texture;
    if (!(src->dk_flags & DkImageFlags_Usage2DEngine) || !(dst->dk_flags & DkImageFlags_Usage2DEngine)) return;
    full_barrier(cb);
    nwii::nx::gpupass::Key k{};  // nxscalectl: and the blits (scan stretch, scale steps)
    k.w = info->destination.w;
    k.h = info->destination.h;
    k.op = 2;
    pass_begin_ts(cb, k);
    DkImageView sv = view_of(src, info->source.mip_level, 0, false);
    DkImageView dv = view_of(dst, info->destination.mip_level, 0, false);
    const DkImageRect sr{info->source.x, info->source.y, 0, info->source.w, info->source.h, 1};
    const DkImageRect dr{info->destination.x, info->destination.y, 0, info->destination.w, info->destination.h, 1};
    dkCmdBufBlitImage(cb->cmd, &sv, &sr, &dv, &dr,
                      info->filter == SDL_GPU_FILTER_LINEAR ? DkBlitFlag_FilterLinear : 0, 0);
    pass_end_ts(cb);
    full_barrier(cb);
    ++cb->device->stats.copies;
}

void SDL_GenerateMipmapsForGPUTexture(SDL_GPUCommandBuffer* cb, SDL_GPUTexture* t) {
    NX_LOCK;
    if (!(t->dk_flags & DkImageFlags_Usage2DEngine) || t->info.num_levels < 2) return;
    full_barrier(cb);
    const uint32_t layers = t->info.type == SDL_GPU_TEXTURETYPE_2D ? 1 : t->info.layer_count_or_depth;
    for (uint32_t level = 1; level < t->info.num_levels; ++level) {
        const uint32_t sw = std::max<uint32_t>(1, t->info.width >> (level - 1));
        const uint32_t sh = std::max<uint32_t>(1, t->info.height >> (level - 1));
        const uint32_t dw = std::max<uint32_t>(1, t->info.width >> level);
        const uint32_t dh = std::max<uint32_t>(1, t->info.height >> level);
        DkImageView sv = view_of(t, level - 1, 0, false);
        DkImageView dv = view_of(t, level, 0, false);
        const DkImageRect sr{0, 0, 0, sw, sh, layers};
        const DkImageRect dr{0, 0, 0, dw, dh, layers};
        dkCmdBufBlitImage(cb->cmd, &sv, &sr, &dv, &dr, DkBlitFlag_FilterLinear, 0);
        dkCmdBufBarrier(cb->cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    }
}

}  // extern "C"

// nxpresent bridge (see nx/sdl_nx.h).
void nx_gpu_native(void* device, void** dk_device, void** dk_queue) {
    auto* d = static_cast<SDL_GPUDevice*>(device);
    *dk_device = d->dev;
    *dk_queue = d->queue;
}
const void* nx_gpu_texture_image(void* texture) { return &static_cast<SDL_GPUTexture*>(texture)->image; }
void nx_gpu_lock() { g_mutex.lock(); }
void nx_gpu_unlock() { g_mutex.unlock(); }

// nxvis: a guest swap, from the thread that records (runtime/wiiu_renderer.h).
void nx_gpu_vis_swap() {
    NX_LOCK;
    if (g_device && g_device->vis) ++g_device->vis_frame;
}

// nxgpu NWIIU_NX_GPU_PASS=1: "pass_ms_f=.. | 1: <label> | .." for the passes retired since the last call, then reset.
// Returns false when the word is off or no pass retired. Any thread.
// nxpredgate NWIIU_NX_PRED_CENSUS=1: census lines ('\n' separated) of the draws since the last call, then reset.
// Returns false when the word is off or nothing was drawn. Any thread.
bool nx_sdl_gpu_pred_report(unsigned top_shaders, char* out, size_t cap) {
    NX_LOCK;
    if (!g_device || (!g_device->pred_on && !g_device->predv_on) || cap == 0) return false;
    std::lock_guard<std::mutex> lock(g_device->pred_mu);
    std::string text;
    if (g_device->predv_on) {
        char line[192];
        std::snprintf(line, sizeof line, "variants: loaded=%llu hit=%llu miss=%llu unknown=%llu binds=%llu\n",
                      (unsigned long long)g_device->predv_loaded.load(),
                      (unsigned long long)g_device->predv_hit.exchange(0),
                      (unsigned long long)g_device->predv_miss.exchange(0),
                      (unsigned long long)g_device->predv_unknown.exchange(0),
                      (unsigned long long)g_device->predv_binds.exchange(0));
        text += line;
    }
    if (!g_device->pred_on || g_device->pred_census.empty()) {
        if (text.empty()) return false;
        std::snprintf(out, cap, "%s", text.c_str());
        return true;
    }
    for (const auto& line : g_device->pred_census.report(top_shaders, 4)) {
        if (text.size() + line.size() + 1 >= cap) break;
        text += line;
        text += '\n';
    }
    std::snprintf(out, cap, "%s", text.c_str());
    g_device->pred_census.reset();
    return true;
}

bool nx_sdl_gpu_pass_report(double frames, unsigned top_n, char* out, size_t cap, char* merged, size_t merged_cap) {
    NX_LOCK;
    if (!g_device || g_device->pass_slots == 0 || g_device->pass_agg.passes() == 0) return false;
    const std::string r = nwii::nx::gpupass::report(g_device->pass_agg, frames, top_n);
    std::snprintf(out, cap, "%s", r.c_str());
    if (merged != nullptr)
        std::snprintf(merged, merged_cap, "%s",
                      nwii::nx::gpupass::report_merged(g_device->pass_agg, frames, top_n).c_str());
    g_device->pass_agg.reset();
    return true;
}
