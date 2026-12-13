#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/machine.h"

#include <stdexcept>
#include <string_view>
#include "test_support.h"

#include <array>
#include <vector>

int main(int argc, char** argv) {
    using namespace nwii::runtime;
    constexpr uint32_t query = 0xC0004F90, result = 0x10001000;
    constexpr uint32_t resume = 0x02000100;
    constexpr std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
    ExecutionImage image;
    image.memory.map(resume, branch.size(), {true, false, true}, branch);
    image.memory.map(result, 16, {true, true, false});
    image.imports.emplace(query, ImportTarget{"gx2", "GX2QueryGetOcclusionResult"});
    constexpr uint32_t flush = query + 4, finish = query + 8;
    image.imports.emplace(flush, ImportTarget{"gx2", "GX2Flush"});
    image.imports.emplace(finish, ImportTarget{"gx2", "GX2DrawDone"});
    if (argc == 2 && std::string_view(argv[1]) == "--host-failure") {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        Machine machine(image);
        machine.main_context().pc = finish;
        machine.cafe_runtime().gx2().attach_event_callback(
            nullptr, [](void*, Gx2Event, const Gx2State&) {
                throw std::runtime_error("synthetic device failure");
            });
        const auto stop = machine.run(32, 8);
        test::require(stop.category == StopCategory::input_error &&
                          stop.reason.find("synthetic device failure") != std::string::npos,
                      "a failed renderer request returns to the host without hanging");
        return 0;
    }
    CafeRuntime runtime(image);
    Executor executor(image);
    runtime.register_imports(executor);
    std::vector<Gx2Event> events;
    runtime.gx2().attach_event_callback(&events, [](void* context, Gx2Event event,
                                                    const Gx2State&) {
        static_cast<std::vector<Gx2Event>*>(context)->push_back(event);
    });
    for (bool async : {false, true}) {
        if (async) runtime.gx2().set_async_render([](int) {}, [] {});
        events.clear();
        for (uint32_t pc : {flush, finish}) {
            CPUContext cpu;
            cpu.pc = pc;
            cpu.lr = resume;
            const auto stop = executor.run(cpu, 1);
            test::require(stop.category == StopCategory::instruction_budget &&
                              (pc != finish || cpu.gpr[3] == 1),
                          "flush and completion return through LR");
        }
        test::require(events == std::vector{Gx2Event::flush, Gx2Event::draw_done},
                      "flush precedes draw done on both submission paths");
    }
    runtime.gx2().attach_event_callback(nullptr, nullptr);
    for (const uint32_t output : {result, 0u}) {
        CPUContext cpu;
        cpu.pc = query;
        cpu.lr = resume;
        cpu.gpr[4] = output;
        cpu.gpr[5] = result + 8;
        image.memory.write64(result, 123, 0);
        image.memory.write64(result + 8, 456, 0);
        const auto stop = executor.run(cpu, 1);
        test::require(stop.category == StopCategory::instruction_budget &&
                          image.memory.read64(result + 8, 0) == 456 &&
                          image.memory.read64(result, 0) == (output ? 0 : 123),
                      "occlusion fallback must only write through a non-null r4");
    }
}
