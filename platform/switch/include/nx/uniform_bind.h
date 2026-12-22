// nxpic: when an SDL_GPU uniform push must reach deko3d (the Switch SDL_GPU shim, src/sdl_nx/nx_sdl_gpu.cpp).
// SDL_GPU semantics: a Push*UniformData call applies to every later draw/dispatch of that stage in the command
// buffer, also when it comes inside a pass that has already begun. The shim keeps the last push per (stage, slot)
// and binds it at pass begin; a push made inside a pass of the same kind must be bound right away as well.
// Before nxpic the compute stage was only bound at SDL_BeginGPUComputePass, so a batched stream-out flush
// (NWIIU_SO_BATCH: begin one compute pass, then per job push uniforms + dispatch) ran every job with the uniforms
// of the push before the pass (the previous batch's last job): wrong vertex constants and output bases (the
// page-roll sheet smeared). Pure logic, host-tested by tests/nx_uniform_bind_test.cpp.
#pragma once

#include <cstdint>

namespace nwii::nx::ubo {

enum class Pass : uint8_t { none, render, compute };

// Stages as the shim numbers them: 0 vertex, 1 fragment, 2 compute.
constexpr int kVertex = 0, kFragment = 1, kCompute = 2;

// True when a push of `stage` must be bound to the command buffer immediately (a pass using that stage is open).
constexpr bool bind_on_push(Pass pass, int stage) {
    return (pass == Pass::render && (stage == kVertex || stage == kFragment)) ||
           (pass == Pass::compute && stage == kCompute);
}

// True when beginning `pass` must (re)bind the stored pushes of `stage` (deko3d keeps no per-pass state for us).
constexpr bool bind_on_begin(Pass pass, int stage) { return bind_on_push(pass, stage); }

}  // namespace nwii::nx::ubo
