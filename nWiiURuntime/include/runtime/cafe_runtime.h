#pragma once

#include <chrono>

#include "runtime/state_archive.h"

#include "runtime/executor.h"
#include "runtime/cafe_proc_ui.h"
#include "runtime/cafe_padscore.h"
#include "runtime/cafe_act.h"
#include "runtime/gx2_runtime.h"
#include "runtime/pad_latch.h"
#include "runtime/pad_popup.h"
#include "runtime/padkit/padkit.h"
#include "runtime/stick_dpad.h"
#include "runtime/vpad_input.h"
#include "runtime/ax_offload.h"

#include <array>
#include <optional>
#include <exception>
#include <atomic>
#include <string_view>
#include <mutex>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>

namespace nwii::runtime {
class Machine;
struct AxCapture;
class CafeRuntime {
public:
    explicit CafeRuntime(ExecutionImage& image);
    ~CafeRuntime();
    void attach_machine(Machine& machine) {
        machine_ = &machine;
        gx2_.attach_machine(machine);
    }
    void register_handler(std::string module, std::string symbol,
                          HleHandler handler);
    // The registered (wrapped) handler, nullptr if none (tests bind late-registered imports with it).
    const HleHandler* find_handler(const std::string& module, const std::string& symbol) const {
        const auto m = handlers_.find(module);
        if (m == handlers_.end()) return nullptr;
        const auto h = m->second.find(symbol);
        return h == m->second.end() ? nullptr : &h->second;
    }
    // pmstall NWIIU_HOT_IMPORT: a gate-free fast path for module::symbol, bound next to its handler by
    // register_imports (never for guest redirects or missing-import stubs).
    void register_fast_handler(const std::string& module, const std::string& symbol, FastHleBinding binding) {
        fast_handlers_[module + "::" + symbol] = binding;
    }
    // best5d: AX voice calls made with a NULL voice (ignored, return 0) - see is_ax_voice_call.
    uint64_t ax_null_voice_calls() const { return ax_null_voice_calls_.load(std::memory_order_relaxed); }
    // snd_core functions whose first argument is an AXVoice* (not acquire / global queries).
    static bool is_ax_voice_call(std::string_view symbol) {
        return symbol.starts_with("AXSetVoice") || symbol.starts_with("AXGetVoice") ||
               symbol.starts_with("AXCheckVoice") || symbol.starts_with("AXIsVoice") ||
               symbol == "AXVoiceBegin" || symbol == "AXVoiceEnd" || symbol == "AXVoiceIsProtected" ||
               symbol == "AXFreeVoice";
    }
    void register_imports(Executor& executor,
                          const std::map<uint32_t, uint32_t>& guest_imports = {}) const;
    void service_audio_frame();
    void service_audio_clock(uint64_t monotonic_ns, uint32_t restart_ms = 100);
    // nxbest3 NWIIU_AUDIO_DEVICE_CLOCK (runtime/audio_pace.h): queue exactly `frames` AX frames.
    void service_audio_frames(uint32_t frames);
    // nxaudio3: AX frames queued by service_audio_* whose callbacks have not begun (still to be produced)
    uint32_t audio_frames_pending() const;
    // kavintake: finished AX frames not yet popped by the renderer (audio_pace.h in_flight_samples).
    uint32_t audio_frames_ready() const { return static_cast<uint32_t>(audio_count_); }
    // nxaudio4 NWIIU_AUDIO_DIRECT (runtime/audio_pace.h, Direct): an audio service point at the scheduler's interrupt
    // boundary (Machine::run, next to the guest alarms; under the HLE gate with host threads). Calls the installed
    // service at most once per period of wall time; nothing installed = one load + branch.
    using AudioPointFn = void (*)(void* context, uint64_t now_ns);
    void set_audio_point(AudioPointFn fn, void* context, uint64_t period_ns) {
        audio_point_ctx_ = context;
        audio_point_period_ns_ = period_ns;
        audio_point_fn_ = fn;
    }
    void audio_point() {
        if (audio_point_fn_ == nullptr) return;
        const uint64_t now = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        if (now - audio_point_last_ns_ < audio_point_period_ns_) return;
        audio_point_last_ns_ = now;
        audio_point_fn_(audio_point_ctx_, now);
    }
    bool audio_point_installed() const { return audio_point_fn_ != nullptr; }
    // nxtimedpark (timed_park.h): steady-clock ns of the next due point (0 = none installed).
    uint64_t audio_point_due_ns() const {
        return audio_point_fn_ == nullptr ? 0 : audio_point_last_ns_ + audio_point_period_ns_;
    }
    // a swap-time service counts as a point (the next scheduler point waits a full period)
    void note_audio_point(uint64_t now_ns) { audio_point_last_ns_ = now_ns; }
    void set_audio_profile(bool enabled) { audio_profile_.store(enabled, std::memory_order_relaxed); }
    bool audio_profile() const { return audio_profile_.load(std::memory_order_relaxed); }
    void set_audio_bulk(bool enabled) { audio_bulk_ = enabled; }
    void set_audio_aux_enabled(bool enabled) { audio_aux_enabled_ = enabled; }
    // nxbest3 NWIIU_AX_SILENT (default = NWIIU_MUTE): nobody hears the AX output, so per AX frame only the
    // guest frame callbacks run and the voices advance (offset / playing / loop state the guest reads, exactly as
    // the mix would move them); no sample decode, bus mix, aux/final-mix callbacks, final-mix upsample or host
    // capture. pop_audio_frame() then never returns a frame.
    void set_audio_silent(bool silent) { audio_silent_ = silent; }
    bool audio_silent() const { return audio_silent_; }
    static bool audio_silent_from_env(const char* ax_silent, const char* mute);
    uint64_t audio_silent_frames() const { return audio_silent_frames_; }
    void reset_audio_host_clock() { audio_host_ns_ = audio_host_fraction_ = 0; }
    static constexpr size_t kAudioFrameSamples = 144 * 2;
    void capture_audio_frame(uint32_t data);
    void prepare_audio_frame(uint32_t data);
    bool pop_audio_frame(
        std::array<int16_t, kAudioFrameSamples>& samples);
    enum class AudioCallbackStage { none, begin, aux, final };
    uint64_t audio_generation() const { return audio_generation_; }
    bool audio_callback_current(AudioCallbackStage stage, uint32_t data,
                                uint32_t function, uint32_t user_data) const;
    void begin_audio_callback(AudioCallbackStage stage, uint32_t data);
    void end_audio_callback(AudioCallbackStage stage, uint32_t data);
    // nxcbgate NWIIU_CB_UNGATED (runtime/cb_ungated.h): the AX host state is also guarded by the AX lock, so the
    // stage work of a borrowed callback can run without the big gate. Every AX import (snd_core / sndcore2 /
    // snd_user / snduser2) and every audio entry point below takes it while it is on; lock order gate -> AX lock.
    // The constructor turns it on when the word is set; tests may switch it before the first AX frame.
    void set_ax_lock(bool on) { ax_lock_on_ = on; }
    bool ax_lock() const { return ax_lock_on_; }
    // The deferred stage work: false (nothing done) when AXInit / AXQuit moved the generation since the pick.
    bool begin_audio_callback_at(AudioCallbackStage stage, uint32_t data, uint64_t generation);
    bool prepare_audio_frame_at(uint32_t data, uint64_t generation);
    // Whether prepare_audio_frame(data) does any work (the legacy mix + finish of the TV final-mix buffer).
    static bool prepare_audio_frame_works(uint32_t data);
    // The AX frame callback or one of the app frame callbacks (the kind counter's "axframe").
    bool is_audio_frame_callback(uint32_t function) const;
    // Test-only negative control: the deferred job then runs without the AX lock (TSan must flag the race).
    void set_ax_lock_skip_in_job_for_test(bool skip) { ax_lock_skip_job_ = skip; }
    // fable-L2 NWIIU_NX_AUDIO_OFFLOAD (default off; runtime/ax_offload.h). Per AX frame the guest thread only
    // snapshots the playing voices, moves their positions / ramps in closed form and copies finished planes; the
    // sample decode and the bus mix run on a worker thread (mode thread: the mix of frame n is carried by frame
    // n + delay) or on the guest thread (mode lean: same frame, same guest memory as the stock mix). Planes that
    // are silent and already zero in guest memory are not rewritten. Guest callbacks and their order are untouched.
    // Call before the first AX frame (tests); the constructor reads the env words.
    void set_ax_offload(axoff::Mode mode, uint32_t delay_frames = axoff::kDefaultDelay, bool verify = false);
    axoff::Mode ax_offload_mode() const;
    struct AxOffloadStats {
        uint64_t frames{};          // AX frames through the offload path
        uint64_t waits{};           // frames where the guest thread blocked for the worker
        uint64_t wait_ns{};         // guest-thread time inside the worker join (spin + block)
        uint64_t mix_ns{};          // decode + bus mix time (worker thread, or guest thread in mode lean)
        uint64_t planes_written{};  // guest-memory plane writes
        uint64_t planes_skipped{};  // silent planes left as they were
        uint64_t fast_voices{};     // voice frames advanced in closed form
        uint64_t slow_voices{};     // voice frames advanced sample by sample (near an end / loop point)
        uint64_t verify_failures{}; // NWIIU_NX_AUDIO_OFFLOAD_VERIFY: a skipped plane was not zero in guest memory
        uint64_t syncs{};           // ax_offload_sync drains (thread mode: savestate save / load only)
    };
    AxOffloadStats ax_offload_stats() const;
    // Finishes every posted mix job and folds the worker's ADPCM history back into the voices (savestate, tests).
    void ax_offload_sync();
    // Hash of every AX voice's host state (tests; `decode_state` adds the ADPCM history / predictor).
    uint64_t ax_voice_digest(bool decode_state) const;
    void set_vpad_input(VpadInput input);
    void set_vpad_buttons(uint32_t buttons);
    void set_vpad_sticks(float lx, float ly, float rx = 0, float ry = 0);
    // macyoshi2p NWIIU_PLAYERS: players 2-4 (index 0..2), set by the host once
    // per frame; nullopt = no controller for that player.
    void set_player_inputs(const std::array<std::optional<VpadInput>, 3>& players);
    // nu-pad fast path: a second, independently published pad sample (the pad
    // poll thread). VPADRead / KPAD read merge it with the main-thread sample
    // at read time, lock-free. nullptr = off (the main sample only).
    void set_fast_pad(const SeqLatch<VpadInput>* latch) { fast_pad_ = latch; }
    void set_fast_pad_downs(std::atomic<uint32_t>* downs) { fast_pad_downs_ = downs; }
    void set_fast_pad_down_counts(std::atomic<uint8_t>* counts) { fast_pad_down_counts_ = counts; }
    // The host pad as the guest sees it now (main sample merged with the fast one).
    VpadInput host_pad_sample() const;
    // asa-look NWIIU_PAD_POPUP=<Wii U button>[:<ms>] (a title profile row; ASA X:2000): a hold of that GamePad button
    // toggles the GamePad panel pop-up (the renderer polls pad_popup_toggles()); the game gets the button only as a
    // short press after its release (pad_popup.h). Applied to the buttons VPADRead reports (host pad + pad script).
    uint32_t apply_pad_popup(uint32_t held, uint64_t now_ns);  // now_ns 0 = steady clock now
    uint64_t pad_popup_hold_ms() const;
    uint64_t pad_popup_toggles() const { return pad_popup_toggles_.load(std::memory_order_acquire); }
    float pad_popup_progress() const { return pad_popup_progress_.load(std::memory_order_relaxed); }
    // The word's button name ("X"), nullptr when off.
    const char* pad_popup_button() const;
    // input-lib2 NWIIU_PAD_POINTER=<auto|on|nogyro|off>[,key=value]... (padkit/pointer.h; needs NWIIU_PAD_POPUP):
    // while the panel is popped up, a cursor on it (right stick, D-pad, the controller's gyro on a big screen, the
    // mouse); A = a touch where it is (hold = drag), B = back. NWIIU_PAD_HOTSPOTS, NWIIU_PAD_TOUCH_MARK (dot + the
    // "PAD-TOUCH" log line). Off (unset): VPADRead is exactly the pop-up word's.
    bool pad_pointer_enabled() const;
    // The renderer's side (render thread, every frame): the panel is popped up now; the window fills its display.
    void set_pad_panel_state(bool popped, bool fullscreen) {
        pad_popped_.store(popped, std::memory_order_release);
        pad_fullscreen_.store(fullscreen, std::memory_order_relaxed);
    }
    // The controller's gyro as the pointer takes it (padkit::pointer::sdl_turn: turns/s, right / down); live = the
    // controller has a gyro and reported it this frame. Render thread.
    void set_pointer_gyro(float yaw, float pitch, bool live) {
        pointer_gyro_yaw_.store(yaw, std::memory_order_relaxed);
        pointer_gyro_pitch_.store(pitch, std::memory_order_relaxed);
        pointer_gyro_live_.store(live, std::memory_order_release);
    }
    // What the renderer draws over the popped panel: the cursor and the dot where the guest got its last touch.
    struct PadPointerView { bool cursor = false; float u = 0.5f, v = 0.5f, mark_alpha = 0, mark_u = 0, mark_v = 0; };
    PadPointerView pad_pointer_view() const;
    // One VPADRead's pop-up + pointer (one lock: several guest cores read). In: the buttons after the host pad and the
    // script, the right stick, the touch the glue has (raw VPAD values). Out: the buttons, the stick taken or not,
    // the touch the guest gets. now_ns 0 = steady clock now; tests pass their own times.
    struct PadPointerIo {
        uint32_t buttons = 0;
        float rx = 0, ry = 0;
        uint16_t touch_x = 0, touch_y = 0;
        bool touch_down = false;
        bool panel = true;       // a GamePad picture that can pop up (false: Pro Controller only)
    };
    void apply_pad_pointer(PadPointerIo& io, uint64_t now_ns);
    // nu-pad: stick -> hold bits for one VPADRead (VPAD_STICK_{L,R}_EMULATION_*
    // always; the d-pad bits when NWIIU_STICK_DPAD names the GamePad).
    uint32_t stick_hold_bits(float lx, float ly, float rx, float ry);
    // Stick emulation parameters the guest set (VPADSetCrossStickEmulationParamsL).
    struct CrossStickParams { float rotation{}, range{}, radius{}; bool set{}; };
    const CrossStickParams& cross_stick_params_l() const { return cross_stick_l_; }
    void set_stick_dpad_modes(stick_dpad::Modes modes) { stick_modes_ = modes; }
    void queue_vpad_touch(uint16_t x, uint16_t y, bool down, bool motion,
                          uint64_t arrival_us = 0);
    void cancel_vpad_touch();
    // nustate (savestate.h): AX voices + callbacks, pad edge state, proc_ui,
    // padscore, act, GX2. The host audio ring restarts empty.
    void state_io(state::Archive& ar);
    Gx2Runtime& gx2() { return gx2_; }
    const Gx2Runtime& gx2() const { return gx2_; }
    CafeProcUi& proc_ui() { return proc_ui_; }
    const CafeProcUi& proc_ui() const { return proc_ui_; }
    CafePadscore& padscore() { return padscore_; }
    const CafePadscore& padscore() const { return padscore_; }
    CafeAct& act() { return act_; }
    const CafeAct& act() const { return act_; }

private:
    struct AxVoice {
        bool acquired{};
        bool playing{};
        bool looping{};
        bool streaming{};
        bool protected_state{};
        uint16_t format{};
        uint16_t volume{0x8000};
        int16_t volume_delta{};
        uint32_t data{};
        // Current, loop and end addresses can refer to different stream blocks.
        // data remains the API's reference base for non-Ex offsets.
        uint32_t sample_data{};
        uint32_t loop_data{};
        uint32_t end_data{};
        uint32_t loop_offset{};
        uint32_t end_offset{};
        uint32_t current_offset{};
        uint32_t loop_count{};
        uint32_t ratio{0x10000};
        uint32_t fraction{};
        uint16_t pred_scale{};
        std::array<int16_t, 16> coefficients{};
        std::array<int16_t, 2> previous{};
        uint16_t loop_pred_scale{};
        std::array<int16_t, 2> loop_previous{};
        struct ChannelMix {
            std::array<uint16_t, 4> volume{};
            std::array<int16_t, 4> delta{};
        };
        // Device, device instance, channel, then main/Aux A/B/C.
        std::array<std::array<std::array<ChannelMix, 6>, 2>, 2> mix{};
    };
    AxVoice& ax_voice(uint32_t address);
    void trace_audio_voice(const char* operation, const CPUContext& cpu, const AxVoice& voice);
    int16_t decode_audio_sample(AxVoice& voice);
    static int16_t ax_decode_sample(const GuestMemory& memory, AxVoice& voice);
    static bool ax_advance_voice(const GuestMemory& memory, AxVoice& voice);
    struct AxMixJob;
    struct AxOffloadState;
    static void ax_run_mix_job(const GuestMemory& memory, AxMixJob& job, AxOffloadState& state);
    bool ax_advance_voice_params(AxVoice& voice);
    void ax_offload_begin();
    void ax_offload_finish(size_t device);
    void ax_offload_clear(size_t device);
    void ax_offload_restart();
    void ax_offload_guest_aux(uint32_t data);
    void ax_offload_verify_zero(uint32_t samples);
    bool ax_offload_host_final() const;
    uint32_t ax_offload_final_count() const;
    const std::array<std::array<int32_t, 144>, 2>& ax_offload_final_planes() const;
    uint32_t ax_off_delay() const;
    bool ax_off_verify() const;
    bool advance_audio_voice(AxVoice& voice);
    void skip_audio_header(AxVoice& voice);
    bool advance_audio_voice_silent(AxVoice& voice);
    void advance_audio_frame_silent();
    void mix_audio_frame();
    void finish_audio_device(size_t device);
    void queue_audio_samples(uint32_t samples);
    ExecutionImage& image_;
    Machine* machine_{};
    std::array<uint32_t, 2> final_mix_callbacks_{};
    std::map<uint32_t, uint32_t> device_upsample_stages_;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>,
             std::pair<uint32_t, uint32_t>> aux_callbacks_;
    std::array<uint16_t, 3> device_volume_{};
    std::array<std::array<uint16_t, 3>, 3> aux_return_volume_{};
    std::array<std::array<bool, 3>, 3> aux_processed_{};
    uint64_t audio_generation_{};
    std::array<uint32_t, 64> app_frame_callbacks_{};
    uint32_t frame_callback_{};
    uint8_t frame_core_{3};
    std::array<uint8_t, 64> app_frame_cores_{};
    uint32_t exceed_callback_{};
    uint32_t drcvs_mode_{};
    int32_t audio_protect_depth_{};
    uint32_t audio_sample_phase_{};
    bool audio_initialized_{};
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, uint32_t> remix_matrices_;
    uint16_t audio_renderer_samples_{144};
    uint64_t audio_host_ns_{};
    uint64_t audio_host_fraction_{};
    bool audio_aux_enabled_{true};
    bool audio_bulk_{};
    bool audio_silent_{};
    uint64_t audio_silent_frames_{};
    std::atomic<bool> audio_profile_{};
    AudioPointFn audio_point_fn_{};   // nxaudio4
    void* audio_point_ctx_{};
    uint64_t audio_point_period_ns_{};
    uint64_t audio_point_last_ns_{};
    std::shared_ptr<AxCapture> audio_capture_;
    std::atomic<uint64_t> ax_null_voice_calls_{0};  // best5d
    std::array<AxVoice, 96> ax_voices_{};
    // fable-L2: the guest (re)set this voice's ADPCM history / predictor since the last mix snapshot.
    std::array<bool, 96> ax_decode_reset_{};
    std::unique_ptr<AxOffloadState> ax_off_;
    // nxcbgate: see set_ax_lock. Recursive: an AX import may reach another wrapped one or an audio entry point.
    std::recursive_mutex ax_mutex_;
    bool ax_lock_on_{};
    bool ax_lock_skip_job_{};
    std::unique_lock<std::recursive_mutex> ax_guard();
    std::array<std::array<int16_t, kAudioFrameSamples>, 256> audio_frames_{};  // nxaudio3: 64 -> 256 (768 ms; adaptive pacing queues up to 250 per swap)
    size_t audio_read_{};
    size_t audio_write_{};
    size_t audio_count_{};
    // Writers (SDL main thread, tests) serialise on the mutex and publish the
    // shadow into the latch; guest reads are lock-free (SeqLatch).
    std::mutex vpad_input_mutex_;
    std::mutex player_inputs_mutex_;  // macyoshi2p: main thread vs guest KPAD reads
    std::array<std::optional<VpadInput>, 3> player_inputs_{};
    VpadInput vpad_input_{};
    SeqLatch<VpadInput> vpad_latch_;
    const SeqLatch<VpadInput>* fast_pad_{};
    std::atomic<uint32_t>* fast_pad_downs_{};  // nxinput: pad-thread press edges
    std::atomic<uint8_t>* fast_pad_down_counts_{};  // nxlatch: pad-thread press counts per button
    FrameLatch frame_latch_;                   // nxlatch: NWIIU_PAD_LATCH_FRAMES (guest thread)
    PressStretch press_stretch_;               // nxinput: NWIIU_PAD_MIN_READS (guest thread)
    std::mutex pad_popup_mutex_;               // asa-look: VPADRead may run on several guest cores
    padkit::Session pad_session_;              // input-lib2: the pop-up's hold (+ pointer) under pad_popup_mutex_
    std::atomic<bool> pad_popped_{false}, pad_fullscreen_{false};
    std::atomic<float> pointer_gyro_yaw_{0.0f}, pointer_gyro_pitch_{0.0f};
    std::atomic<bool> pointer_gyro_live_{false};
    std::atomic<bool> pad_view_cursor_{false};
    bool pad_cursor_was_down_{false};          // (under pad_popup_mutex_) the cursor's click was the guest's touch
    uint16_t pad_cursor_x_{}, pad_cursor_y_{};  // ... at these raw values
    std::atomic<float> pad_view_[5] = {0.5f, 0.5f, 0.0f, 0.0f, 0.0f};  // cursor u, v; dot alpha, u, v
    std::atomic<uint64_t> pad_popup_toggles_{0};
    std::atomic<float> pad_popup_progress_{0.0f};
    stick_dpad::Pair stick_state_;
    stick_dpad::State kpad_pro_dpad_state_;
    stick_dpad::Modes stick_modes_;
    bool stick_emulation_{true};
    CrossStickParams cross_stick_l_{};
    bool keyboard_initialized_{};
    double vpad_repeat_at_{};
    uint32_t vpad_last_buttons_{};
    struct VpadTouch {
        uint16_t x{}, y{};
        bool down{}, motion{};
        uint64_t arrival_us{};
    };
    // The host event thread produces, the guest VPADRead consumes: a fixed
    // ring under a mutex (no heap), and an atomic flag so an idle poll (the
    // normal case) takes no lock.
    static constexpr size_t kVpadTouchRing = 8;
    VpadTouch vpad_touch_{};  // consumer-owned
    VpadInput::Touch vpad_dsu_touch_{};
    std::mutex vpad_touch_mutex_;
    std::array<VpadTouch, kVpadTouchRing> vpad_touch_ring_{};
    size_t vpad_touch_head_{}, vpad_touch_count_{};
    bool vpad_touch_cancel_{};
    std::atomic<bool> vpad_touch_pending_{false};
    // Advance vpad_touch_ to the next queued event; true if one was taken.
    bool next_vpad_touch();
    // tphdgfx NWIIU_KPAD_PRO: host pad + pad script input for the Pro Controller.
    kpad_pro::Input kpad_pro_input();
    // pushmo 12-31: offline nn_boss / nn_olv / nn_act / nn_ac extras (constructor helper).
    void register_offline_social_extras();
    CafeProcUi proc_ui_;
    CafePadscore padscore_;
    CafeAct act_;
    Gx2Runtime gx2_;
    std::map<std::string, std::map<std::string, HleHandler>> handlers_;
    std::map<std::string, FastHleBinding> fast_handlers_;  // "module::symbol"
};
} // namespace nwii::runtime
