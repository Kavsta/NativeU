// nxcensus2: the NX side of nx/alloc_census.h (nx_alloc_census.cpp). Every caller checks `on()` first (one load +
// branch with NWIIU_NX_ALLOC_CENSUS unset); the functions behind it use thread-local state.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace nwii::nx::acensus {

inline std::atomic<bool> g_on{false};
__attribute__((always_inline)) inline bool on() { return g_on.load(std::memory_order_relaxed); }

void set_role(uint8_t role);          // lockcensus_set_role
void begin_request(size_t n);         // malloc wrappers, around the real call
void end_request();
void note_alloc(const void* p, size_t n, const void* frame);  // frame: the wrapper's __builtin_frame_address(0)
void note_free(const void* p);
void lock_acquired();                 // __malloc_lock wrappers
void lock_releasing();
bool enable_from_env();               // install_thread_roles

}  // namespace nwii::nx::acensus
