// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// runtime/src/yexp/yexp_fresh.h on synthetic inputs: the exit decision (applet type x word x kit), the argv parsing,
// the kit loader check, the status set, the last.txt record and the restart parameter. From the repo root:
//   c++ -std=c++20 runtime/tools/yexp_fresh_test.cpp -o /tmp/t && /tmp/t
#include "../src/yexp/yexp_fresh.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace yexp::fresh;
static int g_n = 0, g_fail = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

int main() {
    {  // the matrix: restart only for an Application with the word and the kit; every other remote case: next load
        for (int at : {0, 2, 4, -1})
            for (int w = 0; w < 2; w++)
                for (int k = 0; k < 2; k++) {
                    ExitIn in;
                    in.remote = in.has_next_load = true;
                    in.applet_type = at;
                    in.word = w;
                    in.kit = k;
                    const ExitPlan p = decide(in);
                    CHECK((p.how == Exit::restart) == (at == 0 && w && k));
                    if (!(at == 0 && w && k)) CHECK(p.how == Exit::next_load);
                    CHECK(p.why && *p.why);
                }
        ExitIn in;
        in.remote = in.has_next_load = in.word = in.kit = true;
        in.applet_type = 0;
        in.remote = false;
        CHECK(decide(in).how == Exit::none);  // no agent: the loader's own (the old way)
        in.remote = true;
        in.has_next_load = false;
        CHECK(decide(in).how == Exit::none);  // a loader without next-load support
    }
    {  // the words: exactly "1", ours or NativeU's
        CHECK(word_on("1") && !word_on("0") && !word_on("") && !word_on(nullptr) && !word_on("11") && !word_on("yes"));
        CHECK(words_on(nullptr, "1") && words_on("1", nullptr) && !words_on("0", "0") && !words_on(nullptr, nullptr));
    }
    {  // argv: the kit's mark only as a whole word after argv[0]; values by "--name="
        const std::vector<std::string> a = {"sdmc:/switch/nxremote/builds/0123456789abcdef.nro", "--overlay=sdmc:/switch/nxremote/arms/yexp",
                                            "--remote-home=sdmc:/switch/nxremote/nxremote.nro", "--remote-id=R42", "--remote-kit=agent1"};
        CHECK(has_arg(a, kKitArg));
        CHECK(!has_arg({"--remote-kit=agent1"}, kKitArg));  // argv[0] is the program
        CHECK(!has_arg({"x", "--remote-kit=agent10"}, kKitArg));
        CHECK(arg_value(a, "--remote-id") == "R42");
        CHECK(arg_value(a, "--remote") == "");  // a prefix is not a name
        CHECK(arg_value({"x", "--remote-id"}, "--remote-id") == "");
        CHECK(arm_of(a) == "yexp");
        CHECK(build_of(a) == "0123456789abcdef");
        CHECK(build_of({}) == "" && arm_of({"x"}) == "");
    }
    {  // the loader check
        const char info[] = "nx-hbloader 2.4.5 nxkit=agent1";
        CHECK(loader_is_kit(info, sizeof info - 1));
        CHECK(!loader_is_kit("nx-hbloader 2.4.5", 17));
        CHECK(!loader_is_kit(nullptr, 10) && !loader_is_kit(info, 0));
        CHECK(!loader_is_kit(info, 20));  // the size bounds the search
    }
    {  // status set
        CHECK(std::string(status_of("YEXP_EXIT_AFTER_S")) == "ok");
        CHECK(std::string(status_of("YEXP_EXIT_WHEN")) == "ok");  // (goal stops) a goal stop is a clean end
        CHECK(std::string(status_of("YEXP_EXIT_FAIL_WHEN")) == "aborted:goal-fail");  // a FAIL is not ok
        CHECK(std::string(status_of("YEXP_EXIT_FAIL_WHEN", true)) == "aborted:goal-fail");
        CHECK(std::string(status_of("YEXP_EXIT_WHEN", false)) == "ok");
        CHECK(std::string(status_of("YEXP_EXIT_WHEN", true)) == "aborted:goal-bad");
        CHECK(std::string(status_of("YEXP_EXIT_AFTER_S", true)) == "aborted:goal-bad");
        CHECK(std::string(status_of("watchdog: no frame", true)) == "timeout");
        CHECK(std::string(status_of("exit(3)", true)) == "error");
        CHECK(std::string(status_of("exit chord")) == "ok");
        CHECK(std::string(status_of("watchdog: no frame")) == "timeout");
        // (swhd-base shared1) the pack gate: only exactly "1", only for a bad pack; its reasons are errors, not ok
        CHECK(!pack_gate_leaves(nullptr, Pack::missing) && !pack_gate_leaves("0", Pack::missing) &&
              !pack_gate_leaves("", Pack::mismatch) && !pack_gate_leaves("10", Pack::unreadable));
        CHECK(pack_gate_leaves("1", Pack::missing) && pack_gate_leaves("1", Pack::unreadable) &&
              pack_gate_leaves("1", Pack::mismatch) && !pack_gate_leaves("1", Pack::ok));
        CHECK(std::string(pack_reason(Pack::missing)) == "pack required: no pack");
        CHECK(std::string(pack_reason(Pack::unreadable)) == "pack required: pack unreadable");
        CHECK(std::string(pack_reason(Pack::mismatch)) == "pack required: pack not this NRO's");
        CHECK(std::string(pack_reason(Pack::ok)).empty());
        for (Pack p : {Pack::missing, Pack::unreadable, Pack::mismatch})
            CHECK(std::string(status_of(pack_reason(p))) == "error");
        CHECK(std::string(kPackWord) == "YEXP_PACK_REQUIRED");
        CHECK(std::string(status_of("PMCS_PORT_COMPLETE")) == "ok");
        CHECK(std::string(status_of("exit(3)")) == "error");
        CHECK(std::string(status_of("")) == "error");
    }
    {  // the record: nxremote's format
        const std::string r = format_record(1798480841, "R42", "yexp", "0123456789abcdef", "ok", 0, "sdmc:/nxport/runs/yexp-1798480841");
        CHECK(r == "t=1798480841 id=R42 arm=yexp build=0123456789abcdef status=ok exit=0 run=yexp-1798480841 report=-\n");
        const std::string e = format_record(1, "a b", "", "", "error", 3, "");
        CHECK(e == "t=1 id=a_b arm=- build=- status=error exit=3 run=- report=-\n");
        CHECK(field(std::string(200, 'x')).size() == 96);
    }
    {  // the restart parameter and the way after the call
        const std::string p = restart_param("R42", "ok");
        CHECK(p == "nxfresh1 from=yexp id=R42 status=ok");
        CHECK(restart_param(std::string(40, 'i'), "ok").find(std::string(17, 'i')) == std::string::npos);  // id cut at 16
        CHECK(restart_param("a\nb", "ok").find('\n') == std::string::npos);
        CHECK(restart_param(std::string(5000, 'x'), std::string(5000, 'y')).size() <= kMaxParam);
        CHECK(std::string(after_restart(true, "home")) == kExitNro);
        CHECK(std::string(after_restart(false, "home")) == "home");
    }
    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
