// nxm2: SDL_Renderer on Horizon = CPU RGBA8 canvases (nx/soft_canvas.h) + the deko3d presenter. NativeU uses
// SDL_Renderer only for the per-swap 2D composite (scan picture, loading card, overlays), a handful of calls
// per frame; the guest's GX2 draws go through SDL_GPU (nx_sdl_gpu.cpp).
#include "nx/selfbench_nx.h"
#include "nx/nx_platform.h"
#include "nx/nx_present.h"
#include "nx/overlay_text.h"
#include "nx/splash.h"
#include "runtime/boot_image_title.h"
#include "runtime/title_config.h"
#include "nx/spinner_tick.h"
#include "nx/scan_defer.h"
#include "nx/badge_patch.h"
#include "nx/sdl_nx.h"
#include "nx/draw_trial.h"
#include "nx/dk_count.h"
#include "nx/soft_canvas.h"
#include "runtime/load_block.h"

#include <SDL3/SDL.h>
#include <switch.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace soft = nwii::nx::soft;

struct NxTexture {
    SDL_Texture pub;  // public SDL fields first (format, w, h, refcount)
    soft::Image image;
    SDL_TextureAccess access{SDL_TEXTUREACCESS_STATIC};
    SDL_BlendMode blend{SDL_BLENDMODE_BLEND};
    bool linear{true};
    soft::Color mod{};
    SDL_PropertiesID props{0};
    // nxpresent: GPU backing (lazy, created when the runtime asks for SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER). While
    // gpu_live the GPU holds the content and `image` is stale (read it back first); a CPU write clears it.
    SDL_GPUTexture* gpu{nullptr};
    bool gpu_live{false};
};

struct SDL_Renderer {
    soft::Image window;
    NxTexture* target{nullptr};
    soft::Color draw{0, 0, 0, 1};
    SDL_BlendMode draw_blend{SDL_BLENDMODE_NONE};
    SDL_Rect viewport{0, 0, 0, 0};
    bool has_viewport{false};
    float sx{1}, sy{1};
    std::unique_ptr<nwii::nx::Presenter> presenter;
    uint64_t presents{0};
    // nxspeed lazy clear (NWIIU_NX_LAZY_CLEAR, default on): SDL_RenderClear only records the colour; the next
    // operation materialises it, unless that operation is an opaque copy covering the whole canvas (the scan
    // picture after the per-swap black clear), which makes the clear dead. Same pixels either way.
    soft::Image* pending_clear{nullptr};
    soft::Color pending_color{};
    // nxpresent (NWIIU_NX_GPU_PRESENT=1 + NWIIU_SCAN_DIRECT=1): the shared SDL_GPU device, and the scan copy that
    // is still only recorded (scan_defer.h); SDL_RenderPresent hands a still-pending GPU texture to the swapchain.
    SDL_GPUDevice* gpu_dev{nullptr};
    nwii::nx::scandefer::Defer defer;
    uint64_t readbacks{0};
    // plantfix NWIIU_NX_BADGE_PATCH (badge_patch.h): small window draws over a pending scan go here instead of
    // forcing the readback; presented as a patch after the GPU image.
    nwii::nx::badgepatch::Patch patch;
    uint64_t patch_draws{0}, patch_presents{0}, patch_fallbacks{0};
};

namespace {
std::mutex g_present_mutex;

// ---- nxsplash (NWIIU_SPLASH=1): boot splash picture, no-present stall spinner, black-hold (nx/splash.h) ----
namespace {
namespace sp = nwii::nx::splash;
uint64_t sp_now() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
struct SplashCtl {
    bool on{false}, synthetic_last{false}, proof{false};
    std::string path{nwii::nx::title::splash_file()};  // pmcsb31: per title (Yoshi unchanged)
    sp::Pick pick;
    sp::Show show;
    sp::Stall stall;
    std::vector<uint8_t> image, held, work, buf;
    std::atomic<bool> stop{false};
    std::thread th;
    int proofs{0};
};
SplashCtl g_sp;
bool env_is(const char* n, const char* v) { const char* e = std::getenv(n); return e && std::strcmp(e, v) == 0; }
}  // namespace
SDL_Renderer* g_renderer = nullptr;

NxTexture* tex(SDL_Texture* t) { return reinterpret_cast<NxTexture*>(t); }

soft::Blend blend_of(SDL_BlendMode m) {
    switch (m) {
    case SDL_BLENDMODE_BLEND: return soft::Blend::blend;
    case SDL_BLENDMODE_BLEND_PREMULTIPLIED: return soft::Blend::blend_premultiplied;
    case SDL_BLENDMODE_ADD: case SDL_BLENDMODE_ADD_PREMULTIPLIED: return soft::Blend::add;
    case SDL_BLENDMODE_MOD: return soft::Blend::mod;
    case SDL_BLENDMODE_MUL: return soft::Blend::mul;
    default: return soft::Blend::none;
    }
}

soft::Image& canvas(SDL_Renderer* r) { return r->target ? r->target->image : r->window; }

bool lazy_clear_on() {
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_NX_LAZY_CLEAR");
        return v == nullptr || v[0] != '0';
    }();
    return on;
}

// Materialise a recorded clear before anything reads or partly writes that canvas.
void flush_clear(SDL_Renderer* r) {
    if (r && r->pending_clear) {
        soft::clear(*r->pending_clear, r->pending_color);
        r->pending_clear = nullptr;
    }
}

// nxpresent: GPU -> CPU copy of a GPU-backed texture (the fallback when something other than the direct present
// needs its pixels). One download + idle wait; counted in readbacks.
void gpu_to_cpu(SDL_Renderer* r, NxTexture* x) {
    if (!r || !r->gpu_dev || !x || !x->gpu || !x->gpu_live) return;
    const Uint32 size = Uint32(x->image.w) * Uint32(x->image.h) * 4u;
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    ti.size = size;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(r->gpu_dev, &ti);
    SDL_GPUCommandBuffer* cb = SDL_AcquireGPUCommandBuffer(r->gpu_dev);
    SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cb);
    const SDL_GPUTextureRegion src{x->gpu, 0, 0, 0, 0, 0, Uint32(x->image.w), Uint32(x->image.h), 1};
    const SDL_GPUTextureTransferInfo dst{tb, 0, Uint32(x->image.w), Uint32(x->image.h)};
    SDL_DownloadFromGPUTexture(pass, &src, &dst);
    SDL_EndGPUCopyPass(pass);
    SDL_SubmitGPUCommandBuffer(cb);
    SDL_WaitForGPUIdle(r->gpu_dev);
    if (void* m = SDL_MapGPUTransferBuffer(r->gpu_dev, tb, false)) {
        std::memcpy(x->image.px.data(), m, size);
        SDL_UnmapGPUTransferBuffer(r->gpu_dev, tb);
    }
    SDL_ReleaseGPUTransferBuffer(r->gpu_dev, tb);
    ++r->readbacks;
}

