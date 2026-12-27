// buildsplit: runtime/shard_abi.h, the registration surface of generated shards.
// (1) the header alone does not define Executor (a shard must not depend on runtime/executor.h);
// (2) registering through ShardRegistrar is the same as calling the Executor members: same dispatch, same counters,
//     same errors, plain and pinned overloads, with and without NWIIU_PINNED_ENTRY.
#undef NDEBUG
#include "runtime/shard_abi.h"

#include <type_traits>

namespace shard_abi_probe {
template<class T, class = void> struct is_complete : std::false_type {};
template<class T> struct is_complete<T, std::void_t<decltype(sizeof(T))>> : std::true_type {};
// evaluated here, before runtime/executor.h is included below
static_assert(!is_complete<nwii::runtime::Executor>::value,
              "runtime/shard_abi.h must not pull in the Executor class");
}

#include "runtime/executor.h"
#include "test_support.h"

#include <cstdint>
#include <cstdlib>
#include <stdexcept>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GuestMemory;
using nwii::runtime::ShardRegistrar;
using nwii::runtime::StopCategory;

constexpr uint32_t kBlock = 0x12340000;

uint32_t thunk_calls, block_calls, pinned_calls;
void thunk(CPUContext& cpu, GuestMemory&) {
    ++thunk_calls;
    nwii::runtime::ppc::trace_instruction(cpu, 0x60000000);
    cpu.gpr[4] = 0xDEADBEEF;
    cpu.running = false;
}
void block(CPUContext& cpu, GuestMemory&) {
    ++block_calls;
    nwii::runtime::ppc::trace_instruction(cpu, 0x60000000);
    cpu.gpr[4] = 0xB10CB10C;
    cpu.running = false;
}
void pinned_body() { ++pinned_calls; }

struct Outcome {
    StopCategory category{};
    uint32_t gpr4{};
    uint64_t instructions{};
    uint64_t dispatches{};
    uint64_t fallbacks{};
    uint32_t thunks{}, blocks{}, pinned{};
    bool pinned_entry{};
    bool operator==(const Outcome&) const = default;
};

template<class Register>
Outcome run_with(int chain, Register&& reg) {
    thunk_calls = block_calls = pinned_calls = 0;
    ExecutionImage image;
    CPUContext cpu;
    cpu.pc = kBlock;
    Executor executor(image);
    executor.set_native_chain(chain);
    reg(executor);
    const auto stop = executor.run(cpu, 10);
    return {stop.category, cpu.gpr[4], stop.instruction_count, executor.native_dispatch_count(),
            executor.native_fallback_count(), thunk_calls, block_calls, pinned_calls, executor.pinned_entry()};
}

void test_plain_overloads_match_the_members() {
    for (int chain : {0, 2}) {
        const auto direct3 = run_with(chain, [](Executor& e) { e.register_native(kBlock, 1, thunk); });
        const auto shard3 = run_with(chain, [](Executor& e) {
            const ShardRegistrar executor{e};
            executor.register_native(kBlock, 1, &thunk);
        });
        test::require(direct3 == shard3, "thunk-only registration matches the member");
        test::require(shard3.category == StopCategory::guest_exit && shard3.gpr4 == 0xDEADBEEF &&
                          shard3.dispatches == 1, "thunk-only registration dispatches the thunk");

        const auto direct4 = run_with(chain, [](Executor& e) { e.register_native(kBlock, 1, thunk, block); });
        const auto shard4 = run_with(chain, [](Executor& e) {
            const ShardRegistrar executor{e};
            executor.register_native(kBlock, 1, &thunk, &block);
        });
        test::require(direct4 == shard4, "thunk + block registration matches the member");
        test::require(shard4.thunks + shard4.blocks == 1, "exactly one entry ran");
    }
}

void test_pinned_overload_matches_the_member() {
    // NWIIU_PINNED_ENTRY unset: the pinned body is ignored, the block is registered (same as the member).
    unsetenv("NWIIU_PINNED_ENTRY");
    for (int chain : {0, 2}) {
        const auto direct = run_with(chain, [](Executor& e) {
            e.register_native(kBlock, 1, thunk, block, &pinned_body);
        });
        const auto shard = run_with(chain, [](Executor& e) {
            const ShardRegistrar executor{e};
            executor.register_native(kBlock, 1, &thunk, &block, &pinned_body);
        });
        test::require(direct == shard, "pinned registration matches the member (word off)");
        test::require(!shard.pinned_entry && shard.pinned == 0, "word off: the pinned body is not entered");
    }
    // Word on: both paths record a pinned module and refuse a plain block afterwards with the same error.
    setenv("NWIIU_PINNED_ENTRY", "1", 1);
    auto refuses_plain = [](bool through_shard) {
        ExecutionImage image;
        Executor executor(image);
        test::require(executor.pinned_entry(), "NWIIU_PINNED_ENTRY=1 read at construction");
        if (through_shard) {
            const ShardRegistrar registrar{executor};
            registrar.register_native(kBlock, 1, &thunk, &block, &pinned_body);
            try { registrar.register_native(kBlock + 4, 1, &thunk, &block); } catch (const std::logic_error&) { return true; }
        } else {
            executor.register_native(kBlock, 1, thunk, block, &pinned_body);
            try { executor.register_native(kBlock + 4, 1, thunk, block); } catch (const std::logic_error&) { return true; }
        }
        return false;
    };
    test::require(refuses_plain(false) && refuses_plain(true),
                  "word on: pinned registration through the shard ABI sets the same module state");
    unsetenv("NWIIU_PINNED_ENTRY");
}

void test_errors_propagate() {
    ExecutionImage image;
    Executor executor(image);
    const ShardRegistrar registrar{executor};
    bool thrown = false;
    try { registrar.register_native(kBlock, 0, &thunk); } catch (const std::invalid_argument&) { thrown = true; }
    test::require(thrown, "a zero instruction count is refused through the shard ABI too");
}

// The hook test a generated dispatcher makes (shard_is_patched) answers exactly as Executor::is_patched.
void test_hook_test_matches_the_member() {
    ExecutionImage image;
    Executor executor(image);
    test::require(!nwii::runtime::shard_is_patched(executor, kBlock + 4) && !executor.is_patched(kBlock + 4),
                  "no patch: both say no");
    executor.register_patch(kBlock + 4, &thunk);
    test::require(executor.is_patched(kBlock + 4) && nwii::runtime::shard_is_patched(executor, kBlock + 4),
                  "patched address: both say yes");
    test::require(!nwii::runtime::shard_is_patched(executor, kBlock + 8) && !executor.is_patched(kBlock + 8),
                  "neighbour address: both say no");
}
} // namespace

int main() {
    test_plain_overloads_match_the_members();
    test_pinned_overload_matches_the_member();
    test_errors_propagate();
    test_hook_test_matches_the_member();
    return 0;
}
