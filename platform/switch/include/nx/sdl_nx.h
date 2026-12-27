// nxm2: Switch SDL3 shim (src/sdl_nx/): the SDL subset NativeU's renderer calls, on libnx + deko3d.
// SDL_GPU -> deko3d (nx_sdl_gpu.cpp), SDL_Renderer -> CPU canvas + deko3d presenter (nx_sdl_render.cpp),
// everything else (window, events, audio, gamepad, properties) -> nx_sdl_core.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

struct NxGpuStats {
    uint64_t draws{0};
    uint64_t passes{0};
    uint64_t submits{0};
    uint64_t uploads{0};
    uint64_t downloads{0};
    uint64_t copies{0};
    uint64_t pipelines{0};
    uint64_t pipelines_failed{0};
    uint64_t shaders_loaded{0};
    uint64_t shader_misses{0};
    uint64_t queue_errors{0};
    int64_t textures{0};
    uint64_t compute_passes{0}, dispatches{0};
    // nxspeed2 (NWIIU_NX_ASYNC_SUBMIT): blocking waits. idle = dkQueueWaitIdle (legacy: one per submit), fence =
    // ring waits (throttle + SDL fences + maps), sdl_fence = SDL_WaitForGPUFences that blocked, map = transfer maps
    // that waited for their submit; inflight_max = peak submits in flight.
    uint64_t idle_waits{0}, fence_waits{0}, sdl_fence_waits{0}, map_waits{0}, inflight_max{0};
    uint64_t xfer_flush_bytes{0}, xfer_flushes{0};  // nxxfer: cached upload ranges cleaned before submit
    uint64_t cycle_allocs{0};  // transfer-buffer cycles that needed new memory (spares exhausted)
    // deko3d memory blocks come from the libnx (malloc) heap: reserved = blocks, live = allocated inside them.
    uint64_t image_reserved_mib{0}, image_live_mib{0}, buffer_reserved_mib{0}, buffer_live_mib{0};
    // nxcount: deko3d commands recorded (every dkCmdBuf* record call), uniform bytes pushed (padded) and pushes,
    // uniform-buffer binds recorded, graphics pipeline binds skipped by the shadow.
    uint64_t dk_cmds{0}, uniform_bytes{0}, uniform_pushes{0}, ubo_binds{0}, pipeline_skips{0};
    uint64_t host_reserved_mib{0}, host_live_mib{0}, code_reserved_mib{0};
    uint64_t gpu_busy_ns{0}, gpu_busy_spans{0};  // nxsync NWIIU_NX_GPU_BUSY: union of submit timestamp spans
    uint64_t barriers{0};                        // nxscalectl: full barriers recorded
    std::array<uint64_t, 5> live_aniso{};        // nxscalectl: live samplers by max anisotropy 1/2/4/8/16
};

NxGpuStats nx_sdl_gpu_stats();
// nxgpu NWIIU_NX_GPU_PASS=1: per-pass GPU cost report text for the passes since the last call (resets); false = off / none.
bool nx_sdl_gpu_pass_report(double frames, unsigned top_n, char* out, size_t cap, char* merged = nullptr,
                            size_t merged_cap = 0);
// nxprewarm: one "nxprewarm:" log line (lock wait/hold, prefetch, pack reader) when NWIIU_NX_PREWARM_STATS=1, else nothing.
void nx_sdl_gpu_prewarm_stats(const char* why);
// nxpredgate NWIIU_NX_PRED_CENSUS=1: uniform-predicate census lines ('\n' separated; summary first, then the top
// shaders by draws) for the draws since the last call (resets); false = off / no draws.
bool nx_sdl_gpu_pred_report(unsigned top_shaders, char* out, size_t cap);

