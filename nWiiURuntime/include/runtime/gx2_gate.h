#pragma once
// nxgate (2026-12-23) NWIIU_GX2_GATE=own (default off): GX2 state setters of the GX2 thread skip the big HLE gate.
//
// With parallel guest cores every HLE call takes the one gate (machine_host_threads.cpp). Yoshi's main thread makes
// most of its 13-17 k imports per frame into GX2, and each one queues behind whatever the Cafe 0+2 worker (sound,
// poller, job threads) holds. GX2 state is touched by GX2 handlers, by Gx2Runtime::on_guest_copy (memcpy family,
// any thread) and at the run boundary (workers parked). So a second, GX2-only lock (the "GX2 lock") is enough to
// keep GX2 state consistent for handlers that touch nothing else:
//
//   kind own    reviewed setters below: write Gx2Runtime bind state / the per-core display-list recorder and read
//               guest memory; never block, reschedule, notify the renderer / SDL main thread, touch scheduler,
//               coreinit, AX or the memory map. The owner thread takes ONLY the GX2 lock for them.
//   kind gx2    every other gx2 import: big gate, then the GX2 lock (draws notify the renderer, DrawDone waits,
//               swaps run work on the SDL main thread, display lists replay ...).
//   on_guest_copy: GX2 lock inside the big gate (it reads the bind state and edits the recorded-list table).
//
// Lock order: big gate -> GX2 lock. Code that holds only the GX2 lock never takes the big gate (own handlers
// never call back into HLE). The GX2 lock is re-entrant per thread through t_held (a gx2 handler that copies
// guest memory reaches on_guest_copy while holding it).
//
// Owner thread: the first guest thread that makes an own-kind call. An own-kind call from any other guest thread
// takes the big gate + GX2 lock (safe, just slower) and is logged once ("nxgate: GX2 setter from a second
// thread"). Words: off by default; refused (logged) without the import cache (NWIIU_GX2_LEAN import bit), since
// the kind is cached per import slot.
// Kept out of executor.h / machine.h: those are in the header closure of the generated shards.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace nwii::runtime::gx2gate {

enum Kind : uint8_t { kNone = 0, kGx2 = 1, kOwn = 2, kOwnDraw = 3, kOffgate = 4 };

// nxgx2cap NWIIU_NX_GX2_OFFGATE=1 (default off; needs the GX2 gate active: NWIIU_GX2_GATE=own|draw + import cache):
// GX2EndDisplayList and GX2CopyDisplayList of ANY guest thread (not only the GX2 owner) enter on the GX2 lock alone.
// Their work is the recorded-list table, the calling core's recorder, the replay arena and the list-page bits:
// all guarded by the GX2 lock once the gate is active (on_guest_copy / list calls / swaps take it too). The parts
// that need the big gate trade up with escalate_to_big() (GX2 lock released first, so lock order holds):
//   End   the outermost End's unpin_current_core (scheduler state), after the table work;
//   Copy  everything except "append a recorded list into this core's recording": the PM4 shader patch when the
//         guest buffer decodes to anything (shader cache + allocator), and the copy-replay of a list.
// Census: nxgate line gains " offgate=take:<n/f>,trade:<n/f>,pm4:<n/f>".
// -1 = follow NWIIU_NX_GX2_OFFGATE, 0 = off, 1 = on (tests).
inline std::atomic<int>& offgate_override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
inline void set_offgate_override(int mode) { offgate_override_storage().store(mode, std::memory_order_relaxed); }
inline bool offgate_word() {
    const int forced = offgate_override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return forced != 0;
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_NX_GX2_OFFGATE");
        return v != nullptr && v[0] == '1' && v[1] == '\0';
    }();
    return on;
}
// The host threads accepted the word (GX2 gate active). Handlers read this, never the word.
bool offgate_active();
// Counters (census line, tests): GX2-lock-only entries, trade-ups to the big gate, PM4 decodes that traded up.
uint64_t offgate_takes();
uint64_t offgate_trades();
uint64_t offgate_pm4();
void note_offgate_trade();
void note_offgate_pm4();
// tests only (negative control): Copy skips the PM4 patch even when the buffer decodes to something.
inline std::atomic<bool>& offgate_skip_pm4_for_test() {
    static std::atomic<bool> v{false};
    return v;
}

