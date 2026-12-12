#include "nwiiu/recomp/native_generator.h"
#include "runtime/ppc_pairs.h"
#include "test_support.h"

#include <random>
#include <tuple>

namespace {
using namespace nwii::runtime;
using test::require;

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
    generation();
}