// Materialise a pending (deferred) scan copy onto the window before anything else reads or partly writes it.
// plantfix: a badge patch drawn over that scan is merged on top (the picture the patch present would show).
void flush_scan(SDL_Renderer* r) {
    nwii::nx::scandefer::Pending p;
    if (!r) return;
    if (r->defer.take(p)) {
        auto* x = static_cast<NxTexture*>(const_cast<void*>(p.tex));
        gpu_to_cpu(r, x);
        flush_clear(r);
        soft::draw_texture(r->window, x->image, p.s, p.d, p.linear, p.mod, p.mode,
                           soft::Clip{0, 0, r->window.w, r->window.h});
    }
    if (r->patch.active()) r->patch.merge_into(r->window);
}

bool badge_patch_on() {
    static const bool on = nwii::nx::badgepatch::enabled_from_env(std::getenv("NWIIU_NX_BADGE_PATCH"));
    return on;
}

// plantfix: true = draw this window op into the patch canvas (a scan is pending and the op stays small).
bool to_patch(SDL_Renderer* r, const nwii::nx::badgepatch::Box& b) {
    if (!badge_patch_on() || !r->gpu_dev || r->target != nullptr || !r->defer.pending()) return false;
    if (r->patch.admit(r->window.w, r->window.h, b)) {
        ++r->patch_draws;
        return true;
    }
    ++r->patch_fallbacks;
    return false;
}

soft::Clip clip_of(SDL_Renderer* r) {
    soft::Image& c = canvas(r);
    soft::Clip clip{0, 0, c.w, c.h};
    if (r->has_viewport) {
        clip.x0 = std::max(0, r->viewport.x);
        clip.y0 = std::max(0, r->viewport.y);
        clip.x1 = std::min(c.w, r->viewport.x + r->viewport.w);
        clip.y1 = std::min(c.h, r->viewport.y + r->viewport.h);
    }
    return clip;
}

soft::Rect to_dst(SDL_Renderer* r, const SDL_FRect* f) {
    soft::Image& c = canvas(r);
    const float ox = r->has_viewport ? float(r->viewport.x) : 0.f;
    const float oy = r->has_viewport ? float(r->viewport.y) : 0.f;
    if (!f) {
        if (r->has_viewport) return {ox, oy, float(r->viewport.w), float(r->viewport.h)};
        return {0, 0, float(c.w), float(c.h)};
    }
    return {ox + f->x * r->sx, oy + f->y * r->sy, f->w * r->sx, f->h * r->sy};
}
}  // namespace

uint64_t nx_sdl_presents() { return g_renderer ? g_renderer->presents : 0; }

bool nx_sdl_read_back(std::vector<uint8_t>& out) {
    std::lock_guard lock(g_present_mutex);
    if (!g_renderer) return false;
    if (g_sp.on && g_sp.synthetic_last) return false;  // nxsplash: never dump a splash/spinner frame
    if (g_renderer->gpu_dev) {  // shared queue: serialise with the SDL_GPU shim
        nx_gpu_lock();
        const bool ok = g_renderer->presenter && g_renderer->presenter->read_back(out);
        nx_gpu_unlock();
        return ok;
    }
    flush_clear(g_renderer);
    return g_renderer->presenter && g_renderer->presenter->read_back(out);
}

void nx_sdl_present_counts(uint64_t* deferred, uint64_t* flushed, uint64_t* direct, uint64_t* readbacks) {
    if (!g_renderer) return;
    *deferred = g_renderer->defer.deferred();
    *flushed = g_renderer->defer.flushed();
    *direct = g_renderer->defer.direct_presents();
    *readbacks = g_renderer->readbacks;
}

bool nx_sdl_window_pixels(std::vector<uint8_t>& out, int& w, int& h) {
    if (!g_renderer) return false;
    flush_scan(g_renderer);
    flush_clear(g_renderer);
    out = g_renderer->window.px;
    w = g_renderer->window.w;
    h = g_renderer->window.h;
    return true;
}

namespace {
std::vector<NxPresentSample> present_samples;
constexpr size_t kSampleCap = 8192;
}
std::vector<NxPresentSample> nx_sdl_take_samples() {
    std::lock_guard lock(g_present_mutex);
    return std::move(present_samples);
}

