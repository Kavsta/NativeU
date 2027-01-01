// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>
namespace yexp::clockownership {
// A successful write is a lease. A later, readable rate change releases it
// unless the caller explicitly selected exclusive clock ownership.
inline bool can_restore(uint32_t current, bool readable, uint32_t requested, bool exclusive) {
    return exclusive || (readable && current == requested);
}
struct Lease {
    bool confirmed = false;
    bool released = false;
    uint64_t epoch = 0;
    bool external_change(uint32_t current, bool readable, uint32_t requested,
                         uint64_t current_epoch, bool exclusive) {
        if (current_epoch != epoch) {
            epoch = current_epoch;
            confirmed = false;
        }
        if (!exclusive && confirmed && readable && current && current != requested)
            released = true;
        return released;
    }
    void wrote(uint32_t actual, bool readable, uint32_t requested, bool success, bool exclusive) {
        confirmed = success && readable && actual == requested;
        if (!exclusive && success && readable && actual && actual != requested) released = true;
    }
};
}
