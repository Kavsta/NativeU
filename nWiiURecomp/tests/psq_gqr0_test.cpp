// nxpsq0 (--psq-gqr0): differential test of the inline GQR0 psq form against the interpreter.
// Every flavour of psq_gqr0_fixture's blocks (option on and off: plain, batch, batch + lean-pc, the NX
// chained fast flavour, pinned) runs the same random inputs as the interpreter: FPR bit patterns with
// NaN / sNaN / inf / denormal / overflow values, memory with float sNaN / denormal words, GQR0 float types
// (with and without scale, reserved types 1-3) and integer types (helper arm), addresses on the page end
// (a fault on lane 0 or lane 1), read-only and write-only pages, rA = 0, update forms, and a watched page.
// Compared: every register, pc, instruction count, guest memory, fault metadata, watch callback sequence.
#include "psq_gqr0_program.h"
#include "runtime/executor.h"
#include "runtime/memory_watch.h"
#include "runtime/ppc_semantics.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <tuple>
#include <vector>

using namespace nwii::runtime;

#define PSQ_BLOCKS(X)                                                                         \
    X(psq_off_plain) X(psq_on_plain) X(psq_off_batch) X(psq_on_batch) X(psq_off_lean)        \
    X(psq_on_lean) X(psq_off_nx) X(psq_on_nx) X(psq_off_pinned) X(psq_on_pinned)
#define PSQ_BLOCKS0(X)                                                                        \
    X(psq_off_g0_plain) X(psq_on_g0_plain) X(psq_off_g0_batch) X(psq_on_g0_batch)            \
    X(psq_off_g0_lean) X(psq_on_g0_lean) X(psq_off_g0_nx) X(psq_on_g0_nx)                    \
    X(psq_off_g0_pinned) X(psq_on_g0_pinned)
#define DECLARE(n) extern "C" void n(CPUContext&, GuestMemory&);
PSQ_BLOCKS(DECLARE)
PSQ_BLOCKS0(DECLARE)
#undef DECLARE