// ---- nxsplash device side (all under g_present_mutex; queue work under nx_gpu_lock when the device is shared) ----
namespace {
// bootimg early: standalone presenter that already shows the boot picture (nx_boot_image_early), until the renderer's
// splash needs its own presenter (adopted when not shared, destroyed when it must share the SDL_GPU device).
std::unique_ptr<nwii::nx::Presenter> g_early_presenter;
const uint64_t g_proc_t0 = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
bool g_early_have_picture{false}, g_early_done{false};
void sp_ensure_presenter(SDL_Renderer* r) {
    if (r->presenter) return;
    switch (nwii::runtime::bootimg::presenter_handoff(g_early_presenter != nullptr, r->gpu_dev != nullptr)) {
        case nwii::runtime::bootimg::HandoffAction::Adopt: r->presenter = std::move(g_early_presenter); return;
        case nwii::runtime::bootimg::HandoffAction::DestroyThenCreate:
            nwii::nx::log("nxsplash: early presenter replaced by the shared-device presenter (picture re-presented by the next splash tick)");
            g_early_presenter.reset();
            break;
        case nwii::runtime::bootimg::HandoffAction::Create: break;
    }
    if (r->gpu_dev) {
        void *dk_dev = nullptr, *dk_queue = nullptr;
        nx_gpu_native(r->gpu_dev, &dk_dev, &dk_queue);
        r->presenter = std::make_unique<nwii::nx::Presenter>(dk_dev, dk_queue);
    } else {
        r->presenter = std::make_unique<nwii::nx::Presenter>();
    }
}
std::atomic<uint64_t> g_guest_swaps{0};
void sp_proof(const char* tag, const uint8_t* rgba) {
    if (!g_sp.proof || g_sp.proofs >= 6) return;
    ++g_sp.proofs;
    char path[96];
    std::snprintf(path, sizeof path, "sdmc:/nxport/splash_%s.ppm", tag);
    nwii::nx::write_ppm(path, rgba, 1280, 720, 2);
}
void sp_present_cpu(SDL_Renderer* r, const uint8_t* rgba, bool spinner, uint64_t now) {
    sp_ensure_presenter(r);
    g_sp.work.assign(rgba, rgba + size_t{1280} * 720 * 4);
    if (spinner) sp::draw_spinner(g_sp.work.data(), 1280, 720, g_sp.stall.spin_frame(now));
    r->presenter->present_rgba(g_sp.work.data(), 1280, 720);
    g_sp.synthetic_last = true;
}
// Host thread: ~15 Hz. Stall or splash hold -> draw the held picture (or splash) with the spinner, so it moves
// even while the guest is busy for seconds. best6b nxspin (spinner_tick.h): any boost state; the present mutex is only
// try-locked, shared-device frames go through the presenter's aux queue and are skipped while both are in flight, the
// held frame is read back on the aux queue and polled. Nothing here waits for game GPU work.
struct SpBackend {
    SDL_Renderer* r;
    uint64_t now;
    bool rb_failed{false};
    bool shared() const { return r->gpu_dev != nullptr; }
    bool try_lock() { return g_present_mutex.try_lock(); }
    void unlock() { g_present_mutex.unlock(); }
    bool want_frame() {
        // nxcard: the runtime's own card (shader compile card, boot loading card) is on screen and moving: no splash
        // picture and no stall spinner over it (it animates itself)
        if (sp::card_owns_screen(nwii::runtime::loadblock::runtime_card_ms().load(std::memory_order_relaxed), now)) {
            g_sp.stall.reset(now);
            return false;
        }
        if (!g_sp.stall.tick(now, g_sp.show.holding())) return false;
        if (!r->presenter) {  // boot splash before the first game present: make it once (no game GPU work yet)
            if (shared()) nx_gpu_lock();
            sp_ensure_presenter(r);
            if (shared()) nx_gpu_unlock();
        }
        return true;
    }
    bool take_began() {
        if (!g_sp.stall.take_began()) return false;
        nwii::nx::log("nxsplash: STALL begin (no present for %llu ms) swap=%llu: last frame + spinner",
                      static_cast<unsigned long long>(sp::kStallMs), static_cast<unsigned long long>(r->presents));
        return true;
    }
    bool splash_source() { return g_sp.show.holding() && !g_sp.image.empty(); }
    bool need_readback() { return !g_sp.synthetic_last; }
    void start_readback() {
        g_sp.held.clear();
        if (shared()) { rb_failed = !r->presenter->aux_readback_start(); return; }
        if (!r->presenter->read_back(g_sp.held)) g_sp.held.clear();  // own queue: no game work on it
    }
    bool poll_readback() {
        if (!shared() || rb_failed) return true;
        return r->presenter->aux_readback_poll(g_sp.held);
    }
    bool held_valid() { return g_sp.held.size() == size_t{1280} * 720 * 4; }
    int free_staging() { return shared() ? r->presenter->aux_free_staging() : 0; }
    void present(int i, bool splash) {
        const uint8_t* src = splash ? g_sp.image.data() : g_sp.held.data();
        if (!shared()) {
            sp_present_cpu(r, src, true, now);
        } else {
            uint8_t* dst = r->presenter->aux_staging(i);
            std::memcpy(dst, src, size_t{1280} * 720 * 4);
            sp::draw_spinner(dst, 1280, 720, g_sp.stall.spin_frame(now));
            r->presenter->aux_present(i);
            g_sp.synthetic_last = true;
            if (g_sp.proof) g_sp.work.assign(dst, dst + size_t{1280} * 720 * 4);
        }
        sp_proof(splash ? "boot_spinner" : "stall_spinner", g_sp.work.data());
    }
};
// bootimg (NWIIU_BOOT_IMAGE, default on): the title's own meta/bootTvTex.tga becomes the splash picture, shown from
// the first tick (before any game frame) instead of the captured splash.img; a missing/bad file keeps the old behaviour.
// Host tick thread only; the swap-in takes the present mutex (sp_present reads g_sp.image under it).
int g_bootimg_state{0};  // 0 = title not mounted yet (retry), 2 = in use, 3 = off / none
void sp_boot_image_poll(uint64_t now) {
    if (!nwii::runtime::bootimg::late_poll_should_load(g_early_have_picture, g_bootimg_state)) return;
    if (!nwii::runtime::bootimg::enabled(std::getenv("NWIIU_BOOT_IMAGE"))) { g_bootimg_state = 3; return; }
    const auto root = nwii::runtime::titlecfg::title_root();
    const char* file = std::getenv("NWIIU_BOOT_IMAGE_FILE");
    if (root.empty() && (file == nullptr || file[0] == '\0')) return;
    nwii::runtime::bootimg::Image im;
    if (!nwii::runtime::bootimg::load_title(root, im, file, std::getenv("NWIIU_WUA_TITLE")) || !im.valid()) {
        nwii::nx::log("nxsplash: BOOT-IMAGE none (root=%s)", root.string().c_str());
        g_bootimg_state = 3;
        return;
    }
    std::vector<uint8_t> px = nwii::runtime::bootimg::letterbox_rgba(im, 1280, 720);
    {
        std::lock_guard<std::mutex> lk(g_present_mutex);
        g_sp.image = std::move(px);
        g_sp.pick.done = true;  // nothing to capture: the picture is the title's own
        if (g_sp.show.phase == sp::Phase::off || g_sp.show.phase == sp::Phase::hold) g_sp.show.begin(now);
    }
    g_bootimg_state = 2;
    nwii::nx::log("nxsplash: BOOT-IMAGE loaded %ux%u (boot picture is the splash)", im.w, im.h);
}
nwii::nx::spin::State g_spin;
uint64_t g_spin_logged{0};
void sp_tick(SDL_Renderer* r) {
    sp_boot_image_poll(sp_now());
    SpBackend b{r, sp_now()};
    nwii::nx::spin::tick(g_spin, b);
    const uint64_t skips = g_spin.skip_lock + g_spin.skip_inflight + g_spin.skip_held;
    if (g_spin.frames + skips >= g_spin_logged + 150) {  // ~10 s of ticks
        g_spin_logged = g_spin.frames + skips;
        nwii::nx::log("nxspin: frames=%llu skip lock=%llu inflight=%llu held=%llu",
                      static_cast<unsigned long long>(g_spin.frames), static_cast<unsigned long long>(g_spin.skip_lock),
                      static_cast<unsigned long long>(g_spin.skip_inflight),
                      static_cast<unsigned long long>(g_spin.skip_held));
    }
}
void sp_exit() {
    g_sp.stop = true;
    if (g_sp.th.joinable()) g_sp.th.join();
}
void sp_init(SDL_Renderer* r) {
    // scripted rig runs (EXIT_SWAP>0 / pad script / fake HID) never see the splash (BENCH alone is passive logging);
    // once per process (a second renderer must not start a second tick thread over the running one = std::terminate)
    if (!sp::should_start(g_sp.on || g_sp.th.joinable(), std::getenv("NWIIU_SPLASH"),
                          nwii::nx::splash::scripted_run([](const char* k) { return static_cast<const char*>(std::getenv(k)); }))) {
        std::lock_guard<std::mutex> lk(g_present_mutex);
        g_early_presenter.reset();  // never leave a standalone swapchain behind when the splash stays off
        return;
    }
    if (const char* f = std::getenv("NWIIU_SPLASH_FILE")) g_sp.path = f;
    if (const char* v = std::getenv("NWIIU_SPLASH_SWAP")) g_sp.pick.exact_swap = std::strtoull(v, nullptr, 10);
    if (const char* v = std::getenv("NWIIU_SPLASH_AFTER")) g_sp.pick.after = std::strtoull(v, nullptr, 10);
    g_sp.proof = env_is("NWIIU_SPLASH_PROOF", "1");
    const uint64_t now = sp_now();
    g_sp.on = true;
    g_sp.stall.reset(now);
    const bool recapture = env_is("NWIIU_SPLASH_RECAPTURE", "1");
    const bool have = !recapture && !g_early_have_picture && sp::load_file(g_sp.path.c_str(), g_sp.image);
    if (have) {
        g_sp.pick.done = true;
        g_sp.show.begin(now);
    }
    if (g_early_have_picture) {  // bootimg early: the picture is already on screen (nx_boot_image_early); keep holding it
        g_bootimg_state = 2;
        g_sp.pick.done = true;
        g_sp.show.begin(now);
    }
    nwii::nx::log("nxsplash: on; file=%s %s; pick swap=%llu after=%llu", g_sp.path.c_str(),
                  have ? "loaded (showing from now)" : (recapture ? "recapture requested" : "missing (capture this run)"),
                  static_cast<unsigned long long>(g_sp.pick.exact_swap), static_cast<unsigned long long>(g_sp.pick.after));
    g_sp.th = std::thread([r] {
        while (!g_sp.stop.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(66));
            if (!g_sp.stop.load()) sp_tick(r);
        }
    });
    std::atexit(sp_exit);
}

