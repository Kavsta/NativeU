#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <string>

using namespace nwii::runtime;

int main() {
    constexpr uint32_t data = 0x10000000;
    constexpr uint32_t errors = data + 0x40;
    constexpr uint32_t work = data + 0x100;
    constexpr uint32_t base = 0xc0010000;
    constexpr uint32_t resume = 0x02000000;
    ExecutionImage image;
    image.memory.map(data, 0x2000, {true, true, false});
    const uint8_t blr[] = {0x4e, 0x80, 0x00, 0x20};
    image.memory.map(resume, 4, {true, false, true}, blr);
    enum Api { query, init, open_device, submit, close_device, exit_device, get_state, set_state };
    constexpr std::array names{"CAMGetMemReq", "CAMInit", "CAMOpen",
                               "CAMSubmitTargetSurface", "CAMClose", "CAMExit",
                               "CAMGetState", "CAMSetState"};
    for (uint32_t i = 0; i < names.size(); ++i)
        image.imports.emplace(base + i * 4, ImportTarget{"camera", names[i]});
    CafeRuntime runtime(image);
    Executor executor(image);
    runtime.register_imports(executor);
    auto call = [&](Api api, uint32_t a, uint32_t b = 0, uint32_t c = 0) {
        CPUContext cpu;
        cpu.pc = base + api * 4;
        cpu.lr = resume;
        cpu.gpr[3] = a;
        cpu.gpr[4] = b;
        cpu.gpr[5] = c;
        const auto stop = executor.run(cpu, 1);
        test::require(stop.category == StopCategory::instruction_budget &&
                          cpu.pc == resume, names[api]);
        return static_cast<int32_t>(cpu.gpr[3]);
    };
    auto& memory = image.memory;
    memory.write32(data + 4, 480, 0);
    memory.write32(data + 8, 640, 0);
    const auto bytes = call(query, data);
    test::require(bytes > 0 && bytes <= 0x1f00 && call(query, 0) < 0,
                  "camera query reports usable work size");
    memory.write32(data + 12, bytes, 0);
    memory.write32(data + 16, work, 0);
    memory.write32(data + 20, resume, 0);
    memory.write32(data + 32, 2, 0);
    const auto error = [&] { return static_cast<int32_t>(memory.read32(errors, 0)); };
    test::require(call(open_device, 0) == -8, "offline camera starts uninitialized");
    test::require(call(init, 1, data, errors) == -1 && error() == -1,
                  "only one camera instance is valid");
    memory.write32(data + 12, bytes - 1, 0);
    test::require(call(init, 0, data, errors) == -1 && error() == -5,
                  "insufficient work memory");
    memory.write32(data + 12, bytes, 0);
    memory.write32(data + 16, 0x1ffffff0, 0);
    test::require(call(init, 0, data, errors) == -1 && error() == -15,
                  "work buffer cannot straddle a segment");
    memory.write32(data + 16, work, 0);
    const auto driver = call(init, 0, data, errors);
    test::require(driver >= 0 && error() == 0 &&
                      call(init, 0, data, errors) == -1 && error() == -12,
                  "one reserved driver per runtime");
    memory.write32(work, 0x87654321, 0);
    test::require(call(open_device, driver + 1) == -2 &&
                      call(open_device, driver) == -9 &&
                      call(submit, driver, work) == -6 &&
                      call(close_device, driver) == -8 &&
                      memory.read32(work, 0) == 0x87654321,
                  "detached camera cannot stream or alter surfaces");
    const uint32_t state = data + 0x80;
    memory.write32(state, 0x5A5A5A5A, 0);
    test::require(call(get_state, driver, 1, state) == -9 && memory.read32(state, 0) == 0,
                  "CAMGetState: detached, the state reads 0");
    memory.write32(state, 0x5A5A5A5A, 0);
    test::require(call(set_state, driver, 1, state) == -9 && memory.read32(state, 0) == 0x5A5A5A5A,
                  "CAMSetState: detached, the input is not written");
    test::require(call(get_state, driver + 1, 1, state) == -2 &&
                      call(set_state, driver + 1, 1, state) == -2,
                  "state calls check the handle");
    test::require(call(get_state, driver, 1, 0) == -9, "a null output is not written");
    call(exit_device, driver);
    test::require(call(get_state, driver, 1, state) == -8 && call(set_state, driver, 1, state) == -8,
                  "state calls need an initialised driver");
    test::require(call(open_device, driver) == -8 && call(init, 0, data, errors) >= 0,
                  "exit releases the driver");
}
