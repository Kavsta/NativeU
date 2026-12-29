#pragma once
// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
//
// The NRO's build stamp: the source state it was built from (git short hash, "+d<8 hex>" when the tree had
// uncommitted changes), written by tools/swhdbase/build_remote.sh into yexp_build_stamp.inc before the build; "unstamped"
// when that file is missing. The shader pack of the same package carries the same stamp (shader_files.h trailer);
// shaders_init logs both and warns loudly when they differ. The binary holds "YEXP-BUILD-STAMP:<stamp>" + NUL so that
// tools/swhdbase/yexp_pack.py check can compare an NRO and a pack before a launch.
const char* yexp_build_stamp();