// One game present with the splash layer on. Returns true when it presented (the caller then returns).
// `pending` = a still-deferred scan GPU texture (consumed by the caller), else the CPU window canvas.
bool sp_present(SDL_Renderer* r, const void* pending, const void* gpu_image) {
    const uint64_t now = sp_now(), guest = g_guest_swaps.load(std::memory_order_relaxed);
    const uint64_t n = guest;  // splash swap numbers are guest swaps (runtime cards are not game frames)
    if (sp::card_owns_screen(nwii::runtime::loadblock::runtime_card_ms().load(std::memory_order_relaxed), now)) {
        // nxcard: a runtime card frame (the splash used to replace it with the picture: no card on boot)
        g_sp.stall.on_present(now, false);
        g_sp.synthetic_last = false;
        return false;
    }
    const bool card = nwii::runtime::loadblock::card_in_frame_flag().load(std::memory_order_relaxed);
    const bool want_pick = !g_sp.pick.done && guest > 0 &&
                           (g_sp.pick.exact_swap > 0 ? n >= g_sp.pick.exact_swap : n > g_sp.pick.after);
    const bool need = g_sp.show.phase == sp::Phase::hold || g_sp.show.phase == sp::Phase::fade || want_pick ||
                      g_sp.stall.stalled || g_sp.stall.hold_black;
    if (!need) {
        g_sp.stall.on_present(now, false);
        g_sp.synthetic_last = false;
        return false;
    }
    sp_ensure_presenter(r);
    if (pending) {
        if (!r->presenter->read_gpu_image(gpu_image, g_sp.buf)) return false;
    } else {
        flush_clear(r);
        g_sp.buf = r->window.px;
    }
    if (g_sp.buf.size() != size_t{1280} * 720 * 4) return false;
    const bool black = sp::is_black(g_sp.buf.data(), 1280, 720);
    const sp::Act act = g_sp.stall.on_present(now, black);
    if (want_pick && n > 4000 && !g_sp.pick.exact_swap) g_sp.pick.done = true;  // never lit: give up
    if (guest > 0 && !card && g_sp.pick.offer(g_sp.pick.exact_swap > 0 && n > g_sp.pick.exact_swap ? g_sp.pick.exact_swap : n, !black)) {
        const bool ok = sp::save_file(g_sp.path.c_str(), g_sp.buf.data());
        nwii::nx::log("nxsplash: CAPTURE swap=%llu black=%d -> %s %s", static_cast<unsigned long long>(n), black,
                      g_sp.path.c_str(), ok ? "ok" : "FAILED");
    }
    const bool was_hold = g_sp.show.holding();
    const int alpha = g_sp.show.on_game_frame(now, sp::game_frame(guest, !black, card));
    if (was_hold && g_sp.show.phase == sp::Phase::fade)
        nwii::nx::log("nxsplash: first non-black game frame swap=%llu: cross-fade %llu ms", static_cast<unsigned long long>(n),
                      static_cast<unsigned long long>(sp::kFadeMs));
    if (act == sp::Act::hold_last && g_sp.held.size() == size_t{1280} * 720 * 4) {
        sp_present_cpu(r, g_sp.held.data(), true, now);
        return true;
    }
    if (alpha >= 255 && !g_sp.image.empty()) {
        sp_present_cpu(r, g_sp.image.data(), true, now);
        sp_proof("boot", g_sp.work.data());
        return true;
    }
    if (alpha > 0 && !g_sp.image.empty()) {
        std::vector<uint8_t> mix(g_sp.buf.size());
        sp::blend(mix.data(), g_sp.buf.data(), g_sp.image.data(), size_t{1280} * 720, alpha);
        sp_present_cpu(r, mix.data(), false, now);
        sp_proof("fade", g_sp.work.data());
        return true;
    }
    g_sp.synthetic_last = false;
    return false;
}
}  // namespace

