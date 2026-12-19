#include "integer_regions_program.h"
#include "nwiiu/recomp/native_generator.h"
#include "nwiiu/recomp/region_codegen.h"
#include "runtime/executor.h"
#include "runtime/ppc_integer_region.h"
#include "test_support.h"

#include <array>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace nwii::runtime;
extern "C" void checked_plain(CPUContext&, GuestMemory&);
extern "C" void checked_batch(CPUContext&, GuestMemory&);
extern "C" void scalar_plain(CPUContext&, GuestMemory&);
extern "C" void scalar_batch(CPUContext&, GuestMemory&);

namespace {
using namespace integer_test;
using ppc::integer_region::probe;
using test::require;

void planner() {
    using namespace nwiiu::recomp;
    setenv("NWIIU_NATIVE_REGIONS", "1", 1);
    unsetenv("NWIIU_INTEGER_REGIONS");
    const auto original = generate_native_block("kernel", text, words, {});
    setenv("NWIIU_INTEGER_REGIONS", "0", 1);
    require(generate_native_block("kernel", text, words, {}) == original &&
            original.find("integer_region") == std::string::npos, "off by default");
    setenv("NWIIU_INTEGER_REGIONS", "1", 1);
    const auto plan = selected_native_regions(words);
    require(plan.size() == 1 && plan[0].integer && plan[0].used == 2 &&
            plan[0].first == 0 && plan[0].end == words.size(), "two stable bases");
    const auto& a = plan[0].spans[0];
    const auto& b = plan[0].spans[1];
    require(a.base == 1 && a.lo == -4 && a.hi == 16 && a.read && a.write &&
            b.base == 2 && b.lo == 0 && b.hi == 12 && b.read && !b.write,
            "half-open bounds and union of permission requirements");

    const std::array stack{d(36, 31, 1, -12), d(44, 0, 1, -8),
                           d(38, 1, 1, -6), d(36, 29, 1, -4)};
    require(selected_native_regions(stack).size() == 1, "stack stores");
    for (auto barrier : {d(32, 1, 1, 0), d(32, 3, 0, 0), d(37, 3, 1, 8),
                         d(32, 3, 1, 4095), d(14, 1, 1, 4), 0x48000004u,
                         0x7c001828u, 0x7c00192du, 0x7c0004acu, 0xffffffffu}) {
        auto split = stack;
        split[1] = barrier;
        require(selected_native_regions(split).empty(), "reject unsafe or short runs");
    }
    auto split = words;
    split[0] = d(32, 2, 1, 4);
    require(integer_region_at(split, 0).end == 1, "a later base cannot be preloaded");
    split = words;
    split[3] = d(32, 1, 2, 4);
    require(integer_region_at(split, 0).end == 3, "load clobbers another base");
    split[3] = d(32, 4, 3, 4);
    require(integer_region_at(split, 0).end == 3, "limit base count");
    require(integer_region_at(std::vector<uint32_t>(40, stack[0]), 0).end == 16,
            "limit region length");

    std::vector<uint32_t> mixed(stack.begin(), stack.end());
    mixed.insert(mixed.end(), 4, d(50, 1, 2, 0));
    mixed.insert(mixed.end(), words.begin(), words.end());
    const auto runs = selected_native_regions(mixed);
    require(runs.size() == 3 && runs[0].integer && !runs[1].integer && runs[2].integer &&
            runs[0].end == runs[1].first && runs[1].end == runs[2].first,
            "FP and integer regions retain program order");
}

void guards(bool disabled) {
    GuestMemory m(GmemMode::fast);
    CPUContext cpu;
    const MemoryPermissions rw{true, true, false};
    m.map(0, 0x2000, rw);
    m.map(0xfffff000, 0x1000, rw);
    m.map(0x2000, 0x100, rw);
    m.write32(0, 1, 0);
    m.write32(0xfffffffc, 2, 0);
    m.write32(0x2000, 3, 0);
    require((probe<true, true>(cpu, m, 4, -4, 4) == nullptr) == disabled,
            "runtime switch and cooperative execution gate");
    if (disabled) return;
    const auto resident = m.resident_bytes();
    require(!probe<true, true>(cpu, m, 0, -4, 4) &&
            !probe<true, true>(cpu, m, 0xfffffffc, 4, 4) &&
            !probe<true, true>(cpu, m, 0xfffffffc, 0, 5) &&
            probe<true, true>(cpu, m, 0xfffffffc, 0, 4) &&
            !probe<true, true>(cpu, m, 0x1000, 0, 1) &&
            !probe<true, true>(cpu, m, 0x2000, 0, 1) &&
            !probe<true, true>(cpu, m, 0x3000, 0, 1) &&
            m.resident_bytes() == resident, "no wrap, partial pages or first-touch effects");
    m.write32(0x1000, 4, 0);
    require(!probe<true, true>(cpu, m, 0xffe, 0, 4), "crossing two valid pages");
    cpu.reservation_valid = true;
    require(!probe<true, true>(cpu, m, 0, 0, 1), "live reservation");
    cpu.reservation_valid = false;
    setenv("NWIIU_MATRIX_TRACE", "1", 1);
    GuestMemory traced(GmemMode::fast);
    unsetenv("NWIIU_MATRIX_TRACE");
    traced.map(0, 0x1000, rw);
    traced.write32(0, 0, 0);
    require(!probe<true, true>(cpu, traced, 0, 0, 4), "tracing forces scalar");
}

void callbacks() {
    // The first store changes r1 via a callback. A speculative access,
    // stale pointer or replay of a committed store changes this sequence.
    struct Log {
        CPUContext cpu;
        std::vector<uint32_t> addresses;
    } log;
    GuestMemoryCallbacks cb{};
    cb.context = &log;
    cb.read8 = [](void* p, uint32_t a) -> uint8_t {
        static_cast<Log*>(p)->addresses.push_back(a);
        return 0x81;
    };
    cb.read16 = [](void* p, uint32_t a) -> uint16_t {
        static_cast<Log*>(p)->addresses.push_back(a);
        return 0x8001;
    };
    cb.read32 = [](void* p, uint32_t a) {
        static_cast<Log*>(p)->addresses.push_back(a);
        return a;
    };
    cb.write8 = [](void* p, uint32_t a, uint8_t) {
        static_cast<Log*>(p)->addresses.push_back(a);
    };
    cb.write16 = [](void* p, uint32_t a, uint16_t v) {
        require(v == 0x8001, "callback sees the loaded value");
        static_cast<Log*>(p)->addresses.push_back(a);
    };
    cb.write32 = [](void* p, uint32_t a, uint32_t) {
        auto& state = *static_cast<Log*>(p);
        state.addresses.push_back(a);
        state.cpu.gpr[1] = 0x3000;
    };
    cb.read64 = [](void*, uint32_t) -> uint64_t { return 0; };
    cb.write64 = [](void*, uint32_t, uint64_t) {};
    cb.read_bytes = [](void*, uint32_t, uint8_t*, uint32_t) {};
    cb.write_bytes = [](void*, uint32_t, const uint8_t*, uint32_t) {};
    GuestMemory memory(cb);
    log.cpu.gpr[1] = 0x1000;
    log.cpu.gpr[2] = 0x2000;
    log.cpu.pc = text;
    checked_batch(log.cpu, memory);
    require(log.addresses == std::vector<uint32_t>{0xffc, 0x2000, 0x3002, 0x2004,
                                                    0x3006, 0x2007, 0x2008, 0x300c} &&
            log.cpu.instruction_count == words.size(), "callbacks run once, in order");
}

void compare(GmemMode mode) {
    ExecutionImage image{};
    image.memory = GuestMemory(mode);
    auto& memory = image.memory;
    std::vector<uint8_t> code(4 * words.size());
    for (size_t i = 0; i < words.size(); ++i) test::put_be32(code, 4 * i, words[i]);
    memory.map(text, 0x1000, {true, false, true}, code);
    memory.map(0x1000, 0x2000, {true, true, false});
    memory.map(0x4000, 0x1000, {true, false, false}, code);
    memory.map(0x5000, 0x1000, {false, true, false}, code);
    Executor interpreter(image);
    std::vector<std::unique_ptr<Executor>> natives;
    for (NativeThunk entry : {scalar_plain, scalar_batch, checked_plain, checked_batch}) {
        auto& executor = natives.emplace_back(std::make_unique<Executor>(image));
        executor->register_native(text, words.size(), entry, entry);
    }
    std::mt19937 random(0x1521);
    std::array<uint8_t, 0x2000> initial{}, expected{}, actual{};
    for (auto& byte : initial) byte = static_cast<uint8_t>(random());
    auto check = [&](uint32_t first, uint32_t second, size_t budget = words.size(),
                     int fault = -1, bool reserved = false) {
        CPUContext input{};
        for (auto& reg : input.gpr) reg = random();
        input.pc = text;
        input.instruction_count = 117;
        input.gpr[1] = first;
        input.gpr[2] = second;
        input.cr[3] = 9;
        input.lr = random();
        input.ctr = random();
        input.xer = random();
        input.reservation_valid = reserved;
        input.reservation_address = first;
        input.reservation_value = random();
        auto run = [&](Executor& executor, CPUContext& cpu, auto& bytes) {
            memory.write_bytes(0x1000, initial, 0);
            auto slice = executor.run_slice(cpu, input.instruction_count + budget);
            memory.read_bytes(0x1000, bytes, 0);
            return slice;
        };
        auto reference = input;
        const auto ref = run(interpreter, reference, expected);
        require(ref.terminal.has_value() == (fault >= 0), "expected interpreter outcome");
        if (fault >= 0)
            require(reference.pc == text + 4u * fault &&
                    reference.instruction_count == input.instruction_count + fault + 1,
                    "charge the prefix including the faulting instruction");
        for (auto& executor : natives) {
            auto cpu = input;
            const auto before = executor->native_dispatch_count();
            const auto got = run(*executor, cpu, actual);
            require(executor->native_dispatch_count() - before == (budget >= words.size()),
                    "native code only with sufficient instruction budget");
            require(got.category == ref.category && cpu.pc == reference.pc &&
                    cpu.instruction_count == reference.instruction_count &&
                    cpu.gpr == reference.gpr && cpu.fpr == reference.fpr &&
                    cpu.lr == reference.lr && cpu.ctr == reference.ctr &&
                    cpu.cr == reference.cr && cpu.xer == reference.xer &&
                    cpu.fpscr == reference.fpscr && cpu.gqr == reference.gqr &&
                    cpu.running == reference.running &&
                    cpu.reservation_valid == reference.reservation_valid &&
                    cpu.reservation_address == reference.reservation_address &&
                    cpu.reservation_value == reference.reservation_value &&
                    actual == expected, "guest state, slice and memory parity");
            if (ref.terminal) {
                const auto& stop = *ref.terminal;
                require(got.terminal && got.terminal->category == StopCategory::guest_fault &&
                        got.terminal->pc == stop.pc && got.terminal->fault_width == stop.fault_width &&
                        got.terminal->fault_address == stop.fault_address &&
                        got.terminal->fault_access == stop.fault_access &&
                        got.terminal->raw_instruction == stop.raw_instruction &&
                        got.terminal->instruction_count == stop.instruction_count,
                        "precise fault metadata");
            }
        }
    };
    for (size_t i = 0; i < words.size(); ++i) {
        const uint32_t boundary = 0x3000 - nwiiu::analyzer::PpcInstruction{words[i]}.simm();
        check(boundary, boundary, words.size(), static_cast<int>(i));
        check(0x1101, 0x10fd, i);
    }
    check(0x4010, 0x1100, words.size(), 0); // write to read-only
    check(0x1100, 0x5000, words.size(), 1); // read from write-only after a store
    check(0x1100, 0x4000);                 // read-only span
    check(0, 0x1100, words.size(), 0);     // negative displacement wraps
    check(0x10ff, 0xfffffffe, words.size(), 1);
    check(0x2ff3, 0x1100, words.size(), 7); // last word straddles an unmapped page
    check(0x2001, 0x1ffd);                 // unaligned, valid cross-page
    check(0x1101, 0x10fd, words.size(), -1, true);
    for (int i = 0; i < 512; ++i) {
        const uint32_t base = 0x1040 + random() % 0xf80;
        check(base, base - (i % 13));
    }
}
}

int main(int argc, char**) {
    const bool disabled = argc > 1;
    if (!disabled) {
        setenv("NWIIU_HOST_THREADS", "0", 1);
        planner();
    }
    guards(disabled);
    callbacks();
    compare(GmemMode::fast);
    if (!disabled) {
        compare(GmemMode::arena);
        compare(GmemMode::legacy);
    }
}
