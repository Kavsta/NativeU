// nxperf: NWIIU_FALLBACK_LOG bookkeeping (synthetic pcs): runs vs entries, kinds, ordering, top-N, spec parsing.
#undef NDEBUG
#include "runtime/fallback_log.h"
#include "test_support.h"

#include <fstream>
#include <sstream>
#include <string>

using namespace nwii::runtime;

int main() {
    test::TempDir temp;
    const auto file = (temp.path() / "fb.tsv").string();
    fallback_log::configure(nullptr);
    test::require(!fallback_log::state().on, "no spec = off");
    fallback_log::configure((file + ",2").c_str());
    test::require(fallback_log::state().on && fallback_log::state().top == 2 && fallback_log::state().path == file,
                  "path,top parsed");
    // run A: 0x100..0x10C (4 steps), twice; run B: 0x200 once (budget miss); run C: 0x300 once.
    for (int rep = 0; rep < 2; ++rep) {
        for (uint32_t pc = 0x100; pc <= 0x10C; pc += 4) fallback_log::step(pc, false);
        fallback_log::step(0x400, false);  // jump away: new run
    }
    fallback_log::step(0x200, true);
    fallback_log::step(0x300, false);
    const auto rows = fallback_log::sorted_snapshot(0);
    test::require(rows.size() == 4, "four distinct entries");
    test::require(rows[0].first == 0x100 && rows[0].second.entries == 2 && rows[0].second.steps == 8,
                  "run A: 2 entries, 8 steps, first by entries");
    test::require(rows[1].first == 0x400 && rows[1].second.entries == 2, "0x400 entered twice");
    const auto& b = fallback_log::state().table.at(0x200);
    test::require(b.kind == 'B' && b.steps == 1, "budget miss keeps kind B");
    test::require(fallback_log::state().table.at(0x300).kind == 'I', "unregistered is kind I");
    fallback_log::dump_now();
    std::ifstream in(file);
    std::string line;
    int lines = 0;
    std::getline(in, line);
    test::require(line.rfind('#', 0) == 0, "header comment line");
    while (std::getline(in, line)) {
        ++lines;
        if (lines == 1) test::require(line == "00000100\tI\t2\t8", "first row format: " + line);
    }
    test::require(lines == 2, "top 2 rows written");
    fallback_log::configure("");
    test::require(!fallback_log::state().on, "empty spec = off");
    return 0;
}
