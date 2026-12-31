// asa-unityperf NWIIU_INTERP_CHAIN rules 1 and 2 (runtime/interp_chain.h): the chained interpreter
// reaches the same guest state, counts and stops as one dispatcher trip per instruction; rule 2
// also chains in modules mapped above the program's import stubs. Synthetic code only.
#undef NDEBUG
#include "runtime/executor.h"
#include "runtime/interp_chain.h"
#include "runtime/ppc_semantics.h"
#include "test_support.h"

#include <map>
#include <vector>

namespace {
using namespace nwii::runtime;

constexpr uint32_t kLowImport = 0x02F00000;  // the program's import stub, below the module
constexpr uint32_t kMod = 0x04000000;        // a module mapped above it
constexpr uint32_t kSlot = kMod + 0x40;      // an import slot between two pieces of module code
constexpr uint32_t kOther = kMod + 0x80;     // code behind the slot (another module)
constexpr uint32_t kNative = kMod + 32;

uint32_t hle_calls;
HleAction counting_hle(CPUContext& cpu, GuestMemory&) {
    ++hle_calls;
    cpu.gpr[5] += 0x100;
    return HleAction::return_to_lr;
}
void native_exit(CPUContext& cpu, GuestMemory&) {
    ppc::trace_instruction(cpu, 0x60000000);
    cpu.gpr[4] = 0xDEADBEEF;
    cpu.running = false;
}

constexpr uint32_t bl(uint32_t from, uint32_t to) { return 0x48000001u | ((to - from) & 0x03FFFFFCu); }

ExecutionImage make_image(bool low_import) {
    std::vector<uint32_t> words(0x88 / 4, 0x60000000);
    words[0] = 0x38600000;               // li r3,0
    words[1] = 0x38800005;               // li r4,5
    words[2] = 0x7C8903A6;               // mtctr r4
    words[3] = 0x38630001;               // addi r3,r3,1
    words[4] = 0x4200FFFC;               // bdnz -4
    words[5] = bl(kMod + 20, kSlot);     // import call
    words[6] = 0x38630010;               // addi r3,r3,16
    words[7] = bl(kMod + 28, kOther);    // call across the slot
    // +32: the native entry
    words[(kOther - kMod) / 4] = 0x38630020;      // addi r3,r3,32
    words[(kOther - kMod) / 4 + 1] = 0x4E800020;  // blr
    std::vector<uint8_t> bytes;
    for (const uint32_t w : words)
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
    ExecutionImage image;
    image.memory.map(kMod, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
    if (low_import) image.imports.emplace(kLowImport, ImportTarget{"coreinit", "Low"});
    image.imports.emplace(kSlot, ImportTarget{"coreinit", "Slot"});
    return image;
}

struct Outcome {
    uint32_t r3, r4, r5, pc, lr, ctr;
    uint64_t instructions, chained;
    uint32_t hle;
    SliceCategory category;
    bool operator==(const Outcome& o) const {
        return r3 == o.r3 && r4 == o.r4 && r5 == o.r5 && pc == o.pc && lr == o.lr && ctr == o.ctr &&
               instructions == o.instructions && hle == o.hle && category == o.category;
    }
};

Outcome run(int mode, bool low_import, uint64_t budget, int native_chain = 2) {
    interpchain::mode_override().store(mode);
    auto image = make_image(low_import);
    Executor executor(image);
    executor.set_native_chain(native_chain);
    executor.register_hle(kSlot, counting_hle);
    executor.register_native(kNative, 1, native_exit);
    CPUContext cpu;
    cpu.pc = kMod;
    hle_calls = 0;
    const uint64_t before = interpchain::chained_steps().load();
    const auto slice = executor.run_slice(cpu, budget);
    return {cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.pc, cpu.lr, cpu.ctr, cpu.instruction_count,
            interpchain::chained_steps().load() - before, hle_calls, slice.category};
}

void test_spans() {
    using interpchain::import_free_span;
    using interpchain::below_first_import;
    std::map<uint32_t, int> none;
    auto s = import_free_span(none, 0x1234);
    test::require(s.lo == 0 && s.hi == (uint64_t{1} << 32) && s.contains(0) && s.contains(UINT32_MAX),
                  "no imports: the whole address space");
    test::require(below_first_import(none).hi == UINT32_MAX && !below_first_import(none).contains(UINT32_MAX),
                  "rule 1 keeps its old bound without imports");
    std::map<uint32_t, int> m{{0x100, 0}, {0x104, 0}, {0x200, 0}, {0xFFFFFFFC, 0}};
    test::require(below_first_import(m).hi == 0x100 && below_first_import(m).lo == 0, "rule 1: below the first import");
    s = import_free_span(m, 0x80);
    test::require(s.lo == 0 && s.hi == 0x100 && s.contains(0xFC) && !s.contains(0x100), "span below the first import");
    for (const uint32_t at : {0x100u, 0x104u, 0x200u, 0xFFFFFFFCu}) {
        s = import_free_span(m, at);
        test::require(!s.contains(at) && s.lo == s.hi, "an import address has an empty span");
    }
    s = import_free_span(m, 0x101);
    test::require(s.lo == 0x101 && s.hi == 0x104 && s.contains(0x103) && !s.contains(0x100) && !s.contains(0x104),
                  "span between adjacent imports");
    s = import_free_span(m, 0x180);
    test::require(s.lo == 0x105 && s.hi == 0x200, "span between two imports");
    s = import_free_span(m, 0x04000000);
    test::require(s.lo == 0x201 && s.hi == 0xFFFFFFFC && s.contains(0xFFFFFFF8), "span above the program's imports");
    s = import_free_span(m, 0xFFFFFFFD);
    test::require(s.lo == 0xFFFFFFFD && s.hi == (uint64_t{1} << 32) && s.contains(UINT32_MAX), "span above the last import");
    std::map<uint32_t, int> zero{{0, 0}};
    test::require(!import_free_span(zero, 0).contains(0) && import_free_span(zero, 4).lo == 1, "import at address 0");
    test::require(interpchain::parse_mode(nullptr) == 0 && interpchain::parse_mode("1") == 1 &&
                  interpchain::parse_mode("2") == 2 && interpchain::parse_mode("0") == 0 &&
                  interpchain::parse_mode("3") == 0 && interpchain::parse_mode("") == 0 &&
                  interpchain::parse_mode("22") == 0, "word values");
}

void test_same_result_every_rule() {
    // 3 + 5 * 2 + bl = 14 instructions to the slot, then addi, bl, addi, blr, native = 19.
    const Outcome off = run(0, true, 1000);
    test::require(off.r3 == 5 + 16 + 32 && off.r4 == 0xDEADBEEF && off.r5 == 0x100 && off.hle == 1 &&
                  off.instructions == 19 && off.category == SliceCategory::terminal && off.chained == 0,
                  "the dispatcher-only run is the reference");
    const Outcome one = run(1, true, 1000);
    test::require(one == off && one.chained == 0, "rule 1 never chains above the first import");
    const Outcome two = run(2, true, 1000);
    test::require(two == off, "rule 2 reaches the same state, counts and stop");
    // Trip 1: 13 chained steps up to the slot. Trip 2 after the import: bl, addi (other span), blr.
    test::require(two.chained == 16, "rule 2 chains in the module and across the slot");
    // Without a low import both rules see the module below the first import (the slot).
    const Outcome one_high = run(1, false, 1000);
    // 13 steps up to the slot, then the bl at +28; the code behind the slot is above the first import.
    test::require(one_high == off && one_high.chained == 14, "rule 1 chains below the first import and stops there");
    test::require(run(2, false, 1000) == off && run(2, false, 1000).chained == 16, "rule 2 without a low import");
}

void test_stops() {
    for (const uint64_t budget : {1u, 2u, 7u, 13u, 14u, 15u, 16u, 17u, 18u}) {
        const Outcome off = run(0, true, budget), two = run(2, true, budget);
        test::require(two == off && two.instructions == budget && two.category == SliceCategory::quantum,
                      "rule 2 ends on the exact slice boundary");
    }
    const Outcome at_slot = run(2, true, 14);
    test::require(at_slot.pc == kSlot && at_slot.hle == 0, "the import is not run or skipped by the chain");
    const Outcome before_native = run(2, true, 18);
    test::require(before_native.pc == kNative && before_native.r4 != 0xDEADBEEF, "the chain stops at a native entry");
    // The chain needs the lean dispatcher: with native chaining off nothing chains.
    const Outcome plain = run(2, true, 1000, 0);
    test::require(plain == run(0, true, 1000, 0) && plain.chained == 0, "no chain without native chaining");
}
}

int main() {
    test_spans();
    test_same_result_every_rule();
    test_stops();
    nwii::runtime::interpchain::mode_override().store(-1);
    std::puts("interp_chain_test ok");
    return 0;
}
