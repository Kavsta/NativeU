// nxinput: NWIIU_PAD_MIN_READS press stretch. A: PressStretch on synthetic held/down sequences. B: VPADRead with
// NWIIU_PAD_MIN_READS=3: a one-read press and a tap that fell between two reads (pad-thread edge only) are each
// held for 3 reads with exactly one trigger; long holds and releases unchanged; off (0) = unchanged.
#undef NDEBUG
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/pad_latch.h"
#include "test_support.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>

using namespace nwii::runtime;

namespace {
constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kVpadRead = 0xC000102C;
constexpr uint32_t A = vpad_button::a, B = vpad_button::b;

void pure_case() {
    PressStretch off;
    test::require(off.apply(A, 0, 0) == A && off.apply(0, B, 0) == 0, "off: held passes, edges ignored");
    PressStretch s;
    test::require(s.apply(A, 0, 3) == A, "press read 1");
    test::require(s.apply(0, 0, 3) == A, "released early: still held read 2");
    test::require(s.apply(0, 0, 3) == A, "read 3");
    test::require(s.apply(0, 0, 3) == 0, "released after 3 reads");
    test::require(s.apply(0, B, 3) == B && s.apply(0, 0, 3) == B && s.apply(0, 0, 3) == B && s.apply(0, 0, 3) == 0,
                  "between-read tap held 3 reads");
    PressStretch h;
    for (int i = 0; i < 10; ++i) test::require(h.apply(A, 0, 3) == A, "long hold unchanged");
    test::require(h.apply(0, 0, 3) == 0, "long hold releases at once");
    PressStretch c;
    test::require(c.apply(A, 0, 2) == A && c.apply(A | B, 0, 2) == (A | B) && c.apply(0, 0, 2) == B &&
                      c.apply(0, 0, 2) == 0, "per-button counters");
    std::puts("pure case ok");
}

struct Guest {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> cafe;
    std::unique_ptr<Executor> executor;
    Guest() {
        image.memory.map(kData, 0x200, {true, true, false});
        image.memory.map(kReturn, 4, {true, false, true}, {reinterpret_cast<const uint8_t*>("\x48\0\0\0"), 4});
        image.imports.emplace(kVpadRead, ImportTarget{"vpad", "VPADRead"});
        cafe = std::make_unique<CafeRuntime>(image);
        executor = std::make_unique<Executor>(image);
        cafe->register_imports(*executor);
    }
    struct S { uint32_t hold, trigger, release; };
    S read() {
        CPUContext cpu;
        cpu.pc = kVpadRead;
        cpu.lr = kReturn;
        cpu.gpr[3] = 0;
        cpu.gpr[4] = kData;
        cpu.gpr[5] = 1;
        test::require(executor->run(cpu, 1).category == StopCategory::instruction_budget, "VPADRead runs");
        return {image.memory.read32(kData, 0), image.memory.read32(kData + 4, 0), image.memory.read32(kData + 8, 0)};
    }
};

void vpad_case() {
    Guest g;
    std::atomic<uint32_t> downs{0};
    g.cafe->set_fast_pad_downs(&downs);
    const auto set = [&](uint32_t b) { VpadInput in; in.buttons = b; g.cafe->set_vpad_input(in); };
    set(A);
    auto s = g.read();
    test::require(s.hold == A && s.trigger == A, "one-read press: hold + trigger");
    set(0);
    s = g.read();
    test::require(s.hold == A && s.trigger == 0, "read 2 still held, no second trigger");
    s = g.read();
    test::require(s.hold == A, "read 3 held");
    s = g.read();
    test::require(s.hold == 0 && s.release == A, "then released");
    downs.store(B);  // tap between two reads: only the pad thread saw it
    s = g.read();
    test::require(s.hold == B && s.trigger == B && downs.load() == 0, "between-read tap reaches the guest, edge taken");
    g.read();
    g.read();
    s = g.read();
    test::require(s.hold == 0 && s.release == B, "between-read tap released after 3 reads");
    std::puts("vpad case ok");
}
}  // namespace

int main() {
    pure_case();
    setenv("NWIIU_PAD_MIN_READS", "3", 1);
    unsetenv("NWIIU_PAD_SCRIPT");
    unsetenv("NWIIU_PAD_SCRIPT_ONLY");
    vpad_case();
    std::puts("pad_press_stretch_test: PASS");
    return 0;
}