// NWIIU_GX2_GATE=draw (second tier, opt-in): also draws, display-list calls and clears of the owner thread take
// only the GX2 lock, and only with the live render thread (render_live: their renderer event runs on the calling
// thread, never on the SDL main thread). hw37: the main thread's draw capture (replay_display_list,
// scan_index_range, snapshot, memmove) is 19-28 ms of its ~70 ms/f gate hold, which starves the core-2 worker.
// Their handlers touch Gx2Runtime + the renderer's guest-side capture state (owner thread only) and guest memory;
// Begin/EndDisplayList (pin the Cafe core), DrawDone / swaps / waits stay kGx2.
inline constexpr std::string_view kDrawTier[] = {
    "GX2DrawEx", "GX2DrawIndexedEx", "GX2DrawIndexedEx2", "GX2CallDisplayList", "GX2DirectCallDisplayList",
    "GX2ClearColor", "GX2ClearBuffersEx", "GX2ClearDepthStencilEx",
};

// NWIIU_SAMPLER_VALUE maps guest memory on the first sampler bind: samplers stay kGx2 with it on.
inline bool sampler_value_word() {
    const char* v = std::getenv("NWIIU_SAMPLER_VALUE");
    return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0');
}

// Tests: symbols with this prefix in module gx2 count as own setters (synthetic handlers; real names are taken).
inline constexpr std::string_view kTestOwnPrefix = "NXGATE_TEST_OWN";

inline Kind classify(std::string_view module, std::string_view symbol, bool sampler_value = false) {
    if (module != "gx2") return kNone;
    if (symbol.starts_with(kTestOwnPrefix)) return kOwn;
    static constexpr std::string_view kOwnSetters[] = {
        // uniforms / blocks (state_.uniforms, *_uniform_blocks)
        "GX2SetVertexUniformReg", "GX2SetPixelUniformReg", "GX2SetVertexUniformBlock", "GX2SetPixelUniformBlock",
        "GX2SetGeometryUniformBlock",
        // textures, attribute buffers, shaders (bind_* helpers: validate_range + one state word)
        "GX2SetPixelTexture", "GX2SetVertexTexture", "GX2SetAttribBuffer", "GX2SetVertexShader", "GX2SetPixelShader",
        "GX2SetFetchShader", "GX2SetShaderModeEx",
        // fixed-function register setters (state_ words only)
        "GX2SetColorControl", "GX2SetColorControlReg", "GX2SetBlendControl", "GX2SetBlendControlReg",
        "GX2SetBlendConstantColor", "GX2SetBlendConstantColorReg", "GX2SetDepthStencilControl",
        "GX2SetDepthStencilControlReg", "GX2SetStencilMask", "GX2SetStencilMaskReg", "GX2SetPolygonControl",
        "GX2SetPolygonControlReg", "GX2SetPolygonOffset", "GX2SetPolygonOffsetReg", "GX2SetCullOnlyControl",
        "GX2SetDepthOnlyControl", "GX2SetAlphaTest", "GX2SetAlphaTestReg", "GX2SetAlphaToMask",
        "GX2SetTargetChannelMasks", "GX2SetTargetChannelMasksReg", "GX2SetScissor", "GX2SetScissorReg",
        "GX2SetViewport", "GX2SetViewportReg", "GX2SetRasterizerClipControl", "GX2SetRasterizerClipControlEx",
        "GX2SetPrimitiveRestartIndex", "GX2SetPointLimits",
    };
    for (const auto s : kOwnSetters)
        if (s == symbol) return kOwn;
    if (!sampler_value && symbol == "GX2SetPixelSampler") return kOwn;
    if ((symbol == "GX2EndDisplayList" || symbol == "GX2CopyDisplayList") && offgate_word()) return kOffgate;
    for (const auto s : kDrawTier)
        if (s == symbol) return kOwnDraw;
    return kGx2;
}