// nxmembudget: memory the shim holds outside the texture/buffer objects the renderer asked for (host pool):
// command buffers (open + idle) with their command memory and uniform ring chunks, transfer buffers and the
// spare memories kept for cycling. Bytes; separate struct so NxGpuStats' layout is unchanged.
struct NxGpuMemStats {
    uint64_t cmdbufs{0}, idle_cmdbufs{0};
    uint64_t cmd_bytes{0}, uniform_bytes{0};            // all command buffers
    uint64_t idle_cmd_bytes{0}, idle_uniform_bytes{0};  // idle (retired) ones only: trimmable
    uint64_t transfers{0}, transfer_bytes{0}, spares{0}, spare_bytes{0}, idle_spare_bytes{0};
    uint64_t image_reserved{0}, buffer_reserved{0}, host_reserved{0}, code_reserved{0};
};
NxGpuMemStats nx_sdl_gpu_mem_stats();
// nxmembudget trims (any thread; take the shim lock). Release only memory no submit in flight and no open command
// buffer can name. Return the host-pool bytes actually returned to the heap (reserved before - after).
// spares: transfer-buffer spare memories whose submit completed. rings: idle command buffers keep one command
// chunk and `keep_uniform_chunks` uniform chunks.
uint64_t nx_sdl_trim_spares(uint64_t want);
uint64_t nx_sdl_trim_rings(uint64_t want, unsigned keep_uniform_chunks);

// nxhandheldA: configure the npads (Player 1 + handheld, standard styles) and the touch screen, once per process.
// Returns true for the call that configured. Used by the SDL pad shim and the profile picker (nx_profile_menu.cpp).
bool nx_hid_setup();

// nxslow: HID pad activity seen by the shim (SDL_UpdateGamepads): samples, button-set changes, first real input.
struct NxPadActivity {
    uint64_t samples{0}, changes{0}, buttons{0};
    bool seen{false}, first_handheld{false};
    uint64_t first_buttons{0};
    int32_t first_lx{0}, first_ly{0};
    uint32_t first_style{0};
    uint64_t fake_samples{0};  // nxinput: samples with NWIIU_NX_FAKE_HID bits (0 on a real play run)
};
NxPadActivity nx_sdl_pad_activity();
// nxbench: the NWIIU_NX_FAKE_HID route's active segment and segment count (0 before the first pad poll / no route).
void nx_sdl_fake_route(int* active, int* segments, uint64_t* seg_t0 /* FakeHidRoute::kMaxSeg values */);

// SDL_RenderPresent count and the last presented window picture (RGBA8 1280x720), for the self-capture.
uint64_t nx_sdl_presents();
// best5: the guest's own swap count (runtime cards excluded); the splash holds until the first guest frame.
void nx_sdl_note_guest_swaps(uint64_t guest_swaps);
// bootimg early: show the title boot picture on a standalone presenter at the earliest init step (see nx_sdl_render.cpp).
void nx_boot_image_early(const std::filesystem::path& title_root);
// nxfix2: audout pump counters (the pump thread must not log: log() from it faulted in _write_r on hardware-like Ryujinx).
// Writes one log-ready line into out and returns true when the pump is live; false = audio off.
bool nx_sdl_audio_line(char* out, unsigned n);
bool nx_sdl_read_back(std::vector<uint8_t>& out);
// nxpresent counters: scan copies recorded, flushed (readback + soft draw), presented straight from the GPU, readbacks.
void nx_sdl_present_counts(uint64_t* deferred, uint64_t* flushed, uint64_t* direct, uint64_t* readbacks);
// The window canvas as last composited (before present), RGBA8.
bool nx_sdl_window_pixels(std::vector<uint8_t>& out, int& w, int& h);

// nxpresent: bridge between the SDL_GPU shim (nx_sdl_gpu.cpp) and the SDL_Renderer shim (nx_sdl_render.cpp) for the
// GPU-direct present. Handles are opaque (SDL_GPUDevice*, SDL_GPUTexture*, DkDevice, DkQueue, DkImage*).
void nx_gpu_native(void* sdl_gpu_device, void** dk_device, void** dk_queue);
const void* nx_gpu_texture_image(void* sdl_gpu_texture);
void nx_gpu_lock();    // the shim's recursive entry-point mutex, for queue work done outside the shim
void nx_gpu_unlock();

// A sample ends after a presenter call, not at a physical scan-out.
struct NxPresentSample {
    uint64_t ordinal, begin_tick, end_tick;
    bool direct;
    char trial;
    uint64_t commands, binds_saved, pushes_saved, bytes_saved, bytes_written;
};
std::vector<NxPresentSample> nx_sdl_take_samples();
