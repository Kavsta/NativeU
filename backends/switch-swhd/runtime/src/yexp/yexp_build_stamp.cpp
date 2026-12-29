// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
// The NRO's build stamp (yexp_build_stamp.h).
#include "yexp_build_stamp.h"

#include <cstddef>

#if __has_include("yexp_build_stamp.inc")
#include "yexp_build_stamp.inc"  // #define YEXP_BUILD_STAMP "<stamp>" (generated, not in git)
#endif
#ifndef YEXP_BUILD_STAMP
#define YEXP_BUILD_STAMP "unstamped"
#endif

namespace {
// "YEXP-BUILD-STAMP:<stamp>" + NUL in the binary: the marker the package check looks for. The function returns a
// pointer into it, so the linker cannot drop it (a copy, as the first version did, let -O3 + --gc-sections drop it).
const char kMarker[] = "YEXP-BUILD-STAMP:" YEXP_BUILD_STAMP;
constexpr std::size_t kPrefix = sizeof("YEXP-BUILD-STAMP:") - 1;
}  // namespace

const char* yexp_build_stamp() { return kMarker + kPrefix; }