// bootimg early (bounce49b): called from the title thread as soon as the title root is known, before the RPX read, the
// Machine and the renderer. Decodes the picture, makes a standalone presenter, presents it, logs the time. The splash
// (sp_init, later) keeps it on screen and hands the presenter over. No-op for scripted runs / NWIIU_BOOT_IMAGE=0 / no file.
void nx_boot_image_early(const std::filesystem::path& title_root) {
    namespace bi = nwii::runtime::bootimg;
    const bool wanted = sp::should_start(false, std::getenv("NWIIU_SPLASH"),
                                         nwii::nx::splash::scripted_run([](const char* k) { return static_cast<const char*>(std::getenv(k)); }));
    if (!bi::early_should_run(wanted, std::getenv("NWIIU_BOOT_IMAGE"), g_early_done)) return;
    g_early_done = true;
    const auto ms = [] { return static_cast<long long>(sp_now() - g_proc_t0); };
    const long long t0 = ms();
    bi::Image im;
    if (!bi::load_title(title_root, im, std::getenv("NWIIU_BOOT_IMAGE_FILE"), std::getenv("NWIIU_WUA_TITLE")) || !im.valid()) {
        nwii::nx::log("nxsplash: BOOT-IMAGE early: none (root=%s) +%lldms", title_root.string().c_str(), ms());
        return;
    }
    std::vector<uint8_t> px = bi::letterbox_rgba(im, 1280, 720);
    const long long t1 = ms();
    auto pr = std::make_unique<nwii::nx::Presenter>();
    pr->present_rgba(px.data(), 1280, 720);
    const long long t2 = ms();
    {
        std::lock_guard<std::mutex> lk(g_present_mutex);
        g_sp.image = std::move(px);
        g_early_presenter = std::move(pr);
        g_early_have_picture = true;
    }
    nwii::nx::log("nxsplash: %s [decode %lldms, presenter+present %lldms]", bi::shown_line(t2, "early").c_str(), t1 - t0, t2 - t1);
}

void nx_sdl_note_guest_swaps(uint64_t guest_swaps) { g_guest_swaps.store(guest_swaps, std::memory_order_relaxed); }

