// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
// The empty table of compiled-ahead stream-out kernels (yexp_so_cpu.h): linked when no generated file is built in
// (CMakeLists.txt: local/so_aot/so_aot_kernels.cpp replaces this file when it exists).
#include "yexp_so_cpu.h"

namespace yexp_so {
const AotKernel* aot_table(size_t* count) {
    *count = 0;
    return nullptr;
}
}  // namespace yexp_so
