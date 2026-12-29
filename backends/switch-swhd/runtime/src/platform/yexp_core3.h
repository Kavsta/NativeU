// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/steady) licence TBD by USER.
//
// YEXP_CORE3=1: the yoshi-exp builds may use host core 3 when the launch gives the process that core (the NPDM's
// core mask: a keyless hbl / exefs route as Application). Without the word (the default) the game's threads and the
// background work keep cores 0-2, as before (cores_switch.h allowed() returned false under YEXP_HOME; the host service
// threads' own mask check in host_switch.h is unchanged). The full move also needs WWHD_CORE3=1 and
// WWHD_GUEST_CORE3=1 (kDefaults in yexp_main.cpp set both 0). Pure logic for the host test
// (tools/swhdbase/test_core3.cpp); cores_switch.h asks it, yexp_main.cpp logs '[cores] mask=0x.. core3=yes|no ...'.
#pragma once

#include <cstdint>

namespace yexpcore3 {

// the word: exactly "1" asks for core 3; anything else (unset, "", "0", "yes", "10") keeps cores 0-2
inline bool word_on(const char* e) { return e && e[0] == '1' && e[1] == 0; }
// whether the process has core 3 (bit 3 of InfoType_CoreMask)
inline bool mask_has_core3(uint64_t mask) { return (mask & 0x8u) != 0; }
// cores::allowed(): a yoshi-exp build uses core 3 only with the word AND the core in the mask; other builds as SWHD
inline bool allowed(bool yexpBuild, bool maskOk, uint64_t mask, const char* word) {
    if (!maskOk || !mask_has_core3(mask)) return false;
    return !yexpBuild || word_on(word);
}

}  // namespace yexpcore3