// fableF2 REC (NWIIU_GX2_REC=1|check, default off): the recordable gx2 imports. While the calling Cafe core
// records a display list (GX2BeginDisplayListEx .. GX2EndDisplayList) their handler only appends the call to that
// core's unfinished list (gx2_command_handler.h). Single source: CafeRuntime::register_handler installs the record
// wrapper exactly for these, and the import cache flags them (kRecordable) for HleGate::enter().
inline bool is_query_or_setup(std::string_view symbol) {
    return symbol.starts_with("GX2Get") || symbol.starts_with("GX2Calc") || symbol.starts_with("GX2Init") ||
           symbol.starts_with("GX2QueryGet") || symbol.starts_with("GX2Temp") || symbol.starts_with("GX2Sample") ||
           symbol.starts_with("GX2GPUTime") || symbol.starts_with("GX2DebugTag") ||
           symbol == "GX2SurfaceIsCompressed" || symbol == "GX2SetDefaultAllocator" ||
           symbol == "GX2CopyDisplayList" || symbol == "GX2SetSurfaceSwizzle" || symbol == "GX2SetEventCallback" ||
           symbol == "GX2Flush" || symbol == "GX2DrawDone" || symbol == "GX2WaitForVsync" ||
           symbol == "GX2SwapScanBuffers" || symbol == "GX2SetTVBuffer" || symbol == "GX2SetDRCBuffer" ||
           symbol == "GX2SetTVEnable" || symbol == "GX2SetDRCEnable" || symbol == "GX2SetTVScale" ||
           symbol == "GX2SetDRCScale" || symbol == "GX2SetSwapInterval" || symbol == "GX2SetDRCGamma" ||
           symbol == "GX2Shutdown" ||
           // tphd-gx2: setup / debug calls and the tiling aperture (returns values)
           symbol == "GX2SetTVGamma" || symbol == "GX2SetMiscParam" || symbol == "GX2PrintGPUStatus" ||
           symbol == "GX2RSetAllocator" || symbol == "GX2RGetDebugOptions" || symbol == "GX2SetDebugMode" ||
           symbol == "GX2LogSetMisc" || symbol == "GX2RInvalidateSurface" ||
           symbol.starts_with("GX2RCreate") || symbol.starts_with("GX2RDestroy") ||
           symbol.starts_with("GX2RLock") || symbol.starts_with("GX2RUnlock") ||
           symbol.starts_with("GX2RGet") || symbol == "GX2RBufferExists" || symbol == "GX2RSurfaceExists" ||
           symbol == "GX2ResolveAAColorBuffer" || symbol == "GX2AllocateTilingApertureEx" ||
           symbol == "GX2FreeTilingAperture";
}
inline bool records_display_command(std::string_view module, std::string_view symbol) {
    // Queries, setup routines, and list-copy helpers execute immediately; only GPU state/draw calls belong in the
    // deferred command stream.
    return module == "gx2" && symbol != "GX2BeginDisplayListEx" && symbol != "GX2GetCurrentDisplayList" &&
           symbol != "GX2EndDisplayList" && symbol != "GX2PatchDisplayList" && !is_query_or_setup(symbol);
}
// Flag bit on the cached kind (ImportBinding::gx2, t_kind): the import is recordable. enter() masks it off.
inline constexpr uint8_t kRecordable = 0x80;
inline constexpr uint8_t kKindMask = 0x7F;
inline uint8_t cached_kind(std::string_view module, std::string_view symbol, bool sampler_value) {
    return static_cast<uint8_t>(classify(module, symbol, sampler_value) |
                                (records_display_command(module, symbol) ? kRecordable : 0));
}

// -1 = follow NWIIU_GX2_REC, 0 = off, 1 = on, 2 = check (tests).
inline std::atomic<int>& rec_override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
inline void set_rec_override(int mode) { rec_override_storage().store(mode, std::memory_order_relaxed); }
// NWIIU_GX2_REC: 0 = off, 1 = on, 2 = check (+ per-slot host-thread assert, rec_fallback / unwrapped log lines).
// The record tier needs the GX2 gate (NWIIU_GX2_GATE=own|draw with the import cache); refused (logged) otherwise.
inline int rec_word() {
    const int forced = rec_override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return forced;
    static const int level = [] {
        const char* v = std::getenv("NWIIU_GX2_REC");
        if (v == nullptr) return 0;
        if (std::strcmp(v, "1") == 0) return 1;
        if (std::strcmp(v, "check") == 0) return 2;
        return 0;
    }();
    return level;
}
// Record tier state of the calling thread: 0 = not in it, 1 = enter() took it (no lock), 2 = the record wrapper
// was reached (display_command_handler). leave() resets it; 1 at leave() = the handler was not the record wrapper.
extern thread_local uint8_t t_rec;
// The record wrapper found no active list after all while the thread is in the record tier (no lock held): take
// the big gate + GX2 lock before the immediate handler runs (counted as rec_fallback, expected 0). Returns true
// when the locks were taken.
bool escalate_rec_to_big();
// Totals since process start (tests, census line).
uint64_t rec_fallbacks();
uint64_t rec_unwrapped();
uint64_t rec_slot_foreign();

