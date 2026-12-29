// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (swhd-base shared1) the title hooks' defaults (title_hooks.h): nothing. A title's own file overrides them.
#include "title_hooks.h"

__attribute__((weak)) void yexp_title_thread_started(uint32_t, bool, const char*) {}
__attribute__((weak)) void yexp_title_core_acquired() {}
__attribute__((weak)) void yexp_title_slow(char, uint32_t, uint32_t, uint32_t, uint64_t) {}
__attribute__((weak)) bool yexp_title_main_wait_measured() { return false; }
__attribute__((weak)) void yexp_title_sleep_ticks(Cpu*) {}
