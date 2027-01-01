// SPDX-License-Identifier: MPL-2.0
// (goal stops) Host test of runtime/src/yexp/yexp_goal.h (tools/swhdbase/test_goal.sh).
#include <cstdio>
#include <map>

#include "yexp_goal.h"

static int failed = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); failed++; } } while (0)

using namespace yexp::goal;

struct Ctr { uint64_t v; bool rel; };
static std::map<std::string, Ctr> g;
static bool get(const std::string& n, uint64_t& v, bool& rel) {
    const auto it = g.find(n);
    if (it == g.end()) return false;
    v = it->second.v, rel = it->second.rel;
    return true;
}
static Goal make(const char* when, const char* fail) {
    Goal q;
    std::string e;
    CHECK(parse(when, q.when, e));
    CHECK(parse(fail, q.fail, e));
    return q;
}

int main() {
    std::vector<Clause> c;
    std::string err, why;
    CHECK(parse(nullptr, c, err) && c.empty());
    CHECK(parse("", c, err) && c.empty());
    CHECK(parse("a>=5,b>1@2.5,c==0@60,d!=3,e<=4,f<9", c, err) && c.size() == 6);
    CHECK(c[0].op == Op::ge && c[0].value == 5 && c[0].after_s == 0 && c[0].name == "a");
    CHECK(c[1].op == Op::gt && c[1].after_s == 2.5 && c[2].op == Op::eq && c[3].op == Op::ne && c[4].op == Op::le && c[5].op == Op::lt);
    for (const char* bad : {"a", ">=1", "a=1", "a!1", "a>=", "a>=x", "a>=-1", "a>=1x", "a>=1@", "a>=1@x", "a>=1@2s", "a>=1,", "a>=1,,b>=1"}) {
        err.clear();
        c.assign(1, Clause{});
        if (parse(bad, c, err) || !c.empty() || err.empty()) std::printf("FAIL: accepted %s\n", bad), failed++;
    }
    CHECK(compare(5, Op::ge, 5) && !compare(4, Op::ge, 5) && compare(6, Op::gt, 5) && !compare(5, Op::gt, 5));
    CHECK(compare(5, Op::eq, 5) && !compare(4, Op::eq, 5) && compare(4, Op::ne, 5) && !compare(5, Op::ne, 5));
    CHECK(compare(5, Op::le, 5) && !compare(6, Op::le, 5) && compare(4, Op::lt, 5) && !compare(5, Op::lt, 5));
    {  // nothing set: never
        Goal q = make("", "");
        CHECK(q.empty() && q.step(100, get, why) == Result::none);
    }
    {  // ALL of EXIT_WHEN; relative counters are taken as they are; not before the counting point
        Goal q = make("level_swaps>=100,shots>=2", "");
        g = {{"level_swaps", {100, true}}, {"shots", {2, true}}};
        CHECK(q.step(-1, get, why) == Result::none);
        g["shots"].v = 1;
        CHECK(q.step(1, get, why) == Result::none);
        g["shots"].v = 2, g["level_swaps"].v = 99;
        CHECK(q.step(2, get, why) == Result::none);
        g["level_swaps"].v = 100;
        CHECK(q.step(3, get, why) == Result::met);
        CHECK(why.find("level_swaps=100") != std::string::npos && why.find("shots=2") != std::string::npos);
    }
    {  // ANY of FAIL_WHEN, counted since the point; a FAIL wins over a met goal
        Goal q = make("level_swaps>=1", "gx2_skip_gs>0,other>5");
        g = {{"level_swaps", {0, true}}, {"gx2_skip_gs", {7, false}}, {"other", {0, false}}};
        CHECK(q.step(0, get, why) == Result::none);
        CHECK(q.step(1, get, why) == Result::none);
        g["gx2_skip_gs"].v = 8, g["level_swaps"].v = 5;
        CHECK(q.step(2, get, why) == Result::fail && why.find("gx2_skip_gs=1") != std::string::npos);
    }
    {  // "== 0 for K seconds": true only from after_s on
        Goal q = make("gx2_skip_gs==0@60", "");
        g = {{"gx2_skip_gs", {3, false}}};
        CHECK(q.step(0, get, why) == Result::none);
        CHECK(q.step(59.9, get, why) == Result::none);
        CHECK(q.step(60, get, why) == Result::met);
    }
    {  // a FAIL clause has its own after_s
        Goal q = make("", "x>0@10");
        g = {{"x", {0, false}}};
        CHECK(q.step(0, get, why) == Result::none);
        g["x"].v = 4;
        CHECK(q.step(9, get, why) == Result::none);
        CHECK(q.step(10, get, why) == Result::fail);
    }
    {  // no such counter: never true (also not "== 0"); registered later: counts from 0
        Goal q = make("late==0", "late>0");
        g = {};
        CHECK(q.step(0, get, why) == Result::none);
        CHECK(q.step(1, get, why) == Result::none);
        g = {{"late", {2, false}}};
        CHECK(q.step(2, get, why) == Result::fail);
    }
    {  // nothing is read before the counting point: the baseline is the value at the point
        Goal q = make("", "x>0");
        g = {{"x", {3, false}}};
        CHECK(q.step(-1, get, why) == Result::none);
        g["x"].v = 9;
        CHECK(q.step(0, get, why) == Result::none);
        g["x"].v = 10;
        CHECK(q.step(1, get, why) == Result::fail);
    }
    {  // spaces around names, operators' values and '@' are not part of them
        CHECK(parse(" a >= 5 , b>1 @ 2 ", c, err) && c.size() == 2);
        CHECK(c.size() == 2 && c[0].name == "a" && c[0].value == 5 && c[0].text == "a >= 5" && c[1].name == "b" &&
              c[1].value == 1 && c[1].after_s == 2);
        for (const char* bad : {" ", "a b>=1", "a-b>=1", "a>=1 0", "a> =1", " >=1"}) CHECK(!parse(bad, c, err));
    }
    {  // a word that does not parse is kept and reported
        Goal q;
        CHECK(!q.load("YEXP_EXIT_FAIL_WHEN", "gx2_skip_gs>>0", q.fail) && q.fail.empty());
        CHECK(q.problems().find("YEXP_EXIT_FAIL_WHEN: bad clause 'gx2_skip_gs>>0'") != std::string::npos);
        CHECK(q.load("YEXP_EXIT_WHEN", "a>=1", q.when));
        CHECK(!q.load("YEXP_EXIT_FAIL_WHEN", "x", q.fail));
        CHECK(q.problems().find("'x'") != std::string::npos && q.problems().find(">>") != std::string::npos);
    }
    {  // a misspelt counter: never true, and reported once the run was judged; a counter that shows up is not
        Goal q = make("a>=1,late>=1", "gx2_skip_g>0");
        g = {{"a", {0, false}}};
        CHECK(q.problems().empty());
        CHECK(q.step(-1, get, why) == Result::none && q.problems().empty());
        CHECK(q.step(0, get, why) == Result::none);
        CHECK(q.problems().find("YEXP_EXIT_FAIL_WHEN: 'gx2_skip_g>0' never checked, no counter 'gx2_skip_g'") != std::string::npos);
        CHECK(q.problems().find("YEXP_EXIT_WHEN: 'late>=1'") != std::string::npos);
        CHECK(q.problems().find("'a>=1'") == std::string::npos);
        g["late"] = {0, false}, g["gx2_skip_g"] = {0, false};
        CHECK(q.step(1, get, why) == Result::none && q.problems().empty());
    }
    {  // the counting point pictures are counted from: the level's open, else the start
        CHECK(counting(nullptr, 0) && counting("", 0) && !counting("stage/map022", 0) && counting("stage/map022", 5));
    }
    std::printf(failed ? "test_goal: %d FAILED\n" : "test_goal: ok\n", failed);
    return failed ? 1 : 0;
}