// fableF2 SEG (NWIIU_GX2_SEG=1|check, default off; needs the draw tier active, boot line gx2_gate=draw): the owner
// thread replays a display list that entered on the GX2 lock alone in runs. Commands outside the own/draw tier
// take the big gate for their run only (seg_need_big), own/draw runs and nested list calls drop it again
// (seg_drop_big), and a thread that holds the big gate and waits for the GX2 lock gets it at nested-call
// boundaries and every 64 commands (seg_yield). A "window" = the GX2 lock was released and taken again: other
// threads may have run gated GX2 calls in between (the replay revalidates its recording afterwards).
// -1 = follow NWIIU_GX2_SEG, 0 = off, 1 = on, 2 = check (tests).
inline std::atomic<int>& seg_override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
inline void set_seg_override(int mode) { seg_override_storage().store(mode, std::memory_order_relaxed); }
inline int seg_word() {
    const int forced = seg_override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return forced;
    static const int level = [] {
        const char* v = std::getenv("NWIIU_GX2_SEG");
        if (v == nullptr) return 0;
        if (std::strcmp(v, "1") == 0) return 1;
        if (std::strcmp(v, "check") == 0) return 2;
        return 0;
    }();
    return level;
}
// Called around a window (check mode: bind-state hash before the release / after the re-take).
struct SegHook {
    void* ctx;
    void (*before)(void* ctx);
    void (*after)(void* ctx);
};
// 0 = off, 1 = on, 2 = check: the SEG word as the host threads accepted it (0 without the draw tier).
int seg_active();
// The calling thread may replay segmented now: SEG active, outermost HLE call, entered on the GX2 lock alone (or
// holds the big gate only because SEG took it).
bool seg_can();
// Needs the big gate for the next command: 0 = already held, 1 = taken with try_lock (no window), 2 = taken
// through a window (GX2 lock released, big gate, GX2 lock), -1 = not in a segmented replay (nothing done).
int seg_need_big(const SegHook* hook);
// Releases the big gate if SEG took it (no window).
void seg_drop_big();
// Hands the GX2 lock to a blocked waiter (window) when there is one and the big gate is not held; true = window.
bool seg_yield(const SegHook* hook);
// tests only (gx2_gate_seg_test negative controls): seg_need_big stays on the GX2 lock.
inline std::atomic<bool>& seg_big_disabled_for_test() {
    static std::atomic<bool> v{false};
    return v;
}
// Thread + import that last took the GX2 lock on the gated path (check-mode report).
uint32_t seg_last_gated_thread();
uint32_t seg_last_gated_pc();

// -1 = follow NWIIU_GX2_GATE, 0 = off, 1 = own (tests).
inline std::atomic<int>& override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
inline void set_override(int mode) { override_storage().store(mode, std::memory_order_relaxed); }
// 0 = off, 1 = own (setters), 2 = draw (setters + kDrawTier). Override: -1 = follow NWIIU_GX2_GATE.
inline int word_level() {
    const int forced = override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return forced;
    static const int level = [] {
        const char* v = std::getenv("NWIIU_GX2_GATE");
        if (v == nullptr) return 0;
        if (std::strcmp(v, "own") == 0) return 1;
        if (std::strcmp(v, "draw") == 0) return 2;
        return 0;
    }();
    return level;
}
inline bool word_on() { return word_level() != 0; }

// Set by the executor right before HleGate::enter() (the import's cached kind and pc); consumed by enter().
extern thread_local uint8_t t_kind;
extern thread_local uint32_t t_pc;

// The GX2 lock for code outside the gate path (Gx2Runtime::on_guest_copy). No-op when the word is off or the
// calling thread already holds it.
void lock_for_copy();
void unlock_for_copy();
// nxL3 (draw tier): a handler that entered on the GX2 lock only (owner thread, own/draw kind) and finds out it
// needs the big gate after all (GX2CallDisplayList of a list that holds gated commands) trades up: GX2 lock
// released, big gate taken, GX2 lock taken again (lock order big -> GX2). The handler must not have touched GX2
// state yet and must look its inputs up again afterwards. Returns true when the trade happened; false = the
// thread already holds the big gate (or no gate is in use).
bool escalate_to_big();
// tests only: the trade-up refused (negative control of gx2_gate_draw_test).
inline std::atomic<bool>& escalation_disabled_for_test() {
    static std::atomic<bool> v{false};
    return v;
}

struct CopyGuard {
    bool taken;
    CopyGuard();
    ~CopyGuard();
    CopyGuard(const CopyGuard&) = delete;
    CopyGuard& operator=(const CopyGuard&) = delete;
};

}  // namespace nwii::runtime::gx2gate
