#pragma once

namespace nwii::runtime {
class CafeRuntime;
class ExecutionImage;
class Machine;

// Register the Mario Party task and task-queue imports used by coreinit.
void register_cafe_mp_tasks(CafeRuntime& runtime, ExecutionImage& image,
                            Machine& machine);
} // namespace nwii::runtime