namespace {
using test::require;

struct WatchEvent {
    uint32_t address, size, pc;
    bool write;
    bool operator==(const WatchEvent&) const = default;
};
std::vector<WatchEvent> g_events;
void on_watch(void*, uint32_t address, uint32_t size, uint32_t pc, bool write) {
    g_events.push_back({address, size, pc, write});
}

constexpr uint64_t kDoubles[] = {
    0x7FF0000000000001ull,  // sNaN
    0xFFF4000000000123ull,  // sNaN with payload
    0x7FF8000000000000ull,  // qNaN
    0x7FFC00000000BEEFull,  // qNaN with payload
    0x7FF0000000000000ull,  // +inf
    0xFFF0000000000000ull,  // -inf
    0x0000000000000001ull,  // double denormal (float 0)
    0x8000000000000000ull,  // -0
    0x36A0000000000000ull,  // float denormal range
    0x47EFFFFFE0000000ull,  // float max
    0x47F0000000000000ull,  // float overflow
    0x3FF0000000000001ull,  // inexact in float
    0x7FEFFFFFFFFFFFFFull,  // double max
};
constexpr uint32_t kFloats[] = {0x7F800001u, 0xFFC00123u, 0x7F800000u, 0x00000001u,
                                0x80000000u, 0x007FFFFFu, 0x3F800000u, 0x7FBFFFFFu};
constexpr uint32_t kGqr0[] = {0, 0x3F003F00u, 0x00010003u, 0x00020001u, 0x00040000u,
                              0x00000007u, 0x00070007u, 0x00050004u, 0x08060806u};
constexpr uint32_t kGqr1[] = {0, 0x00060006u, 0x3F073F07u, 0x00000002u};

struct Native {
    const char* name;
    NativeThunk entry;
    bool mixed;
};

void put_code(GuestMemory& memory, uint32_t at, const uint32_t* words, size_t count) {
    std::vector<uint8_t> code(0x1000);
    for (size_t i = 0; i < count; ++i) {
        code[4 * i] = static_cast<uint8_t>(words[i] >> 24);
        code[4 * i + 1] = static_cast<uint8_t>(words[i] >> 16);
        code[4 * i + 2] = static_cast<uint8_t>(words[i] >> 8);
        code[4 * i + 3] = static_cast<uint8_t>(words[i]);
    }
    memory.map(at, 0x1000, {true, false, true}, code);
}

void compare(GmemMode mode, bool watch, unsigned seed) {
    ExecutionImage image{};
    image.memory = GuestMemory(mode);
    auto& memory = image.memory;
    put_code(memory, psq_test::text, psq_test::words.data(), psq_test::words.size());
    put_code(memory, psq_test::text0, psq_test::words0.data(), psq_test::words0.size());
    memory.map(0x0, 0x1000, {true, true, false});
    memory.map(0x1000, 0x2000, {true, true, false});
    memory.map(0x4000, 0x1000, {true, false, false});
    memory.map(0x5000, 0x1000, {false, true, false});
    std::mt19937 random(seed);
    std::vector<uint8_t> initial(0x3000);
    auto fill = [&] {
        for (auto& byte : initial) byte = static_cast<uint8_t>(random());
        for (int i = 0; i < 96; ++i) {  // float specials at random aligned / unaligned spots
            const uint32_t at = random() % (0x3000 - 4);
            const uint32_t v = kFloats[random() % std::size(kFloats)];
            for (int b = 0; b < 4; ++b) initial[at + b] = static_cast<uint8_t>(v >> (24 - 8 * b));
        }
    };
    fill();
    // Touch every data page once so the fast arena gives them fast bits (first-touch is not under test).
    memory.write_bytes(0x0, initial, 0);
    if (watch) {
        set_guest_access_watch(&on_watch, nullptr);
        require(watch_guest_pages(memory, 0x2000, 0x1000), "watch page 0x2000");
    }
    Executor interpreter(image);
    std::vector<Native> table;
#define ADD(n) table.push_back({#n, &n, true});
    PSQ_BLOCKS(ADD)
#undef ADD
#define ADD0(n) table.push_back({#n, &n, false});
    PSQ_BLOCKS0(ADD0)
#undef ADD0
    std::vector<std::unique_ptr<Executor>> natives;
    for (const Native& n : table) {
        auto& executor = natives.emplace_back(std::make_unique<Executor>(image));
        executor->register_native(n.mixed ? psq_test::text : psq_test::text0,
                                  n.mixed ? psq_test::words.size() : psq_test::words0.size(), n.entry, n.entry);
    }
    size_t faults = 0, runs = 0;
    auto check = [&](uint32_t r1, uint32_t r2) {
        CPUContext input{};
        for (auto& reg : input.gpr) reg = random();
        for (auto& f : input.fpr)
            for (auto& lane : f)
                lane = random() % 3 ? kDoubles[random() % std::size(kDoubles)]
                                    : (uint64_t{random()} << 32 | random());
        input.gpr[1] = r1;
        input.gpr[2] = r2;
        input.gqr[0] = kGqr0[random() % std::size(kGqr0)];
        input.gqr[1] = kGqr1[random() % std::size(kGqr1)];
        input.instruction_count = 117;
        input.lr = random();
        input.ctr = random();
        input.xer = random();
        for (bool mixed : {true, false}) {
            const uint32_t at = mixed ? psq_test::text : psq_test::text0;
            const size_t count = mixed ? psq_test::words.size() : psq_test::words0.size();
            input.pc = at;
            std::vector<uint8_t> expected(0x3000), actual(0x3000);
            auto run = [&](Executor& executor, CPUContext& cpu, std::vector<uint8_t>& bytes) {
                memory.write_bytes(0x0, initial, 0);
                g_events.clear();
                auto slice = executor.run_slice(cpu, input.instruction_count + count);
                memory.read_bytes(0x0, bytes, 0);
                return slice;
            };
            auto reference = input;
            const auto ref = run(interpreter, reference, expected);
            const auto ref_events = g_events;
            faults += ref.terminal.has_value();
            ++runs;
            for (size_t k = 0; k < table.size(); ++k) {
                if (table[k].mixed != mixed) continue;
                auto cpu = input;
                const auto before = natives[k]->native_dispatch_count();
                const auto got = run(*natives[k], cpu, actual);
                const std::string what = std::string(table[k].name) + ": ";
                require(natives[k]->native_dispatch_count() - before == 1, what + "native block ran");
                require(got.category == ref.category && cpu.pc == reference.pc &&
                            cpu.instruction_count == reference.instruction_count &&
                            cpu.gpr == reference.gpr && cpu.fpr == reference.fpr &&
                            cpu.lr == reference.lr && cpu.ctr == reference.ctr && cpu.cr == reference.cr &&
                            cpu.xer == reference.xer && cpu.fpscr == reference.fpscr &&
                            cpu.gqr == reference.gqr && actual == expected,
                        what + "guest state and memory parity");
                require(g_events == ref_events, what + "watch callbacks: same calls, same order");
                if (ref.terminal) {
                    const auto& stop = *ref.terminal;
                    require(got.terminal && got.terminal->category == StopCategory::guest_fault &&
                                got.terminal->pc == stop.pc && got.terminal->fault_width == stop.fault_width &&
                                got.terminal->fault_address == stop.fault_address &&
                                got.terminal->fault_access == stop.fault_access &&
                                got.terminal->raw_instruction == stop.raw_instruction &&
                                got.terminal->instruction_count == stop.instruction_count,
                            what + "precise fault metadata");
                } else {
                    require(!got.terminal, what + "no fault where the interpreter has none");
                }
            }
        }
    };
    for (int i = 0; i < 1500; ++i) {
        if (i % 100 == 0) fill();
        const int kind = i % 6;
        if (kind == 0) {  // page end: lane 0 or lane 1 (or a later instruction) faults
            const uint32_t base = 0x2FC0 + random() % 0x48;
            check(base, base);
        } else if (kind == 1) {  // loads in range, stores near the end (or the other way round)
            check(0x1100 + random() % 0x1E00, 0x2FC0 + random() % 0x48);
        } else if (kind == 2) {  // read-only / write-only pages
            check(random() % 2 ? 0x4010 : 0x5010, 0x1100 + random() % 0x1E00);
        } else if (kind == 3) {
            check(0x1100 + random() % 0x1E00, random() % 2 ? 0x4010 : 0x5010);
        } else if (kind == 4) {  // across the 0x1000 / 0x2000 page seams (valid, unaligned)
            const uint32_t base = (random() % 2 ? 0x1FE0 : 0x0FF0 + 0x1000) + random() % 0x30;
            check(base, base - (random() % 13));
        } else {  // anywhere, often r1 == r2 (store -> load alias)
            const uint32_t base = 0x1010 + random() % 0x1FC0;
            check(base, random() % 2 ? base : 0x1010 + random() % 0x1FC0);
        }
    }
    require(faults > runs / 8 && faults < runs, "the input mix both faults and completes");
    if (watch) set_guest_access_watch(nullptr, nullptr);
}

// Direct: the GQR0 fast arm against the helper on one access each, over many bit patterns.
void direct() {
    GuestMemory memory(GmemMode::fast);
    memory.map(0x1000, 0x2000, {true, true, false});
    std::vector<uint8_t> zero(0x2000);
    memory.write_bytes(0x1000, zero, 0);
    std::mt19937 random(0x5097);
    size_t fast = 0;
    for (int i = 0; i < 200000; ++i) {
        CPUContext a{};
        a.gqr[0] = i % 4 ? 0 : kGqr0[random() % std::size(kGqr0)];
        for (auto& lane : a.fpr[3])
            lane = random() % 2 ? kDoubles[random() % std::size(kDoubles)] : (uint64_t{random()} << 32 | random());
        const uint32_t address = 0x1000 + random() % 0x1FF8;
        const uint32_t word0 = random() % 2 ? kFloats[random() % std::size(kFloats)] : random();
        const uint32_t word1 = random() % 2 ? kFloats[random() % std::size(kFloats)] : random();
        memory.write32(address, word0, 0);
        memory.write32(address + 4, word1, 0);
        auto b = a;
        const bool w = random() % 2;
        // load
        ppc::psq_l(a, memory, 3, 0, w, 0, static_cast<int32_t>(address));
        const bool hit = w ? ppc::psq_l_gqr0<true>(b, memory, 3, address, 0)
                           : ppc::psq_l_gqr0<false>(b, memory, 3, address, 0);
        if (hit) {
            ++fast;
            require(a.fpr[3] == b.fpr[3], "load lanes bit-equal");
        }
        // store
        CPUContext c{};
        c.gqr[0] = a.gqr[0];
        c.fpr[4] = {kDoubles[random() % std::size(kDoubles)], uint64_t{random()} << 32 | random()};
        ppc::psq_st(c, memory, 4, 0, w, 0, static_cast<int32_t>(address));
        const uint64_t want = memory.read64(address, 0);
        memory.write64(address, 0, 0);
        const bool stored = w ? ppc::psq_st_gqr0<true>(c, memory, 4, address, 0)
                              : ppc::psq_st_gqr0<false>(c, memory, 4, address, 0);
        if (!w) {
            if (stored) require(memory.read64(address, 0) == want, "store lanes bit-equal");
        } else if (stored) {
            require(memory.read32(address, 0) == static_cast<uint32_t>(want >> 32) &&
                        memory.read32(address + 4, 0) == 0,
                    "W store writes lane 0 only");
        }
        require(hit == stored || ppc::psq_type(a.gqr[0], true) >= 4 || ppc::psq_type(a.gqr[0], false) >= 4,
                "both directions take the fast arm on a float GQR0");
        require(hit == (ppc::psq_type(a.gqr[0], true) < 4), "fast arm exactly when GQR0 loads floats");
    }
    require(fast > 100000, "the fast arm is the common case on fast pages");
    // Unmapped / not-fast pages and integer types never take it, and leave everything untouched.
    CPUContext d{};
    d.fpr[1] = {1, 2};
    const auto keep = d;
    require(!ppc::psq_l_gqr0<false>(d, memory, 1, 0x2FFC, 0) && !ppc::psq_l_gqr0<false>(d, memory, 1, 0x3000, 0) &&
                !ppc::psq_st_gqr0<false>(d, memory, 1, 0x2FFC, 0) && d.fpr == keep.fpr,
            "a miss touches nothing");
    d.gqr[0] = 0x00040004u;
    require(!ppc::psq_l_gqr0<true>(d, memory, 1, 0x1100, 0) && !ppc::psq_st_gqr0<true>(d, memory, 1, 0x1100, 0),
            "integer GQR0 types take the helper");
}
}  // namespace

int main() {
    setenv("NWIIU_HOST_THREADS", "0", 1);
    direct();
    compare(GmemMode::fast, false, 0x9501);
    compare(GmemMode::arena, false, 0x9502);
    compare(GmemMode::legacy, false, 0x9503);
    compare(GmemMode::fast, true, 0x9504);
    std::printf("psq_gqr0_test: ok\n");
}
