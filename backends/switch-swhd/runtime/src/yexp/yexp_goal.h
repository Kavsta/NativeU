// SPDX-License-Identifier: MPL-2.0
// (goal stops) Goal-tied stops for unattended runs: a run ends as soon as its question is answered instead of at its time
// cap. Developer builds only; both words unset = nothing happens.
//   YEXP_EXIT_WHEN=<clause>[,<clause>...]        ALL true -> leave ("goal: met")
//   YEXP_EXIT_FAIL_WHEN=<clause>[,<clause>...]   ANY true -> leave ("goal: FAIL")
//   clause: <counter><op><value>[@<after_s>]     op: >= > == != <= <
// @after_s and the counters count from the point YEXP_EXIT_AFTER_S counts from (the YEXP_EXIT_AFTER_FILE open, else the
// start); nothing is judged before it. Counters: level_swaps (game swaps since the route's "level" mark), shots (route and
// timed pictures written to the card), and any registered stats counter (gx2_skip_gs, gs_drawn, ...) as the count since
// that point. A counter that does not exist yet is never true. Host test: tools/swhdbase/test_goal.cpp.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace yexp::goal {

enum class Op : uint8_t { ge, gt, eq, ne, le, lt };
struct Clause {
    std::string name, text;
    Op op = Op::ge;
    uint64_t value = 0;
    double after_s = 0;
    bool based = false;
    uint64_t base = 0;
};
inline bool digit(char c) { return c >= '0' && c <= '9'; }

// false: a bad clause (err says which); out is then empty (a typo must not turn into "exit at once")
inline bool parse(const char* s, std::vector<Clause>& out, std::string& err) {
    out.clear();
    if (!s || !*s) return true;
    const std::string all = s;
    size_t i = 0;
    while (i <= all.size()) {
        size_t j = all.find(',', i);
        if (j == std::string::npos) j = all.size();
        Clause c;
        c.text = all.substr(i, j - i);
        const size_t o = c.text.find_first_of("<>=!");
        bool ok = o != std::string::npos && o > 0;
        size_t p = o;
        if (ok) {
            c.name = c.text.substr(0, o);
            const char a = c.text[o], b = o + 1 < c.text.size() ? c.text[o + 1] : 0;
            p = o + (b == '=' ? 2 : 1);
            if (a == '>') c.op = b == '=' ? Op::ge : Op::gt;
            else if (a == '<') c.op = b == '=' ? Op::le : Op::lt;
            else if (a == '=' && b == '=') c.op = Op::eq;
            else if (a == '!' && b == '=') c.op = Op::ne;
            else ok = false;
        }
        if (ok) {
            const char* v = c.text.c_str() + p;
            char* end = nullptr;
            ok = digit(*v);
            if (ok) {
                c.value = strtoull(v, &end, 10);
                if (*end == '@') {
                    const char* t = end + 1;
                    ok = digit(*t);
                    if (ok) c.after_s = strtod(t, &end);
                }
                ok = ok && *end == 0;
            }
        }
        if (!ok) {
            err = "bad clause '" + c.text + "'";
            out.clear();
            return false;
        }
        out.push_back(c);
        i = j + 1;
    }
    return true;
}

inline bool compare(uint64_t v, Op op, uint64_t want) {
    switch (op) {
    case Op::ge: return v >= want;
    case Op::gt: return v > want;
    case Op::eq: return v == want;
    case Op::ne: return v != want;
    case Op::le: return v <= want;
    case Op::lt: return v < want;
    }
    return false;
}

enum class Result : uint8_t { none, met, fail };
struct Goal {
    std::vector<Clause> when, fail;
    bool stepped = false;
    bool empty() const { return when.empty() && fail.empty(); }
    // now_s: seconds since the counting point (< 0: not there yet). get(name, value&, relative&) -> false: no such
    // counter yet; relative = the value already counts from the point (level_swaps, shots). why: the clauses + values.
    template <class Get>
    Result step(double now_s, Get get, std::string& why) {
        if (now_s < 0 || empty()) return Result::none;
        const bool first = !stepped;
        stepped = true;
        const auto read = [&](Clause& c, uint64_t& v) {
            bool relative = false;
            if (!get(c.name, v, relative)) return false;
            if (!relative) {
                // a counter first seen after the point was registered after it: it has counted from 0
                if (!c.based) c.base = first ? v : 0, c.based = true;
                v = v >= c.base ? v - c.base : 0;
            }
            return true;
        };
        const auto said = [](const Clause& c, uint64_t v) { return c.text + " (" + c.name + "=" + std::to_string(v) + ")"; };
        std::string failed, met;
        for (Clause& c : fail) {
            uint64_t v = 0;
            if (read(c, v) && now_s >= c.after_s && compare(v, c.op, c.value)) failed += (failed.empty() ? "" : " ") + said(c, v);
        }
        bool all = !when.empty();
        for (Clause& c : when) {
            uint64_t v = 0;
            const bool here = read(c, v);  // (every clause is read each step: the baselines are taken together)
            if (here && now_s >= c.after_s && compare(v, c.op, c.value)) met += (met.empty() ? "" : " ") + said(c, v);
            else all = false;
        }
        if (!failed.empty()) return why = failed, Result::fail;
        if (all) return why = met, Result::met;
        return Result::none;
    }
};

}  // namespace yexp::goal
