#pragma once
// nxbench: monotonic event counts the Switch benchmark reads at scene boundaries (relaxed, always on, never reset).
#include <atomic>
#include <cstdint>

namespace nwii::runtime::benchcnt {
inline std::atomic<uint64_t> dl_calls{0};   // GX2(Direct)CallDisplayList / copy-replay calls that replay a list
inline std::atomic<uint64_t> ax_frames{0};  // AX frames prepared
}  // namespace nwii::runtime::benchcnt
