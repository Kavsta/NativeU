// nxstage NWIIU_NX_GX2_STAGE: record through the real GX2 runtime with the word off / 1 / check and replay.
// Pass: same final state and same ordered draw states in every mode; check mode compares > 0 flushes, 0 mismatches;
// =1 merges duplicates and contiguous uniform writes (fewer stored commands, same guest-visible list size).
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/gx2_runtime.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <vector>

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    static void replay(Gx2Runtime& gx2, uint32_t list, uint32_t bytes) {
        gx2.replay_display_list(list, bytes, 0x02000100);
    }
    static gx2stage::Stats stats(Gx2Runtime& gx2) {
        gx2stage::Stats s;
        for (size_t c = 0; c < 3; ++c) {
            const auto& x = gx2.stage_stats_[c];
            s.calls += x.calls, s.stored += x.stored, s.same += x.same, s.uniform += x.uniform;
            s.check_flushes += x.check_flushes, s.check_records += x.check_records, s.check_bad += x.check_bad;
        }
        return s;
    }
    static size_t commands(Gx2Runtime& gx2, uint32_t list) {
        return gx2.recorded_display_lists_.at(list).commands.size();
    }
    static gx2stage::Mode mode(Gx2Runtime& gx2) { return gx2.stage_mode_; }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
constexpr uint32_t kReturn = 0x02000000, kData = 0x10000000;
constexpr uint32_t kOuter = 0x30000000, kInner = kOuter + 0x1000;
constexpr std::array<const char*, 15> kNames{
    "GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2CallDisplayList",
    "GX2SetVertexShader", "GX2SetPixelShader", "GX2SetFetchShader",
    "GX2SetVertexUniformReg", "GX2SetPixelUniformReg",
    "GX2SetVertexUniformBlock", "GX2SetPixelUniformBlock",
    "GX2SetVertexTexture", "GX2SetPixelTexture", "GX2SetAttribBuffer",
    "GX2DrawEx", "GX2SetSpecialState"};

struct Outcome {
    Gx2State state;
    std::vector<Gx2State> draws;
    uint32_t outer_size{}, inner_size{};
    size_t outer_cmds{};
    gx2stage::Stats st;
    gx2stage::Mode mode{};
};