extern "C" {

SDL_Renderer* SDL_CreateRenderer(SDL_Window*, const char*) {
    if (g_renderer) return g_renderer;
    auto* r = new SDL_Renderer;
    r->window.resize(1280, 720);
    g_renderer = r;
    sp_init(r);
    return r;
}

// nxpresent: with NWIIU_NX_GPU_PRESENT=1 the runtime's NWIIU_SCAN_DIRECT path gets a "GPU renderer": the same CPU
// canvas composite, but scan textures can be GPU-backed and a whole-window scan copy is presented straight from
// the GPU image. Without the word SDL says no and the runtime keeps the CPU copies.
SDL_Renderer* SDL_CreateGPURenderer(SDL_GPUDevice* device, SDL_Window*) {
    if (!nwii::nx::scandefer::enabled_from_env(std::getenv("NWIIU_NX_GPU_PRESENT")) || !device) {
        SDL_SetError("nx: no GPU renderer (software composite)");
        return nullptr;
    }
    if (g_renderer) return nullptr;
    auto* r = new SDL_Renderer;
    r->window.resize(1280, 720);
    r->gpu_dev = device;
    g_renderer = r;
    sp_init(r);
    return r;
}
SDL_GPUDevice* SDL_GetGPURendererDevice(SDL_Renderer* r) { return r ? r->gpu_dev : nullptr; }
void SDL_DestroyRenderer(SDL_Renderer*) {}
const char* SDL_GetRendererName(SDL_Renderer*) { return "nx-soft"; }

bool SDL_GetRenderOutputSize(SDL_Renderer* r, int* w, int* h) {
    if (w) *w = r->window.w;
    if (h) *h = r->window.h;
    return true;
}
bool SDL_GetCurrentRenderOutputSize(SDL_Renderer* r, int* w, int* h) {
    soft::Image& c = canvas(r);
    if (w) *w = c.w;
    if (h) *h = c.h;
    return true;
}

bool SDL_SetRenderDrawColor(SDL_Renderer* r, Uint8 cr, Uint8 cg, Uint8 cb, Uint8 ca) {
    r->draw = {cr / 255.f, cg / 255.f, cb / 255.f, ca / 255.f};
    return true;
}
bool SDL_SetRenderDrawColorFloat(SDL_Renderer* r, float cr, float cg, float cb, float ca) {
    r->draw = {cr, cg, cb, ca};
    return true;
}
bool SDL_GetRenderDrawColor(SDL_Renderer* r, Uint8* cr, Uint8* cg, Uint8* cb, Uint8* ca) {
    if (cr) *cr = soft::to8(r->draw.r);
    if (cg) *cg = soft::to8(r->draw.g);
    if (cb) *cb = soft::to8(r->draw.b);
    if (ca) *ca = soft::to8(r->draw.a);
    return true;
}
bool SDL_SetRenderDrawBlendMode(SDL_Renderer* r, SDL_BlendMode mode) {
    r->draw_blend = mode;
    return true;
}

bool SDL_RenderClear(SDL_Renderer* r) {
    flush_clear(r);
    if (&canvas(r) == &r->window) {  // the clear overwrites the whole window: a pending scan copy is dead
        nwii::nx::scandefer::Pending dead;
        r->defer.take(dead);
        r->patch.reset();  // plantfix: and so is a patch drawn over it
    }
    if (lazy_clear_on()) {
        r->pending_clear = &canvas(r);
        r->pending_color = r->draw;
        return true;
    }
    soft::clear(canvas(r), r->draw);
    return true;
}

bool SDL_RenderFillRect(SDL_Renderer* r, const SDL_FRect* rect) {
    if (&canvas(r) == &r->window) {
        const soft::Rect d = to_dst(r, rect);
        if (to_patch(r, nwii::nx::badgepatch::bounds(d.x, d.y, d.w, d.h, clip_of(r)))) {
            soft::fill_rect(r->patch.canvas(), d, r->draw, blend_of(r->draw_blend), clip_of(r));
            return true;
        }
        flush_scan(r);
    }
    flush_clear(r);
    soft::fill_rect(canvas(r), to_dst(r, rect), r->draw, blend_of(r->draw_blend), clip_of(r));
    return true;
}

bool SDL_RenderRect(SDL_Renderer* r, const SDL_FRect* rect) {
    if (&canvas(r) == &r->window) flush_scan(r);
    flush_clear(r);
    const soft::Rect d = to_dst(r, rect);
    const auto mode = blend_of(r->draw_blend);
    const auto clip = clip_of(r);
    soft::fill_rect(canvas(r), {d.x, d.y, d.w, 1}, r->draw, mode, clip);
    soft::fill_rect(canvas(r), {d.x, d.y + d.h - 1, d.w, 1}, r->draw, mode, clip);
    soft::fill_rect(canvas(r), {d.x, d.y + 1, 1, d.h - 2}, r->draw, mode, clip);
    soft::fill_rect(canvas(r), {d.x + d.w - 1, d.y + 1, 1, d.h - 2}, r->draw, mode, clip);
    return true;
}

bool SDL_RenderTexture(SDL_Renderer* r, SDL_Texture* t, const SDL_FRect* src, const SDL_FRect* dst) {
    if (!t) return false;
    NxTexture* x = tex(t);
    const soft::Rect s = src ? soft::Rect{src->x, src->y, src->w, src->h}
                             : soft::Rect{0, 0, float(x->image.w), float(x->image.h)};
    if (&x->image == &canvas(r)) return true;  // self-draw: SDL would read the old contents; skip
    const soft::Rect d = to_dst(r, dst);
    const bool to_window = &canvas(r) == &r->window;
    if (x->gpu && x->gpu_live && r->gpu_dev) {
        if (nwii::nx::scandefer::deferrable(r->window.w, r->window.h, x->image.w, x->image.h, s, d, x->mod,
                                            blend_of(x->blend), clip_of(r), to_window)) {
            // opaque whole-window copy of a GPU image: record it; the clear it overwrites is dead
            r->pending_clear = nullptr;
            r->patch.reset();  // plantfix: so is any patch drawn before this copy
            r->defer.set({x, s, d, x->linear, x->mod, blend_of(x->blend)});
            return true;
        }
        gpu_to_cpu(r, x);
    }
    if (to_window && !x->gpu_live &&
        to_patch(r, nwii::nx::badgepatch::bounds(d.x, d.y, d.w, d.h, clip_of(r)))) {  // plantfix: badge text
        soft::draw_texture(r->patch.canvas(), x->image, s, d, x->linear, x->mod, blend_of(x->blend), clip_of(r));
        return true;
    }
    if (to_window) flush_scan(r);
    if (r->pending_clear == &canvas(r) && &x->image != r->pending_clear &&
        soft::full_cover_copy(canvas(r), x->image, s, d, x->linear, x->mod, blend_of(x->blend), clip_of(r))) {
        soft::g_stats.clear_skipped_px += uint64_t(canvas(r).px.size() / 4);
        r->pending_clear = nullptr;
    } else {
        flush_clear(r);
    }
    soft::draw_texture(canvas(r), x->image, s, d, x->linear, x->mod, blend_of(x->blend), clip_of(r));
    return true;
}

bool SDL_RenderGeometry(SDL_Renderer* r, SDL_Texture* t, const SDL_Vertex* vertices, int num_vertices,
                        const int* indices, int num_indices) {
    std::vector<soft::Vertex> v(size_t(std::max(0, num_vertices)));
    const float ox = r->has_viewport ? float(r->viewport.x) : 0.f;
    const float oy = r->has_viewport ? float(r->viewport.y) : 0.f;
    for (int i = 0; i < num_vertices; ++i) {
        const SDL_Vertex& s = vertices[i];
        v[size_t(i)] = {ox + s.position.x * r->sx, oy + s.position.y * r->sy,
                        {s.color.r, s.color.g, s.color.b, s.color.a}, s.tex_coord.x, s.tex_coord.y};
    }
    NxTexture* x = t ? tex(t) : nullptr;
    const soft::Blend mode = x ? blend_of(x->blend) : blend_of(r->draw_blend);
    soft::Image* dst = &canvas(r);
    if (dst == &r->window) {
        // plantfix: the badge spinner (untextured fan) goes to the patch while a scan is pending
        if ((x == nullptr || !x->gpu_live) &&
            to_patch(r, nwii::nx::badgepatch::bounds_of(v.data(), num_vertices, clip_of(r)))) {
            dst = &r->patch.canvas();
        } else {
            flush_scan(r);
        }
    }
    if (x && x->gpu_live) gpu_to_cpu(r, x);
    if (dst != &r->patch.canvas()) flush_clear(r);
    soft::draw_triangles(*dst, x ? &x->image : nullptr, v.data(), num_vertices, indices,
                         indices ? num_indices : 0, x ? x->linear : false, mode, clip_of(r));
    return true;
}

// nxcard: the 8x8 bitmap font (nx/overlay_text.h) through the ordinary fill path: one rectangle per run of lit
// pixels, in logical units (SDL_RenderFillRect applies the render scale), current draw colour. Before this the
// shader-compile card on the Switch had no text at all.
bool SDL_RenderDebugText(SDL_Renderer* r, float x, float y, const char* s) {
    if (!r || !s) return true;
    nwii::nx::overlay::GlyphRun runs[32];
    for (int ci = 0; s[ci] != '\0'; ++ci) {
        if (s[ci] == ' ') continue;
        const int n = nwii::nx::overlay::glyph_runs(s[ci], runs);
        for (int i = 0; i < n; ++i) {
            const SDL_FRect f{x + float(ci * 8 + runs[i].x), y + float(runs[i].y), float(runs[i].len), 1.0f};
            SDL_RenderFillRect(r, &f);
        }
    }
    return true;
}

bool SDL_RenderPresent(SDL_Renderer* r) {
    std::lock_guard lock(g_present_mutex);
    static const bool timed = [] {
        const auto* opt = std::getenv("NWIIU_NX_PRESENT_TRACE");
        if (!opt || opt[0] != '1') return false;
        present_samples.reserve(kSampleCap);
        return true;
    }();
    const auto start = timed ? armGetSystemTick() : 0;
    auto completed = [&](bool direct) {
        ++r->presents;
        const uint64_t pt = armGetSystemTick();
        nwii::nx::selfbench::note_present(pt);
        nwii::nx::absrv_note_present(pt);
        const auto& plan = nwii::nx::trial::plan();
        if (plan.length) nwii::nx::trial::ordinal.store(r->presents, std::memory_order_release);
        if (timed && present_samples.size() < kSampleCap) {
            auto& c = nwii::nx::dkcount::counters();
            present_samples.push_back({r->presents, start, armGetSystemTick(), direct, plan.at(r->presents - 1),
                c.cmds.load(std::memory_order_relaxed), c.bind_skips.load(std::memory_order_relaxed),
                c.uniform_skips.load(std::memory_order_relaxed), c.uniform_bytes_saved.load(std::memory_order_relaxed),
                c.uniform_bytes.load(std::memory_order_relaxed)});
        }
        return true;
    };
    if (r->gpu_dev && !r->presenter) {
        void *dk_dev = nullptr, *dk_queue = nullptr;
        nx_gpu_native(r->gpu_dev, &dk_dev, &dk_queue);
        nx_gpu_lock();
        r->presenter = std::make_unique<nwii::nx::Presenter>(dk_dev, dk_queue);
        nx_gpu_unlock();
    }
    if (const void* t = r->defer.take_for_present()) {
        // nxpresent: the frame is still just the scan texture: GPU image -> swapchain, no readback, no CPU copy
        // plantfix: plus the badge patch (small buffer -> image copy after it), when one was drawn
        static thread_local std::vector<uint8_t> patch_bytes;
        const bool with_patch = r->patch.active();
        if (with_patch) r->patch.pack(patch_bytes);
        const nwii::nx::badgepatch::Box pb = r->patch.dirty();
        nx_gpu_lock();
        const void* img = nx_gpu_texture_image(static_cast<const NxTexture*>(t)->gpu);
        if (!(g_sp.on && sp_present(r, t, img))) {
            if (with_patch) {
                r->presenter->present_gpu_image(img, patch_bytes.data(), uint32_t(pb.x0), uint32_t(pb.y0),
                                                uint32_t(pb.w()), uint32_t(pb.h()));
                ++r->patch_presents;
            } else {
                r->presenter->present_gpu_image(img);
            }
        }
        nx_gpu_unlock();
        r->patch.reset();
        if (with_patch && (r->patch_presents == 1 || r->patch_presents % 600 == 0))
            nwii::nx::log("nxbadge: patch_presents=%llu patch_draws=%llu fallbacks=%llu last=%dx%d",
                          static_cast<unsigned long long>(r->patch_presents),
                          static_cast<unsigned long long>(r->patch_draws),
                          static_cast<unsigned long long>(r->patch_fallbacks), pb.w(), pb.h());
        return completed(true);
    }
    flush_clear(r);
    if (r->patch.active()) r->patch.merge_into(r->window);  // plantfix: a patch whose scan was dropped
    if (!r->presenter) r->presenter = std::make_unique<nwii::nx::Presenter>();
    if (r->gpu_dev) nx_gpu_lock();
    if (!(g_sp.on && sp_present(r, nullptr, nullptr)))
        r->presenter->present_rgba(r->window.px.data(), uint32_t(r->window.w), uint32_t(r->window.h));
    if (r->gpu_dev) nx_gpu_unlock();
    return completed(false);
}

bool SDL_SetRenderTarget(SDL_Renderer* r, SDL_Texture* t) {
    flush_clear(r);
    r->target = t ? tex(t) : nullptr;
    r->has_viewport = false;
    return true;
}
SDL_Texture* SDL_GetRenderTarget(SDL_Renderer* r) { return r->target ? &r->target->pub : nullptr; }

bool SDL_SetRenderViewport(SDL_Renderer* r, const SDL_Rect* rect) {
    r->has_viewport = rect != nullptr;
    if (rect) r->viewport = *rect;
    return true;
}
bool SDL_SetRenderScale(SDL_Renderer* r, float sx, float sy) {
    r->sx = sx;
    r->sy = sy;
    return true;
}
bool SDL_GetRenderScale(SDL_Renderer* r, float* sx, float* sy) {
    if (sx) *sx = r->sx;
    if (sy) *sy = r->sy;
    return true;
}
bool SDL_SetRenderVSync(SDL_Renderer*, int) { return true; }
bool SDL_FlushRenderer(SDL_Renderer*) { return true; }

SDL_Surface* SDL_RenderReadPixels(SDL_Renderer* r, const SDL_Rect* rect) {
    if (&canvas(r) == &r->window) flush_scan(r);
    flush_clear(r);
    soft::Image& c = canvas(r);
    SDL_Rect a = rect ? *rect : SDL_Rect{0, 0, c.w, c.h};
    a.x = std::clamp(a.x, 0, c.w);
    a.y = std::clamp(a.y, 0, c.h);
    a.w = std::clamp(a.w, 0, c.w - a.x);
    a.h = std::clamp(a.h, 0, c.h - a.y);
    SDL_Surface* s = SDL_CreateSurface(a.w, a.h, SDL_PIXELFORMAT_RGBA32);
    if (!s) return nullptr;
    for (int y = 0; y < a.h; ++y)
        std::memcpy(static_cast<uint8_t*>(s->pixels) + size_t(y) * size_t(s->pitch), c.at(a.x, a.y + y),
                    size_t(a.w) * 4);
    return s;
}

// ---------------------------------------------------------------- textures
static SDL_Texture* make_texture(SDL_PixelFormat format, int access, int w, int h) {
    if (format != SDL_PIXELFORMAT_RGBA32) {
        SDL_SetError("nx: texture format %s unsupported", SDL_GetPixelFormatName(format));
        return nullptr;
    }
    auto* t = new NxTexture;
    t->pub.format = format;
    t->pub.w = w;
    t->pub.h = h;
    t->pub.refcount = 1;
    t->access = SDL_TextureAccess(access);
    t->image.resize(w, h);
    return &t->pub;
}

SDL_Texture* SDL_CreateTexture(SDL_Renderer*, SDL_PixelFormat format, SDL_TextureAccess access, int w, int h) {
    return make_texture(format, access, w, h);
}

SDL_Texture* SDL_CreateTextureWithProperties(SDL_Renderer*, SDL_PropertiesID props) {
    const auto format = SDL_PixelFormat(SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                                                              SDL_PIXELFORMAT_RGBA32));
    const int access = int(SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC));
    const int w = int(SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, 0));
    const int h = int(SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, 0));
    return make_texture(format, access, w, h);
}

