#pragma once
// nxpicker: the libnx console front end of nx/profile_pick.h. Call before any graphics init; the console and its
// framebuffer are closed again before it returns.
#include "nx/profile_pick.h"

namespace nwii::nx::profiles {
int console_menu(const std::vector<Profile>& list, int last);  // index of the profile, -1 = plain env.txt
}
