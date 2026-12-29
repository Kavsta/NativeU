// SPDX-License-Identifier: MPL-2.0
// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (swhd-base titles) Title hook: a title with its own 30/60 frame mode (titles/<t>/title.toml features.frame_mode, the
// build then defines YEXP_TITLE_FRAME_MODE=1) implements level30_on_swap and the yexp::mode_* entry points (yexp_home.h)
// in titles/<t>/src. Other titles get the empty mode_* of yexp_mode_none.cpp and no swap call at all. The name
// level30_on_swap is kept from the first such title (Yoshi): a rename would orphan its PGO profile entry.
#pragma once

struct Cpu;

namespace yexp {
namespace title {
#if defined(YEXP_TITLE_FRAME_MODE) && YEXP_TITLE_FRAME_MODE
inline constexpr bool kFrameMode = true;
#else
inline constexpr bool kFrameMode = false;
#endif
}  // namespace title
void level30_on_swap(Cpu* c);
}  // namespace yexp
