#pragma once

#include <cstdint>
#include <string_view>

// Private MP10 guest-execution profiling hooks. This header is used only by
// the MP10 loader and renderer; it is intentionally separate from executor.h
// so it does not fan out rebuilds across generated translation units.
namespace nwii::runtime::mp10_profile {

// Register an executable guest address range. Repeated disjoint ranges may be
// registered for one module (for example, one per executable RPL segment).
void register_code_range(std::string_view module, uint32_t begin,
                         uint32_t size);

// Emit and reset the current host-thread profile window. Call from the guest
// swap path so the output can be aligned with frame timing records.
void flush_window();

} // namespace nwii::runtime::mp10_profile
