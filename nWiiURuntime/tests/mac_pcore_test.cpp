// Keep assert-style checks live in Release builds.
#undef NDEBUG
// macyoshi2p NWIIU_PCORE: which thread roles ask for the performance cores, the word parse, and the hook order
// (QoS first, then the chained hook, e.g. NWIIU_MAC_THREAD_RT). Synthetic only.
#include "runtime/mac_pcore.h"
#include "test_support.h"

#include <vector>

namespace {
namespace tr = nwii::runtime::threadrole;
namespace pc = nwii::runtime::macpcore;
std::vector<tr::Role> g_seen;
void recorder(tr::Role r) { g_seen.push_back(r); }
}  // namespace

int main() {
    test::require(pc::wants_pcore(tr::Role::guest) && pc::wants_pcore(tr::Role::render) &&
                      pc::wants_pcore(tr::Role::audio) && pc::wants_pcore(tr::Role::resolve),
                  "guest / render / audio / resolve go to the P-cores");
    test::require(!pc::wants_pcore(tr::Role::worker) && !pc::wants_pcore(tr::Role::loader) &&
                      !pc::wants_pcore(tr::Role::shader),
                  "workers, loaders and shader pools stay where they are");
    test::require(pc::enabled_from("1") && !pc::enabled_from(nullptr) && !pc::enabled_from("") &&
                      !pc::enabled_from("0") && !pc::enabled_from("10") && !pc::enabled_from("yes"),
                  "NWIIU_PCORE: only \"1\" is on");
    test::require(!pc::apply_self(tr::Role::worker), "a worker is not touched");
    // the hook chains the previous one (after its own QoS)
    pc::chained() = &recorder;
    pc::hook(tr::Role::guest);
    pc::hook(tr::Role::shader);
    test::require(g_seen.size() == 2 && g_seen[0] == tr::Role::guest && g_seen[1] == tr::Role::shader,
                  "the chained hook still sees every role");
#if defined(__APPLE__)
    test::require(pc::apply_self(tr::Role::audio), "macOS: the QoS call succeeds for this thread");
#endif
    pc::chained() = nullptr;
    return 0;
}
