#pragma once

// pm19 NWIIU_LEAN_IMPORT (default off): Executor::lean_dispatch handles an
// import call (guest pc in the import table with a registered handler) inside
// its own loop instead of returning to the full Executor::run_slice iteration.
// Kept out of runtime/executor.h on purpose: every generated block includes
// that header.
#include <cstdint>

namespace nwii::runtime {
// Process-cached NWIIU_LEAN_IMPORT (any value but "" / "0" = on), read on first
// use so a profile that exports it from a static constructor is seen.
bool lean_import_enabled();
// Tests: -1 = follow the environment, 0 = off, 1 = on.
void set_lean_import_override(int mode);
// Imports handled inside lean_dispatch on the calling thread (tests, stats).
uint64_t lean_import_calls();
// nximport NWIIU_LEAF_IMPORT: imports of them called without the HLE gate on
// the calling thread (leaf_imports.h).
uint64_t leaf_import_calls();
// nxmemfree: copy imports this host thread ran without the gate (NWIIU_NX_MEM_UNGATED).
uint64_t mem_ungated_calls();
// nxmutex: thin mutex imports this host thread ran without the gate (NWIIU_NX_MUTEX_THIN).
uint64_t mutex_thin_calls();
} // namespace nwii::runtime
