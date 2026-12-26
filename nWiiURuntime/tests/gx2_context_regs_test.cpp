// pmharden: these tests use assert(); keep it live in Release (-DNDEBUG) builds.
#undef NDEBUG
// tphdgfx NWIIU_CONTEXT_REGS: GX2 context-state shadowing of the mirrored
// render state (Cemu GX2_ContextState semantics). Pure Shadow / capture /
// restore checks plus the GX2SetupContextStateEx / GX2SetContextState handlers
// on a Machine rig with the gate on and off (test override). Synthetic data.
#include "runtime/gx2_runtime.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
using nwii::runtime::ExecutionImage;
using nwii::runtime::Gx2Runtime;
using nwii::runtime::Gx2State;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
namespace ctx = nwii::runtime::gx2ctx;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kDataSize = 0x40000;
constexpr uint32_t kImportBase = 0xC0001000;
constexpr uint32_t kCtxA = kData + 0x1000;
constexpr uint32_t kCtxB = kData + 0x12000;

void test_gate_parse() {
    test::require(!ctx::enabled_from(nullptr) && !ctx::enabled_from("") && !ctx::enabled_from("0"),
                  "unset / empty / 0 = off");
    test::require(ctx::enabled_from("1"), "1 = on");
}

void test_shadow_pure() {
    Gx2State s;
    ctx::Shadow shadow;
    ctx::default_latte_mirrors(s);
    test::require(s.cb_target_mask == 0xFFFFFFFFu && s.cb_color_control == 0x00CC0000u,
                  "default Latte mirrors = GX2SetDefaultState (all channels, copy, no blend)");
    shadow.setup(kCtxA, s);
    s.cb_target_mask = 0xFFFFFFF7u;  // main context: RGB only
    s.cb_blend0_control = 0x05040504u;
    s.depth_stencil = {true, {1, 0, 3, 0, 0, 7, 2, 2, 2, 7, 2, 2, 2}};
    // GX2SetupContextStateEx(B) as the handler does it: leave A (saved as it
    // is), apply the defaults, B holds them.
    shadow.setup(kCtxB, s);
    ctx::default_latte_mirrors(s);
    shadow.setup(kCtxB, s);
    test::require(shadow.current() == kCtxB && shadow.contexts() == 2, "B current, A saved");
    s.cb_blend0_control = 0x04010401u;  // post context: own blend / depth
    s.depth_stencil = {true, {0, 0, 7, 0, 0, 7, 2, 2, 2, 7, 2, 2, 2}};
    test::require(shadow.activate(kCtxA, s) && s.cb_target_mask == 0xFFFFFFF7u &&
                      s.cb_blend0_control == 0x05040504u && s.depth_stencil.args[0] == 1,
                  "back to A: its RGB-only mask, blend and depth state are reloaded");
    test::require(shadow.activate(kCtxB, s) && s.cb_target_mask == 0xFFFFFFFFu &&
                      s.cb_blend0_control == 0x04010401u && s.depth_stencil.args[0] == 0,
                  "B's own mask / blend / depth come back");
    test::require(!shadow.activate(0, s) && shadow.current() == 0, "NULL: shadowing off, nothing reloaded");
    s.cb_target_mask = 0x1u;
    test::require(!shadow.activate(kCtxB + 0x100000, s) && s.cb_target_mask == 0x1u,
                  "an unknown context keeps the registers as they are");
    s.fetch_shader_address = 0x100;
    s.vertex_shader_address = 0x200;
    s.pixel_shader_address = 0x300;
    shadow.setup(kCtxA, s);
    shadow.setup(kCtxB, s);
    s.fetch_shader_address = 0x400;
    s.vertex_shader_address = 0x500;
    s.pixel_shader_address = 0x600;
    test::require(shadow.activate(kCtxA, s) && s.fetch_shader_address == 0x100 &&
                      s.vertex_shader_address == 0x200 && s.pixel_shader_address == 0x300,
                  "restore the program bound before the temporary pass");
    test::require(shadow.activate(kCtxB, s) && s.fetch_shader_address == 0x400 &&
                      s.vertex_shader_address == 0x500 && s.pixel_shader_address == 0x600,
                  "resume a preconfigured pass without new shader calls");
    Gx2State a, b;
    a.viewport = {true, {0, 0, 1920, 1080, 0, 1}};
    a.cb_target_mask = 0x77777777u;
    ctx::restore(b, ctx::capture(a));
    test::require(ctx::capture(b) == ctx::capture(a) && b.draw_count == 0 && b.swap_count == 0,
                  "capture / restore round trip; bookkeeping (counters) untouched");
}

struct Rig {
    ExecutionImage image;
    std::map<std::string, uint32_t> address;
    std::unique_ptr<Machine> machine;
    Rig() {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kReturn, 0x20, {true, false, true},
                         {reinterpret_cast<const uint8_t*>(
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"),
                          0x20});
        image.memory.map(kData, kDataSize, {true, true, false});
        uint32_t next = kImportBase;
        for (const char* symbol : {"GX2SetupContextStateEx", "GX2SetContextState",
                                   "GX2SetTargetChannelMasks", "GX2SetTargetChannelMasksReg",
                                   "GX2SetColorControl", "GX2SetBlendControl"}) {
            address[symbol] = next;
            image.imports.emplace(next, ImportTarget{"gx2", symbol});
            next += 4;
        }
        machine = std::make_unique<Machine>(image);
    }
    void call(const std::string& name, std::array<uint32_t, 8> args = {}) {
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = address.at(name);
        cpu.lr = kReturn;
        for (size_t i = 0; i < args.size(); ++i) cpu.gpr[i + 3] = args[i];
        machine->run(1, 1);
    }
    uint32_t mask() { return machine->cafe_runtime().gx2().state().cb_target_mask; }
};

