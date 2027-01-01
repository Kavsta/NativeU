// SPDX-License-Identifier: MPL-2.0
#include "yexp/clock_ownership.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
using yexp::clockownership::Lease;
int main() {
    unsigned checks = 0;
    for (uint32_t desired : {307200000u, 384000000u, 1020000000u}) {
        assert(yexp::clockownership::can_restore(desired, true, desired, false));
        assert(!yexp::clockownership::can_restore(desired+1, true, desired, false));
        assert(!yexp::clockownership::can_restore(desired, false, desired, false));
        assert(yexp::clockownership::can_restore(desired+1, true, desired, true));
        Lease owned;
        assert(!owned.external_change(desired + 1, true, desired, 0, false));
        owned.wrote(desired, true, desired, true, false);
        for (int i = 0; i < 10000; ++i) {
            assert(!owned.external_change(desired, true, desired, 0, false));
            ++checks;
        }
        assert(!owned.external_change(0, false, desired, 0, false));
        assert(owned.external_change(desired + 1, true, desired, 0, false));
        assert(owned.external_change(desired, true, desired, 0, false));
        Lease boosted;
        boosted.wrote(desired, true, desired, true, false);
        assert(!boosted.external_change(desired + 1, true, desired, 2, false));
        boosted.wrote(desired, true, desired, true, false);
        assert(boosted.external_change(desired + 1, true, desired, 2, false));
        Lease exclusive;
        exclusive.wrote(desired, true, desired, true, true);
        assert(!exclusive.external_change(desired + 1, true, desired, 0, true));
        Lease lost;
        lost.wrote(desired + 1, true, desired, true, false);
        assert(lost.released);
        Lease unread;
        unread.wrote(0, false, desired, true, false);
        assert(!unread.released);
        Lease rejected;
        rejected.wrote(desired + 1, true, desired, false, false);
        assert(!rejected.released);
    }
    printf("clock ownership passed (%u steady ticks, external ownership, read failures, boost epochs and exclusive mode)\n", checks);
}
