// nxscanmemo NWIIU_NX_CAP_CENSUS (runtime/cap_census.h): how many captured ranges an earlier command of the
// same top-level display-list replay already captured with no write and no other thread in between.
#include "test_support.h"
#include "runtime/cap_census.h"

#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace cc = nwii::runtime::capcensus;

double num(const std::string& line, const char* key) {
    const auto at = line.find(std::string(" ") + key + "=");
    test::require(at != std::string::npos, std::string("field ") + key);
    return std::stod(line.substr(at + std::string(key).size() + 2));
}
void draw(cc::Census& c, uint64_t replay, uint32_t clock, uint64_t others, bool is_draw = true) {
    c.begin_command(replay, clock, others, true, is_draw);
    c.add(0, 0x1000, 0x9C);
    c.add(0, 0x1000, 0x9C);  // the same binding twice in one command is not a carry
    c.add(1, 0x2000, 0x0C);
    c.add(2, 0x3000, 256);
}

void test_carry_rule() {
    cc::Census c;
    draw(c, 1, 10, 0);  // first of the replay: nothing to carry
    draw(c, 1, 10, 0);  // frozen: 4 carried
    draw(c, 1, 11, 0);  // the write clock moved: nothing
    draw(c, 1, 11, 1);  // another thread entered guest code: nothing
    draw(c, 2, 11, 1);  // another replay: nothing
    draw(c, 0, 11, 1);  // outside a replay: nothing
    draw(c, 0, 11, 1);  // ... and nothing is kept there either
    const std::string l = c.take_line(300);
    std::printf("%s\n", l.c_str());
    test::require(num(l, "draws/f") > 0, "draws counted");
    test::require(num(l, "swap") == 300, "swap");
    const double f = 300.0;
    test::require(std::abs(num(l, "draws/f") - 7 / f) < 0.001, "7 draws");
    test::require(std::abs(num(l, "adds/f") - 28 / f) < 0.001, "28 adds");
    test::require(std::abs(num(l, "desc/f") - 14 / f) < 0.001 && std::abs(num(l, "samp/f") - 7 / f) < 0.001 &&
                      std::abs(num(l, "blk/f") - 7 / f) < 0.001, "adds by kind");
    test::require(std::abs(num(l, "carry/f") - 4 / f) < 0.001, "only the frozen draw carries");
    test::require(std::abs(num(l, "carry%") - 100.0 * 4 / 28) < 0.06, "carry%");
    test::require(std::abs(num(l, "frozen_draws%") - 100.0 / 7) < 0.06, "frozen draws");
    test::require(num(c.take_line(600), "adds/f") == 0.0, "the line resets the counters");
}

// A non-draw command's ranges count as "earlier" but are not in the per-draw counters; no write clock = no carry.
void test_non_draw_and_no_clock() {
    cc::Census c;
    draw(c, 5, 1, 0, /*is_draw*/ false);
    draw(c, 5, 1, 0);
    std::string l = c.take_line(300);
    test::require(std::abs(num(l, "carry/f") - 4 / 300.0) < 0.001 && std::abs(num(l, "draws/f") - 1 / 300.0) < 0.001,
                  "a draw carries what a clear captured");
    for (int i = 0; i < 2; ++i) {
        c.begin_command(5, 0, 0, /*clock_ok*/ false, true);
        c.add(2, 0x3000, 256);
    }
    test::require(num(c.take_line(600), "carry/f") == 0.0, "without the write clock nothing is carried");
}

void test_time() {
    cc::Census c;
    for (int i = 0; i < 130; ++i) {
        c.begin_command(1, 1, 0, true, true);
        const bool sampled = c.sampling();
        test::require(sampled == (i % 64 == 0), "one draw in 64 is timed");
        c.add(2, 0x3000, 256);
        c.add(2, 0x4000, 256);
        if (sampled) c.add_time(200);
        c.end_command();
    }
    const std::string l = c.take_line(300);
    test::require(num(l, "add_ns") == 100.0, "ns per add from the sampled draws");
    // carry/f = 129 * 2 / 300 adds, 100 ns each
    test::require(std::abs(num(l, "est_saved_ms/f") - (129 * 2 / 300.0) * 100 / 1e6) < 0.0005, "estimate");
}

void test_entries_and_replay() {
    cc::on_ref() = false;
    cc::note_enter();
    test::require(cc::other_entries() == 0, "word off: entries are not counted");
    {
        const cc::ReplayScope r;
        test::require(cc::replay_id() == 0, "word off: no replay id");
    }
    cc::on_ref() = true;
    const uint64_t before = cc::other_entries();
    cc::note_enter();
    test::require(cc::other_entries() == before, "own entries do not count");
    std::thread([] { cc::note_enter(); cc::note_enter(); }).join();
    test::require(cc::other_entries() == before + 2, "another thread's entries do");
    test::require(cc::replay_id() == 0, "outside a replay");
    uint64_t first = 0;
    {
        const cc::ReplayScope outer;
        first = cc::replay_id();
        test::require(first != 0, "inside");
        const cc::ReplayScope nested;
        test::require(cc::replay_id() == first, "a nested call keeps the top-level id");
    }
    test::require(cc::replay_id() == 0, "left");
    const cc::ReplayScope next;
    test::require(cc::replay_id() != first && cc::replay_id() != 0, "the next replay has its own id");
}
}  // namespace

int main() {
    test_carry_rule();
    test_non_draw_and_no_clock();
    test_time();
    test_entries_and_replay();
    std::puts("cap_census_test ok");
    return 0;
}
