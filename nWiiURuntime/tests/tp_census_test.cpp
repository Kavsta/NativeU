// nxswhd49: NWIIU_NX_TP_CENSUS logic (runtime/tp_census.h) with synthetic return addresses; the Switch asm wrapper
// does add() in assembly, the rest is shared.
#include "runtime/thr_census.h"
#include "runtime/tp_census.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace tc = nwii::runtime::tpcensus;
namespace th = nwii::runtime::thrcensus;

static int failures = 0;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
            ++failures;                                                           \
        }                                                                         \
    } while (0)

int main() {
    // off: set_role attaches nothing
    th::set_role(th::kMain);
    CHECK(!tc::on());
    CHECK(tc::current() == nullptr);
    CHECK(!tc::enable(false));
    CHECK(tc::flag_from("1") && !tc::flag_from("0") && !tc::flag_from(nullptr) && !tc::flag_from("11"));

    // on: the role announced after enable picks the role's block
    CHECK(tc::enable(true));
    CHECK(tc::on());
    th::set_role(th::kMain);
    CHECK(tc::current() == &tc::blocks()[th::kMain]);
    th::set_role(th::kRender);
    CHECK(tc::current() == &tc::blocks()[th::kRender]);

    // another thread: own slot value (none until it announces a role)
    tc::Block* other = reinterpret_cast<tc::Block*>(1);
    std::thread t([&] {
        other = tc::current();
        th::set_role(th::kCafe0);
        for (int i = 0; i < 128; ++i) tc::add(tc::current(), 0x5000);
    });
    t.join();
    CHECK(other == nullptr);
    CHECK(tc::blocks()[th::kCafe0].calls == 128);

    // counting + 1-in-64 sampling: 64 * 10 calls at A, 64 * 3 at B -> 10 / 3 samples
    const auto before = tc::snapshot();
    tc::Block* m = &tc::blocks()[th::kMain];
    for (int i = 0; i < 640; ++i) tc::add(m, 0x1000);
    for (int i = 0; i < 192; ++i) tc::add(m, 0x0F00);
    const auto after = tc::snapshot();
    CHECK(after.calls[th::kMain] - before.calls[th::kMain] == 832);
    uint32_t sampled = 0;
    for (uint32_t j = 0; j < tc::kSlots; ++j) sampled += m->n[j];
    CHECK(sampled == 13);

    // line: per-frame calls, heaviest return address first, signed offsets from the anchor, histogram cleared
    const std::string l = tc::line(300, 2, after, before, 0x1000);
    std::fprintf(stderr, "%s\n", l.c_str());
    CHECK(l.find("nxtp: swap=300 main=416 ") == 0);
    CHECK(l.find("top_main=+0:10,-100:3") != std::string::npos);
    CHECK(l.find("top_render=-") != std::string::npos);
    CHECK(l.find("top_cafe0=+4000:2") != std::string::npos);
    sampled = 0;
    for (uint32_t j = 0; j < tc::kSlots; ++j) sampled += m->n[j] + (m->lr[j] != 0);
    CHECK(sampled == 0);

    // histogram overflow: more distinct return addresses than probes find room for are counted, not lost silently
    tc::Block& p = tc::blocks()[th::kPool];
    for (uint64_t i = 1; i <= 4 * tc::kSlots; ++i) tc::sample(&p, i * 4 * tc::kSlots);  // all hash to one bucket
    CHECK(p.overflow > 0);
    CHECK(tc::line(1, 1, after, after, 0).find("ovf=") != std::string::npos);

    std::printf(failures ? "tp_census_test FAILED (%d)\n" : "tp_census_test OK\n", failures);
    return failures ? 1 : 0;
}
