#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/gx2_texture_extent.h"
#include "test_support.h"

#include <cstdint>

using namespace nwii::runtime;

static_assert(valid_gx2_texture_extent(1, 1));
static_assert(valid_gx2_texture_extent(8192, 8192));
static_assert(!valid_gx2_texture_extent(0, 1));
static_assert(!valid_gx2_texture_extent(8193, 1));
static_assert(!valid_gx2_texture_extent(1, 8193));
static_assert(!valid_gx2_texture_extent(0xffffffffu, 0xffffffffu));
static_assert(valid_layered_upload(16, 16, 8, 4, true));
static_assert(valid_layered_upload(1024, 1024, 6, 8, false));
static_assert(!valid_layered_upload(2049, 1, 1, 4, true));
static_assert(!valid_layered_upload(8, 8, 0, 4, false));
static_assert(!valid_layered_upload(2048, 2048, 256, 4, true));
static_assert(!valid_layered_upload(UINT32_MAX, UINT32_MAX, 6, 16, false));

int main() {
    constexpr uint32_t base = 0xc0010000;
    constexpr uint32_t resume = 0x02000000;
    constexpr uint32_t context = 0x10000000;
    ExecutionImage image;
    image.memory.map(context, 0x10000, {true, true, false});
    const uint8_t blr[] = {0x4e, 0x80, 0x00, 0x20};
    image.memory.map(resume, 4, {true, false, true}, blr);
    image.imports.emplace(base, ImportTarget{"gx2", "GX2SetContextState"});
    image.imports.emplace(base + 4, ImportTarget{"gx2", "GX2SetPrimitiveRestartIndex"});
    image.imports.emplace(base + 8, ImportTarget{"gx2", "GX2SetTargetChannelMasks"});
    image.imports.emplace(base + 12, ImportTarget{"gx2", "GX2SetDefaultState"});
    CafeRuntime runtime(image);
    Executor executor(image);
    runtime.register_imports(executor);
    auto call = [&](uint32_t offset, uint32_t arg) {
        CPUContext cpu;
        cpu.pc = base + offset;
        cpu.lr = resume;
        cpu.gpr[3] = arg;
        const auto stop = executor.run(cpu, 1);
        test::require(stop.category == StopCategory::instruction_budget &&
                          cpu.pc == resume, "GX2 state command returns");
    };
    const auto& state = runtime.gx2().state();
    call(0, context);
    call(4, 7);
    call(8, 3);
    test::require(state.primitive_restart_index == 7 && state.cb_target_mask == 3,
                  "nondefault controls established");
    call(12, 0);
    test::require(state.context_state_address == context &&
                      state.primitive_restart_index == 0xffffffffu &&
                      state.cb_target_mask == 0xffffffffu &&
                      state.cb_color_control == 0x00cc0000u &&
                      state.cb_blend0_control == 0x25040504u &&
                      state.default_state_initialized &&
                      state.depth_stencil.args[0] == 1 &&
                      state.target_channel_masks.args[7] == 15 &&
                      state.alpha_test.args[0] == 0 &&
                      state.tessellation_limits.args[1] == 0x3f800000,
                  "default scalar state and hardware mirrors agree without unbinding context");
}
