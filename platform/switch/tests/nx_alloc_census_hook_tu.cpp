// nxcensus2: linked into a second renderer_fake_gpu_test (renderer_fake_gpu_acensus_test): every operator new /
// delete of the real renderer goes through nx/alloc_census.h, as on the Switch with NWIIU_NX_ALLOC_CENSUS=2. The
// renderer test's own digest checks must pass unchanged; at exit the census must have seen the allocations.
#include <cstdio>
#include <cstdlib>
#include <new>
#include <cstddef>
#include <string>

#include "nx/alloc_census.h"
#include "runtime/alloc_line_hook.h"

namespace ac = nwii::nx::acensus;

namespace {
ac::Census* census() {
    static ac::Census* c = [] {
        void* m = std::malloc(sizeof(ac::Census));
        return ::new (m) ac::Census(true);  // nxallocgrow: with the live table (word 3)
    }();
    return c;
}
std::string line(uint64_t swap) { return census()->format_lines(swap); }
struct Arm {
    Arm() {
        nwii::runtime::alloclines::set_census_line(&line);
        std::atexit([] {
            const std::string s = census()->format_lines(1);
            std::fprintf(stderr, "%.600s\n", s.c_str());
            if (census()->sites_used() == 0 || census()->overflow() != 0 || s.find(" ptab=") == std::string::npos) {
                std::fprintf(stderr, "acensus hook: nothing counted or table overflow\n");
                std::_Exit(1);
            }
        });
    }
} g_arm;
}  // namespace

// Called by the renderer test's own operator new / delete (it keeps one pair for its allocation counter).
void acensus_test_alloc(const void* p, std::size_t n) {
    uintptr_t ra[3]{};
    const uintptr_t fp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    ac::walk_frames(fp, fp, ra, 3);  // ra[0] is inside operator new
    census()->on_alloc(0, n, p, ra[1] & 0x3fffffff, ra[2] & 0x3fffffff);
}
void acensus_test_free(const void* p) { census()->on_free(0, p); }
