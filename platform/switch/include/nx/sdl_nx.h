// nxm2: Switch SDL3 shim (src/sdl_nx/): the SDL subset NativeU's renderer calls, on libnx + deko3d.
// SDL_GPU -> deko3d (nx_sdl_gpu.cpp), SDL_Renderer -> CPU canvas + deko3d presenter (nx_sdl_render.cpp),
// everything else (window, events, audio, gamepad, properties) -> nx_sdl_core.cpp.
#pragma once

#include <cstdint>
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
    uint64_t cycle_allocs{0};  // transfer-buffer cycles that needed new memory (spares exhausted)
    // deko3d memory blocks come from the libnx (malloc) heap: reserved = blocks, live = allocated inside them.
    uint64_t image_reserved_mib{0}, image_live_mib{0}, buffer_reserved_mib{0}, buffer_live_mib{0};
    // nxcount: deko3d commands recorded (every dkCmdBuf* record call), uniform bytes pushed (padded) and pushes,
    // uniform-buffer binds recorded, graphics pipeline binds skipped by the shadow.
    uint64_t dk_cmds{0}, uniform_bytes{0}, uniform_pushes{0}, ubo_binds{0}, pipeline_skips{0};
    uint64_t host_reserved_mib{0}, host_live_mib{0}, code_reserved_mib{0};
};

NxGpuStats nx_sdl_gpu_stats();

// SDL_RenderPresent count and the last presented window picture (RGBA8 1280x720), for the self-capture.
uint64_t nx_sdl_presents();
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
