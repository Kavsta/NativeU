// nxspeed: host thread roles (runtime/thread_role.h): NWIIU_NX_CORES parsing and the hook dispatch, synthetic.
#include "runtime/thread_role.h"

#include <cstdio>
#include <thread>
#include <vector>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

using namespace nwii::runtime::threadrole;

static std::vector<Role> g_seen;
static void record(Role r) { g_seen.push_back(r); }

int main() {
    // nxslow: host core count (hardware_concurrency() is 0 on the Switch)
    CHECK(host_cores_from(nullptr, 0, 3) == 3);
    CHECK(host_cores_from(nullptr, 8, 3) == 8);
    CHECK(host_cores_from("2", 8, 3) == 2);
    CHECK(host_cores_from("", 0, 3) == 3);
    CHECK(host_cores_from("0", 0, 3) == 3);
    CHECK(host_cores_from("x", 4, 3) == 4);
    CHECK(host_cores_from("99", 0, 0) == 1);
    CHECK(host_cores() >= 1);
    CHECK(std::string_view(name(Role::loader)) == "loader");
    CHECK(std::string_view(name(Role::resolve)) == "resolve");  // nxresolve1
    Cores c;
    // default: unset -> 0,1,2
    CHECK(parse_cores(nullptr, 2, c) && c.core[0] == 0 && c.core[1] == 1 && c.core[2] == 2);
    // explicit mapping
    CHECK(parse_cores("1,0,2", 2, c) && c.core[0] == 1 && c.core[1] == 0 && c.core[2] == 2);
    CHECK(parse_cores("0,0,0", 2, c) && c.core[2] == 0);  // everything on core 0 = today's behaviour, pinned
    // off / malformed / out of range: no pinning, output untouched
    Cores keep;
    keep.core = {2, 2, 2};
    Cores out = keep;
    CHECK(!parse_cores("off", 2, out) && out.core == keep.core);
    CHECK(!parse_cores("none", 2, out));
    CHECK(!parse_cores("", 2, out));
    CHECK(!parse_cores("0,1", 2, out) && out.core == keep.core);
    CHECK(!parse_cores("0,1,3", 2, out));        // core 3 belongs to the system
    CHECK(!parse_cores("0,1,2,", 2, out));
    CHECK(!parse_cores("0;1;2", 2, out));
    CHECK(!parse_cores("a,b,c", 2, out));
    CHECK(!parse_cores("0,1,99999999999", 2, out));
    CHECK(parse_cores("3,4,5", 5, out) && out.core[0] == 3);  // max_core is the platform's
    // hook: none installed -> apply is a no-op; installed -> called with the role, from any thread
    apply(Role::guest);
    CHECK(g_seen.empty());
    set_hook(&record);
    apply(Role::render);
    std::thread([] { apply(Role::worker); }).join();
    CHECK(g_seen.size() == 2 && g_seen[0] == Role::render && g_seen[1] == Role::worker);
    set_hook(nullptr);
    apply(Role::guest);
    CHECK(g_seen.size() == 2);
    CHECK(std::string_view(name(Role::guest)) == "guest" && std::string_view(name(Role::worker)) == "worker");
    // plantfix NWIIU_NX_SHADER_CORE: the async shader pool's cores (a mask), never the guest's; 0 = worker default
    CHECK(shader_core_mask(nullptr, 0) == 0 && shader_core_mask("", 0) == 0);
    CHECK(shader_core_mask("1", 0) == 0x2);        // render's core only (off the audio / Cafe worker core 2)
    CHECK(shader_core_mask("1,2", 0) == 0x6);
    CHECK(shader_core_mask("0,1", 0) == 0x2);      // the guest core is dropped
    CHECK(shader_core_mask("0", 0) == 0);          // nothing left -> default
    CHECK(shader_core_mask("3", 0) == 0);          // core 3 is the system's
    CHECK(shader_core_mask("1;2", 0) == 0 && shader_core_mask("x", 0) == 0);  // malformed -> default
    CHECK(shader_core_mask("2", 2) == 0 && shader_core_mask("1,2", 2) == 0x2);  // guest moved to core 2
    CHECK(std::string_view(name(Role::shader)) == "shader");
    set_hook(&record);
    apply(Role::shader);
    CHECK(g_seen.size() == 3 && g_seen[2] == Role::shader);
    set_hook(nullptr);
    if (g_failures == 0) std::printf("thread_role_test: all passed\n");
    return g_failures == 0 ? 0 : 1;
}
