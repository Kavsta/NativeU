// nxm4: SPIR-V lease on synthetic translations (no GPU, no disk).
#include "runtime/spirv_lease.h"

#include <cstdio>
#include <set>
#include <string>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

struct Tr {
    std::vector<uint32_t> vertex_spirv, fragment_spirv;
    std::string vertex_glsl, fragment_glsl;
    std::array<uint64_t, 2> cache_key{};
};

int main() {
    using namespace nwii::runtime::spirvlease;
    std::set<uint64_t> on_disk{7};
    int loads = 0;
    const auto load = [&](const std::array<uint64_t, 2>& k, Tr& out) {
        ++loads;
        if (!on_disk.count(k[0])) return false;
        out.vertex_spirv.assign(100, 1);
        out.fragment_spirv.assign(200, 2);
        return true;
    };
    const auto exists = [&](const std::array<uint64_t, 2>& k) { return on_disk.count(k[0]) != 0; };
    using L = Lease<Tr, decltype(load), decltype(exists)>;

    Tr t;
    t.vertex_spirv.assign(100, 1);
    t.fragment_spirv.assign(200, 2);
    t.cache_key = {7, 1};
    { L lease(t, load, exists, true); CHECK(t.vertex_spirv.size() == 100 && loads == 0); }  // present: no reload
    CHECK(t.vertex_spirv.empty() && t.fragment_spirv.empty() && t.vertex_spirv.capacity() == 0);  // released
    { L lease(t, load, exists, true); CHECK(t.vertex_spirv.size() == 100 && t.fragment_spirv.size() == 200 && loads == 1); }
    CHECK(t.vertex_spirv.empty());
    { L lease(t, load, exists, true); CHECK(loads == 2); }  // recursive on the same thread is fine
    { L outer(t, load, exists, true); L inner(t, load, exists, true); CHECK(loads >= 3); }

    {   // make_lean: only a keyed translation with a record on disk; reloadable by a lease afterwards
        Tr a;
        a.vertex_spirv.assign(50, 1);
        a.fragment_spirv.assign(50, 2);
        a.cache_key = {7, 1};
        CHECK(make_lean(a, exists) && a.vertex_spirv.capacity() == 0 && a.fragment_spirv.empty());
        CHECK(!make_lean(a, exists));  // already lean
        { L lease(a, load, exists, true); CHECK(a.vertex_spirv.size() == 100); }
        Tr b;
        b.vertex_spirv.assign(5, 1);
        b.fragment_spirv.assign(5, 2);
        b.cache_key = {9, 9};  // not on disk
        CHECK(!make_lean(b, exists) && b.vertex_spirv.size() == 5);
        Tr c;
        c.vertex_spirv.assign(5, 1);  // no key
        CHECK(!make_lean(c, exists) && c.vertex_spirv.size() == 5);
    }

    Tr nokey;  // no cache key: never touched
    nokey.vertex_spirv.assign(10, 1);
    nokey.fragment_spirv.assign(10, 1);
    { L lease(nokey, load, exists, true); }
    CHECK(nokey.vertex_spirv.size() == 10);

    Tr nodisk;  // key but no record on disk: kept (a reload could not succeed)
    nodisk.vertex_spirv.assign(10, 1);
    nodisk.fragment_spirv.assign(10, 1);
    nodisk.cache_key = {9, 9};
    { L lease(nodisk, load, exists, true); }
    CHECK(nodisk.vertex_spirv.size() == 10 && nodisk.fragment_spirv.size() == 10);

    Tr off = t;  // disabled: nothing happens
    off.vertex_spirv.assign(5, 1);
    off.fragment_spirv.assign(5, 1);
    { L lease(off, load, exists, false); }
    CHECK(off.vertex_spirv.size() == 5);

    Tr bad;  // released and not reloadable: throws
    bad.cache_key = {42, 0};
    bool threw = false;
    try { L lease(bad, load, exists, true); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
    { std::unique_lock lk(mutex(), std::try_to_lock); CHECK(lk.owns_lock()); }  // not left locked

    if (g_failures == 0) std::printf("spirv_lease_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