void SDL_DestroyTexture(SDL_Texture* t) {
    if (!t) return;
    if (g_renderer) g_renderer->defer.drop_if(tex(t));
    if (tex(t)->gpu && g_renderer && g_renderer->gpu_dev) SDL_ReleaseGPUTexture(g_renderer->gpu_dev, tex(t)->gpu);
    if (g_renderer && g_renderer->pending_clear == &tex(t)->image) g_renderer->pending_clear = nullptr;
    if (g_renderer && g_renderer->target == tex(t)) g_renderer->target = nullptr;
    if (tex(t)->props) SDL_DestroyProperties(tex(t)->props);
    delete tex(t);
}

SDL_PropertiesID SDL_GetTextureProperties(SDL_Texture* t) {
    NxTexture* x = tex(t);
    if (!x->props) {
        x->props = SDL_CreateProperties();
        SDL_SetNumberProperty(x->props, SDL_PROP_TEXTURE_COLORSPACE_NUMBER, SDL_COLORSPACE_SRGB);
        SDL_SetNumberProperty(x->props, SDL_PROP_TEXTURE_ACCESS_NUMBER, x->access);
    }
    // nxpresent: the runtime's direct scan path asks for the SDL_GPUTexture behind the texture; create it on demand
    // (RGBA8 only) so it can copy the frame into it on the GPU.
    if (g_renderer && g_renderer->gpu_dev && !x->gpu && x->pub.format == SDL_PIXELFORMAT_RGBA32) {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        ci.width = Uint32(x->image.w);
        ci.height = Uint32(x->image.h);
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        if ((x->gpu = SDL_CreateGPUTexture(g_renderer->gpu_dev, &ci)) != nullptr) {
            x->gpu_live = true;
            SDL_SetPointerProperty(x->props, SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, x->gpu);
        }
    }
    return x->props;
}