Outcome run(const char* word, bool fault_case) {
    if (word) setenv("NWIIU_NX_GX2_STAGE", word, 1);
    else unsetenv("NWIIU_NX_GX2_STAGE");
    ExecutionImage image;
    const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
    image.memory.map(kReturn, 4, {true, false, true}, branch);
    image.memory.map(kData, 0x1000, {true, true, false});
    image.memory.map(kOuter, 0x2000, {true, true, false});
    for (uint32_t i = 0; i < 0x1000; i += 4) image.memory.write32(kData + i, 0x12340000 + i, 0);
    for (uint32_t i = 0; i < kNames.size(); ++i)
        image.imports.emplace(0xC0000000 + i * 4, ImportTarget{"gx2", kNames[i]});
    CafeRuntime runtime(image);
    Executor executor(image);
    Outcome result;
    result.mode = Gx2RuntimeTestAccess::mode(runtime.gx2());
    runtime.register_imports(executor);
    runtime.gx2().attach_event_callback(&result, [](void* context, Gx2Event event, const Gx2State& state) {
        if (event == Gx2Event::draw) static_cast<Outcome*>(context)->draws.push_back(state);
    });
    const auto issue = [&](uint32_t id, std::initializer_list<uint32_t> args) {
        CPUContext cpu;
        cpu.pc = 0xC0000000 + id * 4;
        cpu.lr = kReturn;
        cpu.gpr[1] = kData + 0xF00;
        uint32_t i = 3;
        for (auto a : args) cpu.gpr[i++] = a;
        executor.run(cpu, 1);
        test::require(cpu.pc == kReturn, "stage fixture command returns");
        return cpu.gpr[3];
    };
    issue(0, {kInner, 0x1000});
    issue(6, {12, 4, kData + 0x500});
    issue(6, {16, 4, kData + 0x510});  // contiguous: merged under =1
    issue(13, {4, 3, 0, 1});
    result.inner_size = issue(1, {kInner});
    issue(0, {kOuter, 0x1000});
    issue(3, {kData});
    issue(3, {kData});  // duplicate shader bind: dropped under =1
    issue(4, {kData + 0x200});
    issue(5, {kData + 0x300});
    issue(6, {8, 4, kData + 0x500});
    issue(6, {12, 2, kData + 0x520});
    issue(6, {14, 2, kData + 0x530});
    issue(7, {4, 4, kData + 0x510});
    issue(7, {20, 4, kData + 0x540});  // gap: kept
    issue(8, {1, 64, kData + 0x600});
    issue(8, {1, 64, kData + 0x600});
    issue(9, {2, 64, kData + 0x640});
    issue(10, {kData + 0x700, 1});
    issue(10, {kData + 0x700, 1});
    issue(11, {kData + 0x800, 2});
    issue(11, {kData + 0x800, 2});  // payload record: kept
    issue(12, {3, 64, 16, kData + 0x900});
    issue(2, {kInner, result.inner_size});
    issue(14, {77, 88});
    issue(13, {4, 3, 0, 1});
    issue(12, {3, 64, 16, kData + 0x900});
    issue(12, {3, 64, 16, kData + 0x900});
    issue(13, {4, 3, 0, 1});
    if (fault_case) {
        // a second variant: one more contiguous uniform chain and a draw before End
        issue(6, {30, 4, kData + 0x550});
        issue(6, {34, 4, kData + 0x560});
        issue(13, {4, 3, 0, 1});
    }
    result.outer_size = issue(1, {kOuter});
    // captured uniforms keep their recorded bytes
    for (uint32_t i = 0; i < 0x100; i += 4) image.memory.write32(kData + 0x500 + i, 0xABC00000 + i, 0);
    Gx2RuntimeTestAccess::replay(runtime.gx2(), kOuter, result.outer_size);
    Gx2RuntimeTestAccess::replay(runtime.gx2(), kOuter, result.outer_size);
    result.state = runtime.gx2().state();
    result.outer_cmds = Gx2RuntimeTestAccess::commands(runtime.gx2(), kOuter);
    result.st = Gx2RuntimeTestAccess::stats(runtime.gx2());
    unsetenv("NWIIU_NX_GX2_STAGE");
    return result;
}
}  // namespace

int main() {
    gx2stage::host_allowed_for_test() = false;
    {
        const auto off = run("1", false);  // word set but not a Switch build: off
        test::require(off.mode == gx2stage::Mode::off && off.st.calls == 0, "host build ignores the word");
    }
    gx2stage::host_allowed_for_test() = true;
    for (bool fault_case : {false, true}) {
        const auto base = run(nullptr, fault_case);
        const auto on = run("1", fault_case);
        const auto check = run("check", fault_case);
        test::require(on.mode == gx2stage::Mode::on && check.mode == gx2stage::Mode::check, "modes active");
        // =1 packs payloads differently in the replay block (merged uniforms), so a payload-bound texture points at
        // another copy of the same descriptor: compare with those copy addresses masked (descriptor values in
        // pixel_bindings are compared).
        const auto mask = [](Gx2State s) {
            s.pixel_texture_addresses = {};
            return s;
        };
        test::require(base.state.pixel_bindings == on.state.pixel_bindings, "=1: same bound descriptors");
        test::require(mask(base.state) == mask(on.state), "=1: same final state as off");
        bool draws_eq = base.draws.size() == on.draws.size() && !base.draws.empty();
        for (size_t i = 0; draws_eq && i < base.draws.size(); ++i) draws_eq = mask(base.draws[i]) == mask(on.draws[i]);
        test::require(draws_eq, "=1: same ordered draw states");
        test::require(base.outer_size == on.outer_size && base.inner_size == on.inner_size,
                      "=1: guest-visible list sizes unchanged");
        test::require(on.outer_cmds < base.outer_cmds, "=1: merges store fewer commands");
        test::require(on.st.same >= 3 && on.st.uniform >= 2, "=1: same + uniform merges counted");
        test::require(base.state == check.state && base.draws == check.draws, "check: behaviour = off");
        test::require(check.outer_cmds == base.outer_cmds, "check: old records kept");
        test::require(check.st.check_flushes >= 2 && check.st.check_bad == 0, "check: flushes compared, 0 mismatches");
    }
    return 0;
}
