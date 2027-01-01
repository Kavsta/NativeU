// Keep assert-style checks live in Release builds.
#undef NDEBUG
// macyoshi2p NWIIU_PCORE: which thread roles ask for the performance cores, the word parse, and the hook order
// (QoS first, then the chained hook, e.g. NWIIU_MAC_THREAD_RT). Synthetic only.
#include "runtime/mac_pcore.h"
#include "test_support.h"

#include <cstdlib>
#include <thread>
#include <vector>

namespace {
namespace tr = nwii::runtime::threadrole;
namespace pc = nwii::runtime::macpcore;
std::vector<tr::Role> g_seen;
void recorder(tr::Role r) { g_seen.push_back(r); }
#if defined(__APPLE__)
// The QoS the thread had when the chained hook ran: the hook must set its own QoS FIRST.
qos_class_t g_qos_at_chain = QOS_CLASS_UNSPECIFIED;
void qos_recorder(tr::Role) { g_qos_at_chain = qos_class_self(); }
qos_class_t qos_after_hook_on_fresh_thread(tr::Role r) {
    qos_class_t seen = QOS_CLASS_UNSPECIFIED;
    std::thread([&] {
        // New threads inherit the creator's QoS (raised above by apply_self): start from UTILITY.
        pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
        g_qos_at_chain = QOS_CLASS_UNSPECIFIED;
        tr::apply(r);
        seen = g_qos_at_chain;
    }).join();
    return seen;
}
#endif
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
    g_seen.clear();

    // install_from_env reads NWIIU_PCORE and installs the hook through threadrole, chaining the hook already there.
#if defined(__APPLE__)
    tr::set_hook(&qos_recorder);
    setenv("NWIIU_PCORE", "1", 1);
    test::require(pc::install_from_env(), "macOS: NWIIU_PCORE=1 installs the hook");
    test::require(tr::g_hook.load() == &pc::hook && pc::chained() == &qos_recorder,
                  "the P-core hook is installed and chains the previous hook");
    test::require(qos_after_hook_on_fresh_thread(tr::Role::guest) == QOS_CLASS_USER_INTERACTIVE,
                  "guest: user-interactive is set before the chained hook runs");
    test::require(qos_after_hook_on_fresh_thread(tr::Role::resolve) == QOS_CLASS_USER_INTERACTIVE,
                  "resolve: user-interactive before the chained hook");
    test::require(qos_after_hook_on_fresh_thread(tr::Role::shader) == QOS_CLASS_UTILITY,
                  "shader: the hook leaves its QoS alone");
    tr::set_hook(nullptr);
#else
    setenv("NWIIU_PCORE", "1", 1);
    test::require(!pc::install_from_env() && tr::g_hook.load() == nullptr, "off Apple: nothing is installed");
#endif
    return 0;
}
