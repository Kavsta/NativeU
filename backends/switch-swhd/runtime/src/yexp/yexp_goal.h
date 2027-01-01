// SPDX-License-Identifier: MPL-2.0
// (goal stops) Goal-tied stops for unattended runs: a run ends as soon as its question is answered instead of at its time
// cap. Developer builds only; both words unset = nothing happens.
//   YEXP_EXIT_WHEN=<clause>[,<clause>...]        ALL true -> leave ("goal: met")
//   YEXP_EXIT_FAIL_WHEN=<clause>[,<clause>...]   ANY true -> leave ("goal: FAIL", status aborted:goal-fail)
//   clause: <counter><op><value>[@<after_s>]     op: >= > == != <= <
// @after_s and the counters count from the point YEXP_EXIT_AFTER_S counts from (the YEXP_EXIT_AFTER_FILE open, else the
// start); nothing is judged before it. Counters: level_swaps (game swaps since the route's "level" mark), shots (route and
// timed pictures asked for from that point on and written to the card), and any registered stats counter (gx2_skip_gs,
// gs_drawn, ...) as the count since that point. A counter that does not exist yet is never true; one that never appears
// (misspelt, or its unit never ran) or a word that does not parse is reported by problems() at the exit: "goal: BAD",
// status aborted:goal-bad. A test queue can check the same words statically. Host test:
// tools/swhdbase/test_goal.cpp.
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
    bool seen = false;  // its counter was there at least once
    uint64_t base = 0;
};
inline bool digit(char c) { return c >= '0' && c <= '9'; }
inline bool blank(char c) { return c == ' ' || c == '\t'; }
inline bool word_char(char c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && blank(s[a])) a++;
    while (b > a && blank(s[b - 1])) b--;
    return s.substr(a, b - a);
}
// the counting point: the first open of the YEXP_EXIT_AFTER_FILE (open_ns != 0), else the start
inline bool counting(const char* after_file, int64_t open_ns) { return !after_file || !*after_file || open_ns != 0; }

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
        c.text = trim(all.substr(i, j - i));
        const size_t o = c.text.find_first_of("<>=!");
        bool ok = o != std::string::npos && o > 0;
        size_t p = o;
        if (ok) {
            c.name = trim(c.text.substr(0, o));
            ok = !c.name.empty();
            for (const char ch : c.name) ok = ok && word_char(ch);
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
            while (blank(*v)) v++;
            char* end = nullptr;
            ok = digit(*v);
            if (ok) {
                c.value = strtoull(v, &end, 10);
                while (blank(*end)) end++;
                if (*end == '@') {
                    const char* t = end + 1;
                    while (blank(*t)) t++;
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
    std::string bad;  // the words that did not parse
    bool empty() const { return when.empty() && fail.empty(); }
    // one word of the environment; false: it did not parse (kept in bad, the list stays empty)
    bool load(const char* word, const char* text, std::vector<Clause>& out) {
        std::string err;
        if (parse(text, out, err)) return true;
        bad += (bad.empty() ? "" : "; ") + std::string(word) + ": " + err;
        return false;
    }
    // at the exit: what was never checked. "" = nothing
    std::string problems() const {
        std::string out = bad;
        if (!stepped) return out;  // left before the counting point: nothing to say about the counters
        for (const auto* list : {&fail, &when})
            for (const Clause& c : *list)
                if (!c.seen)
                    out += (out.empty() ? "" : "; ") + std::string(list == &fail ? "YEXP_EXIT_FAIL_WHEN" : "YEXP_EXIT_WHEN") +
                           ": '" + c.text + "' never checked, no counter '" + c.name + "'";
        return out;
    }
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
            c.seen = true;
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