bool SDL_UpdateTexture(SDL_Texture* t, const SDL_Rect* rect, const void* pixels, int pitch) {
    NxTexture* x = tex(t);
    if (x->gpu_live && g_renderer) { g_renderer->defer.drop_if(x); x->gpu_live = false; }  // CPU write: CPU is the truth
    if (g_renderer && g_renderer->pending_clear == &x->image) flush_clear(g_renderer);
    const SDL_Rect a = rect ? *rect : SDL_Rect{0, 0, x->image.w, x->image.h};
    for (int y = 0; y < a.h; ++y) {
        if (a.y + y < 0 || a.y + y >= x->image.h) continue;
        const int w = std::min(a.w, x->image.w - a.x);
        if (w <= 0) break;
        std::memcpy(x->image.at(a.x, a.y + y), static_cast<const uint8_t*>(pixels) + size_t(y) * size_t(pitch),
                    size_t(w) * 4);
    }
    return true;
}

bool SDL_LockTexture(SDL_Texture* t, const SDL_Rect* rect, void** pixels, int* pitch) {
    NxTexture* x = tex(t);
    if (x->gpu_live && g_renderer) { g_renderer->defer.drop_if(x); x->gpu_live = false; }
    if (g_renderer && g_renderer->pending_clear == &x->image) flush_clear(g_renderer);
    const int px = rect ? rect->x : 0, py = rect ? rect->y : 0;
    *pixels = x->image.at(px, py);
    *pitch = x->image.w * 4;
    return true;
}
void SDL_UnlockTexture(SDL_Texture*) {}

bool SDL_SetTextureBlendMode(SDL_Texture* t, SDL_BlendMode mode) {
    tex(t)->blend = mode;
    return true;
}
bool SDL_SetTextureScaleMode(SDL_Texture* t, SDL_ScaleMode mode) {
    tex(t)->linear = mode == SDL_SCALEMODE_LINEAR;
    return true;
}
bool SDL_SetTextureColorMod(SDL_Texture* t, Uint8 r, Uint8 g, Uint8 b) {
    tex(t)->mod.r = r / 255.f;
    tex(t)->mod.g = g / 255.f;
    tex(t)->mod.b = b / 255.f;
    return true;
}
bool SDL_SetTextureAlphaMod(SDL_Texture* t, Uint8 a) {
    tex(t)->mod.a = a / 255.f;
    return true;
}

// ---------------------------------------------------------------- surfaces (RGBA32 only)
SDL_Surface* SDL_CreateSurface(int w, int h, SDL_PixelFormat format) {
    auto* s = new SDL_Surface{};
    s->format = format;
    s->w = w;
    s->h = h;
    s->pitch = w * 4;
    s->pixels = new uint8_t[size_t(std::max(1, w * h * 4))]();
    s->refcount = 1;
    s->flags = 0;
    s->reserved = reinterpret_cast<void*>(1);  // owns pixels
    return s;
}

SDL_Surface* SDL_CreateSurfaceFrom(int w, int h, SDL_PixelFormat format, void* pixels, int pitch) {
    auto* s = new SDL_Surface{};
    s->format = format;
    s->w = w;
    s->h = h;
    s->pitch = pitch;
    s->pixels = pixels;
    s->refcount = 1;
    s->reserved = nullptr;
    return s;
}

SDL_Surface* SDL_ConvertSurface(SDL_Surface* src, SDL_PixelFormat format) {
    if (!src) return nullptr;
    SDL_Surface* d = SDL_CreateSurface(src->w, src->h, format);
    const bool swap = (src->format == SDL_PIXELFORMAT_BGRA32) != (format == SDL_PIXELFORMAT_BGRA32);
    for (int y = 0; y < src->h; ++y) {
        const uint8_t* s = static_cast<const uint8_t*>(src->pixels) + size_t(y) * size_t(src->pitch);
        uint8_t* o = static_cast<uint8_t*>(d->pixels) + size_t(y) * size_t(d->pitch);
        std::memcpy(o, s, size_t(src->w) * 4);
        if (swap)
            for (int x = 0; x < src->w; ++x) std::swap(o[x * 4], o[x * 4 + 2]);
    }
    return d;
}

void SDL_DestroySurface(SDL_Surface* s) {
    if (!s) return;
    if (s->reserved) delete[] static_cast<uint8_t*>(s->pixels);
    delete s;
}

bool SDL_SaveBMP(SDL_Surface*, const char*) {
    SDL_SetError("nx: SDL_SaveBMP not available");
    return false;
}

}  // extern "C"
