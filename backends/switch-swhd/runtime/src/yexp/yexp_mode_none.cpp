// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (swhd-base integration) The 30/60 frame-mode words (YEXP_MODE_TOGGLE, scripted toggles, the MODE overlay) live in
// title_yoshi/yexp_level30_switch.cpp: they patch Yoshi's own frame-mode function and data words. Other titles
// (YEXP_TITLE=pmcs, ...) get these empty entry points, so the shared exit/overlay/file-open code links unchanged.
#if defined(YEXP_HOME) && !defined(YEXP_TITLE_YOSHI)
#include <cstdint>
#include <string>
#include <vector>
#include "yexp_home.h"

namespace yexp {
void mode_file_open(const std::string&) {}
void mode_toggle_buttons(uint64_t, uint64_t) {}
void mode_overlay(std::string&) {}
void mode_overlay_hint(std::vector<std::string>&) {}
}  // namespace yexp
#endif
