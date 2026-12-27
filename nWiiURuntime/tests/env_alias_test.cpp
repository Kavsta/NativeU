// macbench: generic names for the shared-runtime words that were born with an NWIIU_NX_ prefix.
// NWIIU_<X> (generic) sets NWIIU_NX_<X> only when the NX name is unset; nothing set = nothing changes.
#include "runtime/env_alias.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace {
using namespace nwii::runtime::envalias;

struct Env {
    std::map<std::string, std::string> m;
    const char* get(const char* k) const {
        auto it = m.find(k);
        return it == m.end() ? nullptr : it->second.c_str();
    }
    void set(const char* k, const char* v) { m[k] = v; }
};

int g_fail = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                         \
        }                                                                     \
    } while (0)

size_t run(Env& e) {
    return apply([&](const char* k) { return e.get(k); }, [&](const char* k, const char* v) { e.set(k, v); });
}

void default_off() {
    Env e;
    CHECK(run(e) == 0);
    CHECK(e.m.empty());
}

void generic_sets_nx() {
    Env e;
    e.set("NWIIU_DRAW_DELTA_STATE", "1");
    e.set("NWIIU_GX2_OFFGATE", "1");
    e.set("NWIIU_IDLE_SPIN", "100");
    e.set("NWIIU_IDLE_SPIN_W0", "200");
    CHECK(run(e) == 4);
    CHECK(e.get("NWIIU_NX_DRAW_DELTA_STATE") && std::strcmp(e.get("NWIIU_NX_DRAW_DELTA_STATE"), "1") == 0);
    CHECK(e.get("NWIIU_NX_GX2_OFFGATE") != nullptr);
    CHECK(e.get("NWIIU_NX_IDLE_SPIN") && std::strcmp(e.get("NWIIU_NX_IDLE_SPIN"), "100") == 0);
    CHECK(e.get("NWIIU_NX_IDLE_SPIN_W0") && std::strcmp(e.get("NWIIU_NX_IDLE_SPIN_W0"), "200") == 0);
}

void nx_name_wins() {
    Env e;
    e.set("NWIIU_RESOLVE_AHEAD", "1");
    e.set("NWIIU_NX_RESOLVE_AHEAD", "verify");
    CHECK(run(e) == 0);
    CHECK(std::strcmp(e.get("NWIIU_NX_RESOLVE_AHEAD"), "verify") == 0);
}

void switch_only_words_have_no_alias() {
    // Clock / allocator / deko3d words have no Mac backend: no generic name.
    for (const char* k : {"NWIIU_MEM_BOOST", "NWIIU_GPU_MHZ", "NWIIU_FASTMALLOC", "NWIIU_UBLOCK_BIND", "NWIIU_QUANTUM"}) {
        Env e;
        e.set(k, "1");
        CHECK(run(e) == 0);
        CHECK(e.m.size() == 1);
    }
    CHECK(!is_alias("NWIIU_UBLOCK_BIND"));
    CHECK(is_alias("NWIIU_CADENCE"));
}

void table_sane() {
    // Every row maps NWIIU_<X> -> NWIIU_NX_<X>, no duplicates.
    std::map<std::string, int> seen;
    for (const auto& r : table()) {
        const std::string g = r.generic, n = r.nx;
        CHECK(g.rfind("NWIIU_", 0) == 0);
        CHECK(n == "NWIIU_NX_" + g.substr(6));
        CHECK(++seen[g] == 1);
    }
    CHECK(seen.size() >= 30);
}
}  // namespace

int main() {
    default_off();
    generic_sets_nx();
    nx_name_wins();
    switch_only_words_have_no_alias();
    table_sane();
    if (g_fail == 0) std::printf("env_alias_test: ok\n");
    return g_fail == 0 ? 0 : 1;
}
