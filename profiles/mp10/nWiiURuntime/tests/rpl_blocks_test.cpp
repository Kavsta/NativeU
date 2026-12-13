#include "runtime/rpl_blocks.h"
#include "runtime/ppc_semantics.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <random>

using namespace nwii::runtime;
namespace {
constexpr uint32_t base = 0x06100000;
constexpr std::array<uint8_t, 8> text{0x38,0x63,0,1, 0x38,0x63,0,2};

void add_pair(CPUContext& cpu, GuestMemory& memory) {
    guard_rpl_block(cpu, memory, text);
    ppc::trace_instruction(cpu, 0x38630001);
    ppc::addi(cpu, 3, 3, 1);
    ppc::trace_instruction(cpu, 0x38630002);
    ppc::addi(cpu, 3, 3, 2);
}

void patch(CPUContext& cpu, GuestMemory&) {
    ppc::trace_instruction(cpu, 0x38630005);
    ppc::addi(cpu, 3, 3, 5);
}

void check_guards() {
    const RplBlock blocks[]{{0, text, add_pair}};
    const RplCatalog catalog{"test", "digest", blocks};
    ExecutionImage image;
    image.memory = GuestMemory(GmemMode::fast);
    RplLinkedModule module;
    module.name = "test";
    module.sha256 = "digest";
    module.segments.push_back({base, 8, {true, false, true}, {text.begin(), text.end()}});
    image.memory.map(base, 8, {true, false, true}, text);
    Executor exec(image);
    auto install = [&]{ return install_rpl_blocks(exec, image, module, catalog); };
    module.sha256 = "different";
    test::require(!install(), "wrong module version");
    module.sha256 = "digest";
    module.name = "other";
    test::require(!install(), "wrong module identity");
    module.name = "test";
    module.segments.front().permissions.writable = true;
    test::require(!install(), "writable guest text");
    module.segments.front().permissions.writable = false;
    module.segments.front().initial_data[7] = 7;
    test::require(!install(), "relocated guest word");
    module.segments.front().initial_data[7] = 2;
    image.branch_overrides.emplace(base + 4, base);
    test::require(!install(), "branch override inside block");
    image.branch_overrides.clear();
    image.imports.emplace(base + 4, ImportTarget{"test", "call"});
    test::require(!install(), "import inside block");
    image.imports.clear();
    test::require(install() == 1, "matching immutable block");
    auto run = [&](uint64_t count) {
        CPUContext cpu;
        cpu.pc = base;
        const auto slice = exec.run_slice(cpu, count);
        test::require(slice.category == SliceCategory::quantum &&
                      cpu.instruction_count == count && cpu.history_size == count &&
                      cpu.pc == base + 4 * count, "exact slice and history");
        return cpu.gpr[3];
    };
    test::require(run(1) == 1 && exec.native_dispatch_count() == 0, "short budget");
    test::require(run(2) == 3 && exec.native_dispatch_count() == 1, "whole block");
    image.memory.patch32(base + 4, 0x38630009);
    test::require(run(2) == 10, "late code write retires the stale thunk");
    image.memory.patch32(base + 4, 0x38630002);
    test::require(install() == 1, "reinstall after restoring guest code");
    exec.register_patch(base + 4, patch);
    test::require(run(2) == 6 && !install(), "interior host hook takes precedence");
}

bool equivalent(const CPUContext& a, const CPUContext& b) {
    return a.gpr == b.gpr && a.fpr == b.fpr && a.cr == b.cr && a.xer == b.xer &&
           a.lr == b.lr && a.ctr == b.ctr && a.pc == b.pc && a.fpscr == b.fpscr &&
           a.running == b.running && a.reservation_address == b.reservation_address &&
           a.reservation_value == b.reservation_value && a.reservation_valid == b.reservation_valid &&
           a.instruction_count == b.instruction_count && a.pc_history == b.pc_history &&
           a.current_instruction == b.current_instruction && a.history_size == b.history_size &&
           a.history_cursor == b.history_cursor;
}

// Exercise the exact compiled player catalog at another load address, with
// synthetic inputs. No title files or saves are read by this executable.
void compare_blocks(RplCatalog catalog, int trials) {
    if (catalog.blocks.empty()) return;
    RplLinkedModule module;
    module.name = catalog.name;
    module.sha256 = catalog.digest;
    auto& seg = module.segments.emplace_back();
    seg.address = base;
    seg.permissions = {true, false, true};
    for (const auto& block : catalog.blocks) {
        seg.size = std::max(seg.size, block.offset + uint32_t(block.bytes.size()));
        seg.initial_data.resize(seg.size);
        std::copy(block.bytes.begin(), block.bytes.end(), seg.initial_data.begin() + block.offset);
    }
    ExecutionImage ref, native;
    constexpr uint32_t data = 0x10000000;
    std::vector<uint8_t> seed(65536), a(seed.size()), b(seed.size());
    std::mt19937 rng(12345);
    for (auto& byte : seed) byte = uint8_t(rng());
    // Exercise relocated constant loads on mapped synthetic data as well
    // as faults. Do not require a copy of the game's data section.
    constexpr uint32_t constants = 0x080C0000;
    for (auto* image : {&ref, &native}) {
        image->memory = GuestMemory(GmemMode::fast);
        image->memory.map(base, seg.size, seg.permissions, seg.initial_data);
        image->memory.map(constants, seed.size(), {true, false, false}, seed);
        image->memory.map(data, seed.size(), {true, true, false}, seed);
    }
    Executor interpreter(ref), compiled(native);
    test::require(install_rpl_blocks(compiled, native, module, catalog) == catalog.blocks.size(),
                  "mount every generated block");
    int mismatches = 0, faults = 0;
    for (const auto& block : catalog.blocks) {
        for (int trial = 0; trial < trials; ++trial) {
            CPUContext l;
            l.pc = base + block.offset;
            l.instruction_count = trial * 27;
            l.history_cursor = (trial * 27) % 32;
            l.history_size = std::min<size_t>(trial * 27, 32);
            l.lr = rng() & ~3u;
            l.ctr = rng();
            l.xer = rng();
            for (auto& reg : l.gpr)
                reg = trial == 0 ? rng() : data + 32768 + (rng() & 0xff0u);
            for (auto& cr : l.cr) cr = rng() & 15;
            for (auto& pair : l.fpr)
                for (auto& lane : pair) lane = std::bit_cast<uint64_t>(double(int32_t(rng())) / 16384.);
            auto r = l;
            const auto count = l.instruction_count + block.bytes.size() / 4;
            const auto x = interpreter.run_slice(l, count);
            const auto y = compiled.run_slice(r, count);
            if (x.terminal) ++faults;
            ref.memory.read_bytes(data, a, 0);
            native.memory.read_bytes(data, b, 0);
            if (!equivalent(l, r) || x.category != y.category || a != b ||
                (x.terminal && (!y.terminal || x.terminal->fault_address != y.terminal->fault_address ||
                 x.terminal->fault_width != y.terminal->fault_width ||
                 x.terminal->fault_access != y.terminal->fault_access ||
                 x.terminal->raw_instruction != y.terminal->raw_instruction))) {
                if (++mismatches <= 8) {
                    std::fprintf(stderr, "RPL mismatch +%x trial=%d pc=%x/%x\n", block.offset, trial, l.pc, r.pc);
                    if (a != b) {
                        const auto diff = std::mismatch(a.begin(), a.end(), b.begin());
                        std::fprintf(stderr, "memory +%zx ref=%02x native=%02x\n",
                                     size_t(diff.first - a.begin()), *diff.first, *diff.second);
                    }
                    if (l.fpr != r.fpr) std::fprintf(stderr, "floating registers differ\n");
                }
            }
            if (a != seed) ref.memory.write_bytes(data, seed, 0);
            if (b != seed) native.memory.write_bytes(data, seed, 0);
        }
    }
    std::printf("blocks=%zu trials=%zu faults=%d mismatches=%d\n",
                catalog.blocks.size(), catalog.blocks.size() * trials, faults, mismatches);
    test::require(!mismatches && compiled.native_dispatch_count() == catalog.blocks.size() * trials,
                  "native RPL blocks must agree with the interpreter");
}
} // namespace

int main() {
    check_guards();
    // Preserve the original deterministic sequence and exercise the longer
    // sequence that exposed opposite-sign NaN propagation in paired math.
    compare_blocks(player_rpl_catalog(), 32);
    compare_blocks(player_rpl_catalog(), 256);
}
