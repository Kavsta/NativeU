// asa-unityperf: the generated blocks of a synthetic module (companion_fixture.cpp, registered in
// the catalog by its static initializer) reach the interpreter's state, and install refuses
// everything that is not exactly the code they were generated from. No title code.
#undef NDEBUG
#include "companion_program.h"
#include "runtime/companion_blocks.h"
#include "runtime/exec_counters.h"
#include "runtime/executor.h"
#include "runtime/patch_guard.h"
#include "runtime/ppc_semantics.h"
#include "test_support.h"

#include <cstdlib>

namespace {
using namespace nwii::runtime;
using namespace companion_program;

void native_exit(CPUContext& cpu, GuestMemory&) {
    ppc::trace_instruction(cpu, 0x60000000);
    cpu.running = false;
}

ExecutionImage make_image(bool writable_text = false) {
    ExecutionImage image;
    const auto code = bytes();
    image.memory.map(kText, static_cast<uint32_t>(code.size()), {true, writable_text, true}, code);
    image.memory.map(kData, 0x100, {true, true, false});
    image.branch_overrides.emplace(kRoutedSite, kFunction);
    return image;
}

struct Outcome {
    CPUContext cpu;
    uint32_t stored;
    uint64_t interpreted, dispatches;
    SliceCategory category;
};

bool same_state(const Outcome& a, const Outcome& b) {
    return a.cpu.gpr == b.cpu.gpr && a.cpu.cr == b.cpu.cr && a.cpu.xer == b.cpu.xer && a.cpu.lr == b.cpu.lr &&
           a.cpu.ctr == b.cpu.ctr && a.cpu.pc == b.cpu.pc && a.cpu.instruction_count == b.cpu.instruction_count &&
           a.cpu.running == b.cpu.running && a.stored == b.stored && a.category == b.category;
}

Outcome run(bool install, bool verify, uint64_t budget, int native_chain, CompanionInstall* report = nullptr) {
    auto image = make_image();
    Executor executor(image);
    executor.set_native_chain(native_chain);
    executor.register_native(kExit, 1, native_exit);
    if (install) {
        const auto result = install_companion_blocks(executor, image, companion_catalog(), verify);
        if (report != nullptr) *report = result;
    }
    Outcome outcome;
    outcome.cpu.pc = kText;
    const uint64_t steps = execcount::global().interp_steps.load();
    const auto slice = executor.run_slice(outcome.cpu, budget);
    outcome.category = slice.category;
    outcome.interpreted = execcount::global().interp_steps.load() - steps;
    outcome.dispatches = executor.native_dispatch_count();
    outcome.stored = image.memory.read32(kData + 0x40, 0);
    return outcome;
}

void test_catalog_and_words() {
    test::require(companion_catalog().size() == 7, "the generated unit registers its seven blocks");
    size_t routed = 0;
    for (const auto& block : companion_catalog()) {
        if (!block.routed) continue;
        ++routed;
        test::require(block.address + (block.count - 1) * 4 == kRoutedSite && block.routed_target == kFunction,
                      "the block that ends with the routed call carries its target");
    }
    test::require(routed == 1, "one routed block");
    for (const auto& block : companion_catalog()) {
        test::require(block.thunk != nullptr && block.verify != nullptr && block.bytes != nullptr &&
                      block.count >= 1 && block.address >= kText && block.address < kText + 0x80,
                      "catalog rows are complete");
    }
    test::require(!companion_enabled() && !companion_verify(), "both words are off by default");
}

void test_same_state_as_the_interpreter() {
    for (const int chain : {0, 2}) {
        const Outcome reference = run(false, false, 1000, chain);
        // 3 + 10 * 3 + 4 + 6 (function, blt not taken) + 2 = 45 interpreted, then the exit native.
        test::require(reference.category == SliceCategory::terminal && reference.cpu.gpr[3] == 131 &&
                      reference.stored == 130 && reference.cpu.gpr[7] == static_cast<uint32_t>(-4225) &&
                      reference.interpreted == 45 && reference.cpu.instruction_count == 46,
                      "the interpreter run is the reference");
        CompanionInstall report;
        const Outcome native = run(true, false, 1000, chain, &report);
        test::require(report.offered == 7 && report.installed == 7 && report.changed == 0 && report.blocked == 0,
                      "every block installs over its own code");
        test::require(same_state(native, reference), "native blocks reach the interpreter's state and counts");
        test::require(native.interpreted == 0 && native.dispatches > 0, "the module code ran as blocks");
        const Outcome checked = run(true, true, 1000, chain);
        test::require(same_state(checked, reference) && checked.interpreted == 0, "the verifying entries too");
        // The routed call went to the loader's target, not to the encoded one.
        test::require(native.cpu.gpr[7] != 0, "the routed bl reached the function");
        for (uint64_t budget = 1; budget < reference.cpu.instruction_count; ++budget) {
            // A block that does not fit the rest of the slice is not entered (the interpreter
            // takes its instructions), so every budget stops on the same instruction.
            const Outcome a = run(false, false, budget, chain), b = run(true, false, budget, chain);
            test::require(a.cpu.instruction_count == budget && same_state(a, b),
                          "every slice end matches the interpreter exactly");
        }
    }
}

void test_resumed_slices_match() {
    // Many short slices: blocks that do not fit leave their instructions to the interpreter.
    for (const uint64_t quantum : {1u, 2u, 3u, 5u, 7u}) {
        auto image = make_image();
        Executor executor(image);
        executor.set_native_chain(2);
        executor.register_native(kExit, 1, native_exit);
        static_cast<void>(install_companion_blocks(executor, image, companion_catalog(), false));
        CPUContext cpu;
        cpu.pc = kText;
        SliceCategory category = SliceCategory::quantum;
        for (int guard = 0; guard < 1000 && category == SliceCategory::quantum; ++guard) {
            category = executor.run_slice(cpu, cpu.instruction_count + quantum).category;
        }
        const Outcome reference = run(false, false, 1000, 2);
        test::require(category == SliceCategory::terminal && cpu.gpr == reference.cpu.gpr &&
                      cpu.instruction_count == reference.cpu.instruction_count && cpu.lr == reference.cpu.lr &&
                      cpu.cr == reference.cpu.cr && image.memory.read32(kData + 0x40, 0) == reference.stored,
                      "sliced native + interpreter mix reaches the same state");
    }
}

void test_install_refusals() {
    const auto catalog = companion_catalog();
    {   // other bytes at the address (another module version or layout)
        auto image = make_image();
        image.memory.patch32(kText + 16, 0x38630004);  // inside block +12
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 6 && r.changed == 1 && r.blocked == 0, "a block over changed bytes is left out");
        CPUContext cpu;
        cpu.pc = kText;
        executor.set_native_chain(2);
        executor.register_native(kExit, 1, native_exit);
        static_cast<void>(executor.run_slice(cpu, 1000));
        test::require(cpu.gpr[3] == 141, "the changed code runs on the interpreter with its new meaning");
    }
    {   // writable text is never baked
        auto image = make_image(true);
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 0 && r.blocked == 7, "writable text installs nothing");
    }
    {   // nothing mapped there
        ExecutionImage image;
        image.memory.map(kData, 0x100, {true, true, false});
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 0 && r.blocked == 7, "unmapped addresses install nothing");
    }
    {   // an import address inside a block belongs to the dispatcher
        auto image = make_image();
        image.imports.emplace(kText + 4, ImportTarget{"coreinit", "X"});
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 6 && r.blocked == 1, "an import in the range blocks that block");
    }
    {   // a loader-routed branch the block does not end with
        auto image = make_image();
        image.branch_overrides.emplace(kText + 28, kFunction);
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 6 && r.blocked == 1, "a routed site inside a block blocks it");
    }
    {   // the routed call goes somewhere else in this run (the code word is the same)
        auto image = make_image();
        image.branch_overrides[kRoutedSite] = kFunction + 4;
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 6 && r.blocked == 1 && r.changed == 0,
                      "another routed target blocks the block that ends with the call");
    }
    {   // the call is not routed in this run
        auto image = make_image();
        image.branch_overrides.clear();
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 6 && r.blocked == 1, "a routed block needs its route");
    }
    {   // a route on a last instruction the block was generated without
        auto image = make_image();
        image.branch_overrides.emplace(kText + 20, kText);  // the bdnz
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 6 && r.blocked == 1, "an unknown route on the last instruction blocks");
    }
    {   // another native block already starts inside the range (or at its start)
        for (const uint32_t at : {kText + 24, kText + 28}) {
            auto image = make_image();
            Executor executor(image);
            executor.register_native(at, 1, native_exit);
            const auto r = install_companion_blocks(executor, image, catalog, false);
            test::require(r.installed == 6 && r.blocked == 1, "an existing native block is never replaced or run through");
        }
        auto image = make_image();
        Executor executor(image);
        const CompanionBlock twice[] = {catalog[0], catalog[0]};
        const auto r = install_companion_blocks(executor, image, twice, false);
        test::require(r.installed == 1 && r.blocked == 1, "a repeated row installs once");
    }
    {   // code that is not executable
        ExecutionImage image;
        image.memory.map(kText, 0x80, {true, false, false}, bytes());
        image.memory.map(kData, 0x100, {true, true, false});
        image.branch_overrides.emplace(kRoutedSite, kFunction);
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 0 && r.blocked == 7, "non-executable memory installs nothing");
    }
    {   // a range over a read-only and a writable mapping
        ExecutionImage image;
        const auto code = bytes();
        image.memory.map(kText, 0x10000, {true, false, true}, code);
        image.memory.map(kText + 0x10000, 0x10000, {true, true, true});
        Executor executor(image);
        static const uint8_t nops[8] = {0x60, 0, 0, 0, 0, 0, 0, 0};
        image.memory.patch32(kText + 0xFFFC, 0x60000000);
        const CompanionBlock straddle[] = {{kText + 0xFFFC, 2, nops, native_exit, native_exit}};
        const auto r = install_companion_blocks(executor, image, straddle, false);
        test::require(r.installed == 0 && r.blocked == 1, "a partly writable range is writable");
    }
    {   // a host patch in the range
        auto image = make_image();
        Executor executor(image);
        executor.register_patch(kText + 0x44, native_exit);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        test::require(r.installed == 6 && r.blocked == 1, "a patched address blocks its block");
    }
    {   // a code patch (patch guard) in the range, with no executor hook
        const uint32_t patched[] = {kText + 0x48};
        set_patched_addresses(patched, 1);
        auto image = make_image();
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, catalog, false);
        set_patched_addresses(nullptr, 0);
        test::require(r.installed == 6 && r.blocked == 1, "a guarded code patch blocks its block");
    }
    {   // 64 instructions at most, also when the code is there and matches
        ExecutionImage image;
        std::vector<uint8_t> nops;
        for (int i = 0; i < 80; ++i) nops.insert(nops.end(), {0x60, 0, 0, 0});
        image.memory.map(kText, 0x10000, {true, false, true}, nops);
        Executor executor(image);
        const CompanionBlock rows[] = {{kText, kCompanionMaxInstructions + 1, nops.data(), native_exit, native_exit},
                                       {kText + 0x200, 0, nops.data(), native_exit, native_exit}};
        const auto over = install_companion_blocks(executor, image, rows, false);
        test::require(over.installed == 0 && over.blocked == 2, "65 matching instructions are still refused");
        const CompanionBlock fits[] = {{kText, kCompanionMaxInstructions, nops.data(), native_exit, native_exit}};
        test::require(install_companion_blocks(executor, image, fits, false).installed == 1, "64 install");
    }
    {   // the verifying install registers the verifying entry, the plain one the plain entry
        for (const bool verify : {false, true}) {
            static int plain_runs, verify_runs;
            plain_runs = verify_runs = 0;
            const NativeThunk plain = [](CPUContext& cpu, GuestMemory& memory) { ++plain_runs; native_exit(cpu, memory); };
            const NativeThunk checked = [](CPUContext& cpu, GuestMemory& memory) { ++verify_runs; native_exit(cpu, memory); };
            auto image = make_image();
            Executor executor(image);
            const CompanionBlock row[] = {{kText + 0x54, 1, companion_catalog()[6].bytes, plain, checked}};
            test::require(install_companion_blocks(executor, image, row, verify).installed == 1, "the row installs");
            CPUContext cpu;
            cpu.pc = kText + 0x54;
            static_cast<void>(executor.run_slice(cpu, 10));
            test::require(plain_runs == (verify ? 0 : 1) && verify_runs == (verify ? 1 : 0),
                          "verify picks the checked entry");
        }
    }
    {   // malformed rows
        static const uint8_t code[4] = {0x60, 0, 0, 0};
        const CompanionBlock bad[] = {
            {kText, 0, code, native_exit, native_exit},
            {kText, kCompanionMaxInstructions + 1, code, native_exit, native_exit},
            {kText + 2, 1, code, native_exit, native_exit},
            {kText, 1, nullptr, native_exit, native_exit},
            {kText, 1, code, nullptr, native_exit},
            {0xFFFFFFFC, 2, code, native_exit, native_exit},
        };
        auto image = make_image();
        Executor executor(image);
        const auto r = install_companion_blocks(executor, image, bad, false);
        test::require(r.offered == 6 && r.installed == 0 && r.blocked == 6, "malformed rows are refused");
        const CompanionBlock no_verify[] = {{kText + 0x54, 1, companion_catalog()[6].bytes, native_exit, nullptr}};
        test::require(install_companion_blocks(executor, image, no_verify, true).blocked == 1 &&
                      install_companion_blocks(executor, image, no_verify, false).installed == 1,
                      "the verifying install needs a verifying entry");
    }
}
}

void test_needs_the_arena() {
    auto image = make_image();
    Executor executor(image);
    const auto r = install_companion_blocks(executor, image, companion_catalog(), false);
    test::require(!image.memory.has_arena() && r.installed == 0 && r.blocked == 7,
                  "paged memory (no arena) installs nothing");
}

int main() {
    test_needs_the_arena();
    setenv("NWIIU_GMEM_FAST", "1", 1);  // arena memory, as every fast profile
    test_catalog_and_words();
    test_same_state_as_the_interpreter();
    test_resumed_slices_match();
    test_install_refusals();
    std::puts("companion_blocks_test ok");
    return 0;
}
