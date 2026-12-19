#include "trace_kernels.h"

#include "nwiiu/recomp/trace_codegen.h"
#include "runtime/block_chain.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "runtime/native_edges.h"
#include "test_support.h"

#include <random>

using namespace nwii::runtime;
using namespace kernels;

extern "C" {
void plain0(CPUContext&, GuestMemory&);
void fast0(CPUContext&, GuestMemory&);
void train0(CPUContext&, GuestMemory&);
void plain256(CPUContext&, GuestMemory&);
void fast256(CPUContext&, GuestMemory&);
void train256(CPUContext&, GuestMemory&);
}

namespace {
void planner() {
    using namespace nwiiu::recomp;
    auto opt = options("fast");
    auto plan = trace::plan_for(a, opt);
    test::require(plan.steps.size() == 3 && plan.count == 10 &&
                  plan.live_in.count() == 3 && plan.live_in[3] &&
                  plan.live_in[trace::xer] && plan.live_in[trace::ctr],
                  "only r3, XER.SO, CTR are live at entry");
    test::require(!can_fuse_trace(c, opt), "memory remains in its ordinary block");
    test::require(can_fuse_trace(loop, opt), "bounded self loop");
    opt.hot_successors[a] = c;
    test::require(!can_fuse_trace(a, opt), "profile cannot invent a CFG edge");
    opt.hot_successors[a] = b;
    for (uint32_t word : {0x4e800020u, 0x48000001u, 0x7c6c42e6u, 0x90640000u,
                          0x80640000u, 0x7c000008u, 0x44000002u}) {
        opt.trace_blocks[b][0] = word;
        test::require(!can_fuse_trace(a, opt), "reject observable or invalid operation");
    }
    opt = options("fast");
    opt.chain_targets.erase(b);
    test::require(!can_fuse_trace(a, opt), "missing chain target");
    opt = options("fast");
    opt.import_targets.insert(b);
    test::require(!can_fuse_trace(a, opt), "import exclusion");
    opt = options("fast");
    opt.trace_blocks[b].assign(14, 0x60000000);
    opt.chain_targets[b].instruction_count = 14;
    test::require(!can_fuse_trace(a, opt), "instruction cap");
    opt = options("fast");
    auto make = [&] { return generate_native_block("fast0", a, blocks.at(a), {}, opt); };
    auto code = make();
    test::require(code.find("Bounded integer trace") != std::string::npos &&
                  code.find("native_edges") == std::string::npos,
                  "no training instrumentation in optimized build");
    opt.edge_sources.insert(a);
    code = make();
    test::require(code.find("Bounded integer trace") == std::string::npos &&
                  code.find("native_edges") != std::string::npos,
                  "collect only on the ordinary path");
}

struct Result {
    CPUContext cpu;
    bool fault{};
    uint32_t address{}, pc{};
};
void compare(const Result& r, const Result& s) {
    const auto& x = r.cpu;
    const auto& y = s.cpu;
    test::require(x.gpr == y.gpr && x.cr == y.cr && x.ctr == y.ctr &&
                  x.xer == y.xer && x.lr == y.lr && x.fpscr == y.fpscr &&
                  x.fpr == y.fpr && x.gqr == y.gqr && x.pc == y.pc &&
                  x.instruction_count == y.instruction_count && x.running == y.running &&
                  x.native_instruction_endpoint == y.native_instruction_endpoint &&
                  x.reservation_address == y.reservation_address &&
                  x.reservation_value == y.reservation_value &&
                  x.reservation_valid == y.reservation_valid &&
                  r.fault == s.fault && r.address == s.address && r.pc == s.pc,
                  "interpreter, original and trace states agree");
}

void parity() {
    ExecutionImage image;
    auto& memory = image.memory;
    memory.map(a, 4096, {true,true,true});
    for (const auto& [pc, words] : blocks)
        for (size_t i = 0; i < words.size(); ++i)
            memory.write32(pc + 4*i, words[i], 0);
    Executor executor(image);
    set_block_chain(true);
    std::mt19937 random(319);
    for (unsigned sample = 0; sample < 256; ++sample) {
        CPUContext initial;
        for (auto& reg : initial.gpr) reg = random();
        for (auto& cr : initial.cr) cr = random() & 15;
        initial.xer = random();
        initial.lr = random();
        initial.pc = sample % 2 ? a : loop;
        initial.gpr[9] = sample % 4 == 1 ? a : 0x40000000;
        initial.ctr = sample % 11;
        initial.instruction_count = 1000;
        initial.native_executor = &executor;
        initial.reservation_valid = true;
        initial.reservation_address = a;
        for (unsigned budget = 1; budget <= 24; ++budget) {
            initial.native_instruction_endpoint = 1000 + budget;
            auto run = [&](NativeThunk start) {
                Result r{initial};
                auto& cpu = r.cpu;
                try {
                    if (start && budget >= blocks.at(cpu.pc).size())
                        start(cpu, memory);
                    while (cpu.instruction_count < cpu.native_instruction_endpoint) {
                        // A side exit at the first address past a kernel is terminal.
                        auto it = blocks.upper_bound(cpu.pc);
                        if (it == blocks.begin()) break;
                        --it;
                        if (cpu.pc >= it->first + it->second.size() * 4) break;
                        executor.step(cpu);
                    }
                } catch (const GuestFault& fault) {
                    r.fault = true;
                    r.address = fault.address;
                    r.pc = fault.pc;
                }
                return r;
            };
            const auto reference = run(nullptr);
            compare(reference, run(initial.pc == a ? plain0 : plain256));
            compare(reference, run(initial.pc == a ? fast0 : fast256));
        }
    }
#if NWII_CAN_CHAIN
    CPUContext initial;
    initial.pc = a;
    initial.gpr[3] = 1;
    initial.gpr[9] = a;
    initial.native_executor = &executor;
    initial.native_instruction_endpoint = 12;
    initial.ctr = 2;
    for (uint32_t patch : {b + 4, c + 8, d + 4}) {
        auto cpu = initial;
        set_patched_addresses(&patch, 1);
        fast0(cpu, memory);
        test::require(cpu.pc == (patch < c ? b : patch < d ? c : d) &&
                      cpu.instruction_count == (patch < c ? 3u : patch < d ? 6u : 10u),
                      "patch inside successor returns before that block");
        set_patched_addresses(nullptr, 0);
    }
    auto cpu = initial;
    fast0(cpu, memory);
    test::require(cpu.pc == d + 8 && cpu.instruction_count == 12, "patch removed");
    cpu = initial;
    cpu.native_executor = nullptr;
    fast0(cpu, memory);
    test::require(cpu.pc == b && cpu.instruction_count == 3, "external host fallback");
    set_block_chain(false);
    cpu = initial;
    fast0(cpu, memory);
    test::require(cpu.pc == b && cpu.instruction_count == 3, "disabled gate fallback");
    set_block_chain(true);
    test::TempDir temporary;
    const auto path = temporary.path() / "edges";
    ::setenv("NWIIU_NATIVE_EDGES", path.c_str(), 1);
    cpu = initial;
    train0(cpu, memory);
    cpu = initial;
    cpu.pc = loop;
    cpu.ctr = 3;
    train256(cpu, memory);
    uint64_t total = 0, back = 0;
    for (const auto& edge : edges::detail::profile.threads[0].entries) {
        total += edge.hits.load();
        if (edge.from == loop && edge.to == loop) back += edge.hits.load();
    }
    test::require(total == 7 && back == 2, "one edge per block, including native tails");
    edges::flush();
    ::unsetenv("NWIIU_NATIVE_EDGES");
#endif
    set_block_chain(false);
}
} // namespace

int main() {
    planner();
    parity();
}
