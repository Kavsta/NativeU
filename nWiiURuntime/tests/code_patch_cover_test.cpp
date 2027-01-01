// macyoshi-recompimpl: runtime/code_patch_cover.h (code patches vs the --fast-guard chain bound).
#undef NDEBUG
#include "runtime/code_patch_cover.h"
#include "runtime/patch_guard.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace cp = nwii::runtime::cpcover;
using nwii::runtime::set_patched_addresses;

namespace {
int g_failures = 0;
void require(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    // Nothing declared: covers nothing, and a published patch is uncovered.
    require(!cp::declared(), "starts undeclared");
    require(!cp::covers_range(0x02000000, 1000), "undeclared covers nothing");
    const uint32_t one[] = {0x02B38D7C};
    set_patched_addresses(one, 1);
    require(cp::uncovered(), "a patch with no declaration is uncovered");

    // Declared (unsorted, duplicates): the same patch is covered.
    const uint32_t cover[] = {0x02B38D7C, 0x02000010, 0x02B38D7C};
    cp::declare(cover);
    require(cp::declared(), "declared");
    require(!cp::uncovered(), "declared patch is covered");
    // covers_range: [start, start + 4 * n), both edges.
    require(cp::covers_range(0x02B38D7C, 1), "block starting at the address");
    require(cp::covers_range(0x02B38D60, 8), "address is the last word of the block");
    require(!cp::covers_range(0x02B38D60, 7), "block ending just before the address");
    require(!cp::covers_range(0x02B38D80, 50), "block starting just after the address");
    require(cp::covers_range(0x02000000, 5), "second declared address");
    require(!cp::covers_range(0x02000000, 4), "second address one past the end");
    require(!cp::covers_range(0xFFFFFFF0, 0x10), "range near the top wraps nothing");

    // A second, undeclared patch makes the set uncovered; removing it restores; none = covered.
    const uint32_t two[] = {0x02B38D7C, 0x02B38D80};
    set_patched_addresses(two, 2);
    require(cp::uncovered(), "one undeclared patch is enough");
    set_patched_addresses(nullptr, 0);
    require(!cp::uncovered(), "no patch at all (straight from an uncovered set)");
    set_patched_addresses(two, 2);
    set_patched_addresses(one, 1);
    require(!cp::uncovered(), "back to the declared patch only");

    // Re-declare replaces; reset forgets.
    const uint32_t other[] = {0x02000010};
    set_patched_addresses(one, 1);
    cp::declare(other);
    require(cp::uncovered(), "re-declare replaces the earlier cover");
    cp::reset_for_test();
    require(!cp::declared() && cp::uncovered(), "reset forgets the declaration");
    set_patched_addresses(nullptr, 0);

    std::printf("%s\n", g_failures == 0 ? "code_patch_cover_test: all passed" : "code_patch_cover_test: FAILED");
    return g_failures == 0 ? 0 : 1;
}
