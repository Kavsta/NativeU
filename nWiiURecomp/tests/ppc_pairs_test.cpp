#include "nwiiu/recomp/copy_codegen.h"
#include "runtime/counted_copy.h"
#include "nwiiu/recomp/leaf_chaining.h"
#include "nwiiu/recomp/region_codegen.h"
#include "runtime/ppc_region.h"
#include "nwiiu/recomp/native_generator.h"
#include "runtime/ppc_pairs.h"
#include "runtime/ppc_pair_span.h"
#include "runtime/batch_accounting.h"
#include "test_support.h"

#include <random>
#include <tuple>

namespace {
using namespace nwii::runtime;
using test::require;

void counted_copies() {
    using nwiiu::recomp::counted_copy_edge;
    const std::array<uint32_t, 3> code{0x8d5e0001, 0x9d430001, 0x4200fff8};
    require(counted_copy_edge(code).find("10, 30, 3") != std::string::npos,
            "forward update pair with counted back edge");
    for (const auto& [index, word] : std::array<std::pair<int,uint32_t>, 9>{{
        {0, 0x8d400001}, {0, 0x8d4a0001}, {0, 0x8d5e0002}, {1, 0x9d630001},
        {1, 0x9d4a0001}, {1, 0x9d5e0001}, {2, 0x4200fffc}, {2, 0x4200fff9},
        {2, 0x4182fff8}}}) {
        auto other = code;
        other[index] = word;
        require(counted_copy_edge(other).empty(), "unsafe copy pattern");
    }

    GuestMemory mem(GmemMode::fast);
    mem.map(0x1000, 0x3000, {true, true, false});
    mem.map(0x4000, 0x1000, {true, false, false});
    const auto initial = [](uint32_t src, uint32_t dst, unsigned count, uint64_t budget) {
        CPUContext c{};
        c.gpr[30] = src - 1;
        c.gpr[3] = dst - 1;
        c.ctr = count;
        c.pc = 0x8000;
        c.instruction_count = 17;
        c.native_instruction_endpoint = 17 + budget;
        return c;
    };
    for (unsigned i = 0; i < 4096; ++i) mem.write8(0x1800 + i, uint8_t(i * 37), 0);
    for (unsigned budget : {48u, 50u, 203u, 3072u, 6144u}) {
        auto c = initial(0x1ff0, 0x3000, 1024, budget);
        const auto n = std::min(budget / 3, 1024u);
        mem.write8(0x3000 + n, 0xac, 0);
        require(counted_copy(c, mem, 10, 30, 3), "copy accepted");
        require(c.instruction_count == 17 + 3*n && c.ctr == 1024 - n &&
                c.pc == (c.ctr ? 0x8000 : 0x800c) &&
                c.gpr[3] == 0x2fff + n && c.gpr[30] == 0x1fef + n &&
                c.gpr[10] == mem.read8(c.gpr[30], 0), "counted loop state");
        for (unsigned i = 0; i < n; ++i)
            require(mem.read8(0x3000 + i, 0) == mem.read8(0x1ff0 + i, 0), "copied byte");
        require(mem.read8(0x3000 + n, 0) == 0xac, "slice budget respected");
    }
    for (auto c : {initial(0x1800, 0x1801, 256, 768), initial(0x1fff, 0x3fff, 64, 192),
                   initial(0x4fff, 0x3000, 64, 192), initial(0x1800, 0x3000, 0, 192),
                   initial(0xfffffff0, 0x3000, 64, 192), initial(0x1800, 0x3000, 64, 47)}) {
        const auto before = c;
        auto address = c.gpr[3] + 1;
        const auto value = mem.read8(address, 0);
        require(!counted_copy(c, mem, 10, 30, 3) && before.gpr == c.gpr &&
                before.ctr == c.ctr && before.pc == c.pc &&
                before.instruction_count == c.instruction_count && mem.read8(address, 0) == value,
                "overlap, empty, wrap, fault and short slices stay scalar");
    }
}

void leaf_chains() {
    using namespace nwiiu::recomp;
    struct Block { uint32_t start, end, instruction_count; };
    struct Memory {
        uint32_t last;
        uint32_t fetch32(uint32_t address) const {
            require(address == 0x1014, "check the last instruction");
            return last;
        }
    };
    const Block block{0x1010, 0x1018, 2};
    require(ends_in_blr(Memory{0x4e800020}, block), "unconditional return");
    require(!ends_in_blr(Memory{0x4e800021}, block), "linked indirect branch");
    require(!ends_in_blr(Memory{0x4d820020}, block), "conditional return");
    require(!ends_in_blr(Memory{0x4e800020}, Block{}), "empty block");
    const std::set<uint32_t> leaves{0x1010};
    const std::set<uint32_t> eligible{0x1010, 0x1004};
    const uint32_t call[]{0x48000011}, jump[]{0x48000010};
    require(leaf_resume(0x1000, call, 0x1010, leaves, eligible) == 0x1004,
            "linked direct call may resume at its fallthrough");
    require(!leaf_resume(0x1000, jump, 0x1010, leaves, eligible), "plain jump");
    require(!leaf_resume(0x1000, call, 0x1010, leaves, leaves), "unavailable return");
    require(!leaf_resume(0x1000, call, 0x1010, {}, eligible), "unknown callee");
    require(!leaf_resume(0x1000, call, 0x1004, eligible, eligible), "redirected call");
    require(!leaf_resume(0xfffffffc, call, 0xc, {0xc}, std::set<uint32_t>{0}),
            "wrapped return");
}

template<class Context>
void loads(GmemMode mode) {
    GuestMemory mem(mode);
    mem.map(0x1000, 0x2000, {true, true, false});
    mem.map(0x3000, 0x1000, {true, true, false});
    mem.map(0x4000, 0x1000, {false, true, false});
    std::mt19937 rng(42);
    for (int i = 0; i < 4096; ++i) {
        mem.write32(0x1000, rng(), 0);
        mem.write32(0x1004, rng(), 0);
        Context ref{}, got{};
        ref.gpr[1] = got.gpr[1] = 0x1000;
        ppc::psq_l(ref, mem, 1, 1, false, 0, 0);
        ppc::paired::load_pair(got, mem, 1, 1, 0);
        require(ref.fpr == got.fpr && ref.pc == got.pc, "pair bits and lane order");
        ppc::ps_madd(ref, 1, 1, 1, 1);
        ppc::ps_madd(got, 1, 1, 1, 1);
        require(ref.fpr == got.fpr && ref.pc == got.pc, "pair followed by fused arithmetic");
    }
    for (uint32_t address : {0x1000u, 0x1013u, 0x1ffdu, 0x2ffcu, 0x3ffcu,
                             0x4000u, 0x5000u, 0xfffffffcu}) {
        if (address <= 0x3ffc) {
            mem.write32(address, 0x7f801234, 0);
            mem.write32(address + 4, 0x80000000, 0);
        }
        Context input{};
        input.gpr[1] = address + 8;
        input.pc = 0x2000000;
        input.fpr[2] = {17, 23};
        auto compare = [&] {
            auto run = [&](bool paired) {
                auto cpu = input;
                try {
                    if (paired) ppc::paired::load_pair(cpu, mem, 2, 1, -8);
                    else ppc::psq_l(cpu, mem, 2, 1, false, 0, -8);
                } catch (const GuestFault& f) {
                    return std::tuple(cpu.pc, cpu.fpr, true, f.address, f.width, f.pc, f.access);
                }
                return std::tuple(cpu.pc, cpu.fpr, false, 0u, 0u, 0u, MemoryAccess::read);
            };
            require(run(false) == run(true), "paired read or fault diverged");
        };
        compare();
        if constexpr (requires { input.gqr[0]; }) {
            input.gqr[0] = (4u << 16) | (1u << 24);
            compare();
        }
    }
}

void regions() {
    using namespace nwiiu::recomp;
    const std::vector<uint32_t> code{0xe0438ff8, 0xe0630000, 0xe0830008, 0xf0430010};
    auto ranges = native_regions(code);
    require(ranges.size() == 1 && ranges[0].used == 1 &&
                ranges[0].spans[0].lo == -8 && ranges[0].spans[0].hi == 24 &&
                ranges[0].spans[0].read && ranges[0].spans[0].write,
            "combine non-updating float accesses by base and width");
    setenv("NWIIU_NATIVE_REGIONS", "0", 1);
    require(generate_native_block("vectors", 0x2000000, code, {}).find("region::") ==
                std::string::npos, "disabled generator leaves scalar code alone");
    setenv("NWIIU_NATIVE_REGIONS", "1", 1);
    const auto body = generate_native_block("vectors", 0x2000000, code, {});
    require(body.find("region::transfer<56, 1>") != std::string::npos &&
                body.find("ppc::psq_st(") != std::string::npos,
            "emit fast single and scalar fallback");
    for (const auto op : {0x38630004u, 0xe0631000u, 0xe4630000u, 0x48000004u}) {
        auto split = code;
        split[1] = op;
        require(native_regions(split).empty(), "stop at base updates, GQR changes or branches");
    }
    GuestMemory mem(GmemMode::fast);
    mem.map(0x1000, 0x1000, {true, true, false});
    mem.map(0x2000, 0x1000, {true, false, false});
    mem.map(0x3000, 0x1000, {false, true, false});
    mem.write64(0x1000, 0x7f81234580000000ull, 0);
    mem.write64(0x3000, 0, 0);
    require(!mem.region_span<true, true>(0x1ffc, 8) &&
                !mem.region_span<true, true>(0x2000, 8) &&
                !mem.region_span<true, false>(0x3000, 8) &&
                !mem.region_span<true, false>(0xfffffffc, 8) &&
                !mem.region_span<true, false>(0x4000, 8), "reject mixed or inaccessible pages");
    auto* span = mem.region_span<true, true>(0x1000, 128);
    require(span != nullptr, "fast full page is available");
    CPUContext cpu{}, ref{};
    cpu.gpr[1] = ref.gpr[1] = 0x1000;
    std::mt19937_64 rng(61);
    for (int n = 0; n < 4096; ++n) {
        const uint64_t bits = n == 0 ? 0x7f81234580000000ull :
                              n == 1 ? 0x0000000180000001ull : rng();
        mem.write64(0x1001, bits, 0);
        ppc::region::transfer<56, false>(cpu, 2, span + 1);
        ppc::psq_l(ref, mem, 2, 1, false, 0, 1);
        ppc::region::transfer<56, true>(cpu, 3, span + 1);
        ppc::psq_l(ref, mem, 3, 1, true, 0, 1);
        cpu.fpr[4] = ref.fpr[4] = {rng(), rng()};
        ppc::region::transfer<60, false>(cpu, 4, span + 9);
        ppc::psq_st(ref, mem, 4, 1, false, 0, 17);
        ppc::region::transfer<50, false>(cpu, 3, span + 9);
        ppc::lfd(ref, mem, 3, 1, 17);
        ppc::region::transfer<54, false>(cpu, 4, span + 25);
        ppc::stfd(ref, mem, 4, 1, 33);
        require(cpu.fpr == ref.fpr && cpu.pc == ref.pc &&
                    mem.read64(0x1009, 0) == mem.read64(0x1011, 0) &&
                    mem.read64(0x1019, 0) == mem.read64(0x1021, 0),
                "region preserves bits, alias order and guest PC");
    }
}

void pair_spans() {
    using nwiiu::recomp::generate_native_block;
    const std::vector<uint32_t> code{0xe0430000, 0xf0430008, 0xe0830008, 0xf0830010};
    const auto emit = [](const auto& words) {
        return generate_native_block("pairs", 0x2000000, words, {});
    };
    setenv("NWIIU_NATIVE_REGIONS", "0", 1);
    setenv("NWIIU_PAIR_SPANS", "0", 1);
    require(emit(code).find("pair_span") == std::string::npos, "opt-in only");
    setenv("NWIIU_PAIR_SPANS", "1", 1);
    const auto body = emit(code);
    require(body.find("pair_span<56>") != std::string::npos &&
            body.find("pair_span<60>") != std::string::npos, "load and store");
    for (uint32_t other : {0xe0438000u, 0xf0431000u, 0xe4430000u, 0xf4430008u}) {
        auto sparse = code;
        sparse[0] = other;
        require(emit(sparse).find("pair_span") == std::string::npos,
                "single, quantized or updating op excluded");
    }
    setenv("NWIIU_NATIVE_REGIONS", "1", 1);
    require(emit(code).find("pair_span") == std::string::npos,
            "existing region and its scalar fallback stay unchanged");

    for (auto mode : {GmemMode::fast, GmemMode::arena, GmemMode::legacy}) {
        GuestMemory mem(mode);
        mem.map(0x1000, 0x2000, {true, true, false});
        mem.map(0x3000, 0x1000, {true, false, false});
        mem.map(0x4000, 0x1000, {false, true, false});
        mem.write64(0x1101, 0, 0);  // A never-written page is not resident yet.
        require((mem.region_span<true, true>(0x1101, 8) != nullptr) ==
                (mode == GmemMode::fast), "exercise fast path and fallback");
        std::mt19937_64 rng(701);
        for (int i = 0; i < 1024; ++i) {
            const uint64_t bits = i == 0 ? 0x7f81234580000000ull :
                                  i == 1 ? 0x00000001ff800000ull : rng();
            const auto a = i % 2 ? 0x1ffdu : 0x1101u;
            mem.write64(a, bits, 0);
            CPUContext ref{}, got{};
            ref.gpr[3] = got.gpr[3] = a + 8;
            ref.pc = got.pc = 0x8000;
            ppc::psq_l(ref, mem, 2, 3, false, 0, -8);
            ppc::pair_span<56>(got, mem, 2, 3, -8);
            require(ref.fpr == got.fpr && ref.pc == got.pc, "load bits and lane order");
            ref.fpr[4] = got.fpr[4] = {rng(), rng()};
            ppc::psq_st(ref, mem, 4, 3, false, 0, -8);
            const auto stored = mem.read64(a, 0);
            mem.write64(a, bits, 0);
            ppc::pair_span<60>(got, mem, 4, 3, -8);
            require(stored == mem.read64(a, 0), "store bits");
            ref.gqr[0] = got.gqr[0] = i % 3 ? 0x0207ff04u : 0u;
            ppc::psq_l(ref, mem, 5, 3, false, 0, -8);
            ppc::pair_span<56>(got, mem, 5, 3, -8);
            require(ref.fpr == got.fpr && ref.pc == got.pc, "aliased reload after GQR change");
        }

        for (auto addr : {0x1101u, 0x1ffdu, 0x2ffcu, 0x3000u, 0x3ffcu,
                          0x4000u, 0x5000u, 0xfffffffcu}) {
            for (auto q : {0u, 0x0207ff04u}) for (bool store : {false, true}) {
                auto run = [&](bool fast) {
                    mem.write64(0x1101, 17, 0);
                    mem.write64(0x1ffd, 23, 0);
                    mem.write64(0x2ff8, 29, 0);
                    CPUContext c{};
                    c.gpr[3] = addr;
                    c.gqr[0] = q;
                    c.pc = 0x8008;
                    c.instruction_count = 19;
                    c.fpr[2] = {0x4010000000000000ull, 0x7ff0000000000001ull};
                    auto state = [&](bool fault, uint32_t a, uint32_t w,
                                     uint32_t pc, MemoryAccess access) {
                        return std::tuple(c.pc, c.instruction_count, c.gpr, c.fpr,
                                          fault, a, w, pc, access, mem.read64(0x1101, 0),
                                          mem.read64(0x1ffd, 0), mem.read64(0x2ff8, 0));
                    };
                    try {
                        if (store) {
                            if (fast) ppc::pair_span<60>(c, mem, 2, 3, 0);
                            else ppc::psq_st(c, mem, 2, 3, false, 0, 0);
                        } else {
                            if (fast) ppc::pair_span<56>(c, mem, 2, 3, 0);
                            else ppc::psq_l(c, mem, 2, 3, false, 0, 0);
                        }
                        c.instruction_count += 3;
                    } catch (const GuestFault& f) {
                        batch_fault(c, 0x8000);
                        return state(true, f.address, f.width, f.pc, f.access);
                    }
                    return state(false, 0, 0, 0, MemoryAccess::read);
                };
                const auto reference = run(false);
                require(reference == run(true), "fault, PC, count and partial-store parity");
                if (!q && store && addr == 0x2ffc) {
                    require(std::get<4>(reference) && std::get<0>(reference) == 0x8008 &&
                            std::get<1>(reference) == 22 && mem.read64(0x2ff8, 0) == 29,
                            "read-only second page must fault before writing either lane");
                }
            }
        }
    }
}

void generation() {
    std::vector<uint32_t> words{0xe1810024, 0xe1818024, 0xe1812024};
    constexpr auto madd = (4u << 26) | (11 << 21) | (12 << 16) | (14 << 11) | (13 << 6) | (29 << 1);
    auto emit = [&] { return nwiiu::recomp::generate_native_block("demo", 0x02000000, words, {}); };
    words.insert(words.end(), 15, madd);
    require(emit().find("paired::") == std::string::npos, "sparse block");
    words.push_back(madd);
    const auto out = emit();
    require(out.find("runtime/ppc_pairs.h") != std::string::npos &&
            out.find("ppc::ps_madd") != std::string::npos, "dense block");
    require(out.find("paired::load_pair") != std::string::npos &&
            out.find("paired::load_pair") == out.rfind("paired::load_pair"), "eligible loads only");
    words.erase(words.begin());
    require(emit().find("runtime/ppc_pairs.h") == std::string::npos, "no eligible load");
}
}

int main() {
    for (auto mode : {GmemMode::fast, GmemMode::legacy, GmemMode::arena})
        loads<CPUContext>(mode);
    setenv("NWIIU_COPY_LOOPS", "1", 1);
    setenv("NWIIU_HOST_THREADS", "0", 1);
    counted_copies();
    leaf_chains();
    generation();
    regions();
    pair_spans();
}
