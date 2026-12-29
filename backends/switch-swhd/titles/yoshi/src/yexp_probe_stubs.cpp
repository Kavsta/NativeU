// SPDX-License-Identifier: MPL-2.0
// (swhd-base dev-tools gate) YEXP_DEV_TOOLS=OFF (player builds): the jump / tongue probes (yexp_jprobe_switch.cpp,
// yexp_tprobe_switch.cpp) are not compiled (CMakeLists.txt _yexp_dev_units); yexp_level30_switch.cpp calls these no-ops.
#if !YEXP_DEV_TOOLS && defined(__SWITCH__)
#include <string>
namespace yexp {
void jprobe_on_swap() {}
void tprobe_on_swap() {}
void tprobe_file_open(const std::string&) {}
}  // namespace yexp
#endif