void run_sequence(Rig& rig) {
    rig.call("GX2SetupContextStateEx", {kCtxA, 0});
    rig.call("GX2SetTargetChannelMasks", {7, 0, 0, 0, 0, 0, 0, 0});  // main: RGB
    rig.call("GX2SetupContextStateEx", {kCtxB, 0});
    rig.call("GX2SetTargetChannelMasks", {0xF, 0xF, 0xF, 0xF, 0xF, 0xF, 0xF, 0xF});  // post: all
    rig.call("GX2SetContextState", {kCtxA});
}

void test_handlers_on() {
    Gx2Runtime::context_regs_override() = 1;
    Rig rig;
    rig.image.memory.write32(kData, 0xA000007Bu, 0);
    rig.call("GX2SetTargetChannelMasksReg", {kData});
    const auto& channels = rig.machine->cafe_runtime().gx2().state().target_channel_masks;
    test::require(rig.mask() == 0xA000007Bu && channels.valid && channels.args[0] == 11 &&
                  channels.args[1] == 7 && channels.args[7] == 10, "decode all channel mask nibbles");
    run_sequence(rig);
    test::require(rig.mask() == 0x00000007u,
                  "gate on: switching back to the main context restores its CB_TARGET_MASK");
    // A movie pass suspends shadowing, draws opaque YUV, then resumes the
    // previous context without reissuing the UI's alpha blend state.
    rig.call("GX2SetColorControl", {0xCC, 0xFF, 0, 1});
    rig.call("GX2SetBlendControl", {0, 4, 5, 0, 0, 4, 5, 0});
    rig.call("GX2SetContextState", {0});
    rig.call("GX2SetColorControl", {0xCC, 0, 0, 1});
    rig.call("GX2SetBlendControl", {0, 1, 0, 0, 0, 1, 0, 0});
    const auto& state = rig.machine->cafe_runtime().gx2().state();
    test::require(state.cb_color_control == 0x00CC0000u, "movie stays opaque");
    rig.call("GX2SetContextState", {kCtxA});
    test::require(state.cb_color_control == 0x00CCFF00u &&
                      state.cb_blend0_control == 0x05040504u &&
                      state.cb_blend_words[0] == state.cb_blend0_control,
                  "resuming a shadowed context restores UI alpha blending");
    rig.call("GX2SetContextState", {kCtxB});
    test::require(rig.mask() == 0xFFFFFFFFu, "and the post context gets its own back");
    rig.call("GX2SetupContextStateEx", {kData + 0x24000, 0});
    test::require(rig.mask() == 0xFFFFFFFFu, "a new context starts from the default state (all channels)");
    Gx2Runtime::context_regs_override() = -1;
}

void test_handlers_off() {
    Gx2Runtime::context_regs_override() = 0;
    Rig rig;
    run_sequence(rig);
    test::require(rig.mask() == 0xFFFFFFFFu,
                  "gate off (before): GX2SetContextState only records the address, the last mask stays");
    Gx2Runtime::context_regs_override() = -1;
}
// NWIIU_CONTEXT_REGS=2: the render-target bindings are context registers too.
void test_shadow_targets() {
    test::require(ctx::targets_from("2") && !ctx::targets_from("1") && !ctx::targets_from(nullptr),
                  "2 = also shadow render targets; 1 keeps them out");
    Gx2State s;
    ctx::Shadow shadow;
    shadow.set_targets(true);
    s.color_buffers[0] = {true, {0x1000u, 0u}};
    s.color_buffers[2] = {true, {0x3000u, 2u}};
    s.depth_buffer_address = 0x4000u;
    shadow.setup(kCtxA, s);
    shadow.activate(0, s);  // NULL context: clear slot 2's surface through slot 0
    s.color_buffers[0] = {true, {0x3000u, 0u}};
    s.depth_buffer_address = 0;
    test::require(shadow.activate(kCtxA, s) && s.color_buffers[0].args[0] == 0x1000u &&
                      s.color_buffers[2].args[0] == 0x3000u && s.depth_buffer_address == 0x4000u,
                  "switching back restores slot 0 and the depth buffer");
    ctx::Shadow plain;  // targets off (=1): bindings stay as the NULL context left them
    plain.setup(kCtxA, s);
    plain.activate(0, s);
    s.color_buffers[0] = {true, {0x3000u, 0u}};
    test::require(plain.activate(kCtxA, s) && s.color_buffers[0].args[0] == 0x3000u,
                  "without targets the binding is not part of the shadow");
}
}  // namespace

int main() {
    test_gate_parse();
    test_shadow_pure();
    test_shadow_targets();
    test_handlers_on();
    test_handlers_off();
    return 0;
}
