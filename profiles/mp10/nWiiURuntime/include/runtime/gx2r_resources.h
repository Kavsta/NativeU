#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace nwii::runtime {
class CafeRuntime;
class GuestMemory;
class Machine;
template <std::size_t Count> struct Gx2ScalarState;

void register_gx2r_resource_handlers(CafeRuntime& runtime,
                                     GuestMemory& memory,
                                     Machine*& machine,
                                     Gx2ScalarState<2>& allocator,
                                     std::function<void(uint32_t, uint32_t,
                                                        uint32_t, uint32_t)>
                                         invalidate);
} // namespace nwii::runtime
