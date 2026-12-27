// nxresolve1: the resolve-ahead ticket protocol (runtime/render_resolve.h) on a model of the render ring.
//   unit         parsers, single-thread helper_step outcomes, window line
//   model        producer + render thread + helper threads, many schedules: every ahead command resolved exactly
//                once, in ticket order, before its S2; barriers run whole with the helper stopped before them;
//                the helper never runs more than `lead` ahead; S1 state is only touched under the baton.
//   stress       the model with tiny leads and no delays (run under TSan in the NWIIU_TSAN build / the _tsan target)
//   stress_racy  negative control: the render thread touches S1 state without the baton on ahead commands. TSan
//                must report it (render_resolve_stress_racy_tsan_test); without TSan it is not run.
#include "runtime/render_resolve.h"

#include <atomic>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "test_support.h"

using namespace nwii::runtime::resolve;

namespace {

double field(const std::string& line, const std::string& name) {
    const auto at = line.find(" " + name + "=");
    test::require(at != std::string::npos, "field present: " + name);
    return std::stod(line.substr(at + name.size() + 2));
}

// The ring: tickets 1..n, each ahead or barrier. Result slots indexed by ticket % lead (as the renderer's).
struct Model {
    std::vector<Kind> kinds;
    std::atomic<uint64_t> head{0}, tail{0};
    std::atomic<bool> failed_flag{false};
    uint32_t lead;
    // S1 state: plain (non-atomic) members, owned by the baton. TSan reports any unguarded access.
    uint64_t s1_last{0};        // last ticket S1 ran for
    uint64_t s1_sum{0};         // mutated by barriers too (S2 housekeeping on S1 state)
    std::vector<uint64_t> slot;  // result of ticket t in slot[t % lead]: t * 7 + 1
    std::vector<uint32_t> times;  // how often S1 ran per ticket (index t)
    std::atomic<uint64_t> helper_runs{0}, order_errors{0}, lead_errors{0};
    std::atomic<int> helper_delay_us{0};

    Model(size_t n, uint32_t lead_, uint32_t seed, int barrier_pct) : kinds(n + 1), lead(lead_), slot(lead_), times(n + 1) {
        std::mt19937 rng(seed);
        for (size_t t = 1; t <= n; ++t) kinds[t] = static_cast<int>(rng() % 100) < barrier_pct ? Kind::barrier : Kind::ahead;
    }
    size_t n() const { return kinds.size() - 1; }

    // Source interface (helper side)
    uint64_t submitted() const { return head.load(std::memory_order_seq_cst); }
    uint64_t completed() const { return tail.load(std::memory_order_seq_cst); }
    bool failed() const { return failed_flag.load(std::memory_order_acquire); }
    Kind kind(uint64_t t) const { return kinds[t]; }
    void resolve(uint64_t t) {  // under the baton
        if (t != s1_last + 1) order_errors.fetch_add(1);
        if (t > completed() + lead) lead_errors.fetch_add(1);
        s1_last = t;
        ++times[t];
        s1_sum += t;
        slot[t % lead] = t * 7 + 1;
    }
};

struct HelperSource {
    Model& m;
    uint64_t submitted() const { return m.submitted(); }
    uint64_t completed() const { return m.completed(); }
    bool failed() const { return m.failed(); }
    Kind kind(uint64_t t) const { return m.kind(t); }
    void resolve(uint64_t t) {
        if (const int d = m.helper_delay_us.load(std::memory_order_relaxed); d > 0)
            std::this_thread::sleep_for(std::chrono::microseconds(d));
        m.resolve(t);
        m.helper_runs.fetch_add(1);
    }
};

struct Schedule {
    const char* name;
    uint32_t lead;
    int barrier_pct;
    int producer_burst;   // commands per burst (0 = all at once)
    int producer_gap_us;  // pause between bursts
    int helper_delay_us;  // per S1 on the helper (starved helper)
    int s2_delay_us;      // per command on the render thread (helper ahead)
    bool helper;          // false = no helper thread (render thread resolves everything)
    bool racy;            // negative control: S2 reads S1 state without the baton
};

volatile uint64_t g_sink;  // keeps the control's unguarded reads in the binary

struct Outcome {
    uint64_t helper{}, self{}, pass{};
};

Outcome run(const Schedule& s, size_t n, uint32_t seed) {
    Model m(n, s.lead, seed, s.barrier_pct);
    m.helper_delay_us = s.helper_delay_us;
    Coordinator c(s.lead);
    HelperSource src{m};
    std::thread helper;
    if (s.helper) helper = std::thread([&] { helper_loop(c, src, std::chrono::microseconds(500)); });
    std::thread producer([&] {
        std::mt19937 rng(seed * 31 + 7);
        uint64_t t = 0;
        while (t < n) {
            const uint64_t burst = s.producer_burst == 0 ? n : 1 + rng() % s.producer_burst;
            for (uint64_t i = 0; i < burst && t < n; ++i) {
                while (t + 1 > m.completed() + 1024) std::this_thread::yield();  // ring capacity
                m.head.store(++t, std::memory_order_seq_cst);
                c.kick();
            }
            if (s.producer_gap_us) std::this_thread::sleep_for(std::chrono::microseconds(s.producer_gap_us));
        }
    });
    Outcome out;
    for (uint64_t t = 1; t <= n; ++t) {
        while (m.submitted() < t) std::this_thread::yield();
        if (m.kinds[t] == Kind::barrier) {
            S2Baton b(c);
            test::require(c.resolved() == t - 1, "a barrier finds every earlier ticket resolved");
            m.s1_sum ^= 0x9e3779b97f4a7c15ull;  // S2 work on S1 state (invalidates, swap housekeeping)
            m.s1_last = t;
            c.mark(t);
            ++out.pass;
            ++c.counters().pass;
        } else {
            uint64_t result = 0;
            {
                S2Baton b(c);
                if (c.resolved() < t) {
                    test::require(c.resolved() == t - 1, "S2 resolves only the next ticket");
                    m.resolve(t);
                    c.mark(t);
                    ++out.self;
                    ++c.counters().self;
                } else {
                    ++out.helper;
                }
                if (!s.racy) result = m.slot[t % m.lead];
            }
            // S2 proper (no baton): uses the stored result only
            if (s.racy) {
                result = m.slot[t % m.lead];  // BUG on purpose: unguarded read of a slot S1 may be writing
                g_sink = g_sink + m.s1_sum;   // BUG on purpose: unguarded read of S1 state
            }
            test::require(result == t * 7 + 1, std::string(s.name) + ": S2 sees the result of its own ticket");
        }
        if (s.s2_delay_us) std::this_thread::sleep_for(std::chrono::microseconds(s.s2_delay_us));
        m.tail.store(t, std::memory_order_seq_cst);
        c.kick();
    }
    producer.join();
    c.stop();
    if (helper.joinable()) helper.join();
    for (uint64_t t = 1; t <= n; ++t)
        if (m.kinds[t] == Kind::ahead)
            test::require(m.times[t] == 1, std::string(s.name) + ": every ahead command resolved exactly once");
    test::require(m.order_errors == 0, std::string(s.name) + ": S1 in ticket order");
    test::require(m.lead_errors == 0, std::string(s.name) + ": helper within lead");
    test::require(out.helper == m.helper_runs.load(), std::string(s.name) + ": helper count matches");
    test::require(c.counters().helper == m.helper_runs.load(), std::string(s.name) + ": counter helper");
    if (!s.helper) test::require(out.helper == 0, std::string(s.name) + ": no helper, no helper results");
    return out;
}

const std::vector<Schedule>& schedules() {
    static const std::vector<Schedule> all = {
        {"no-helper", 32, 5, 8, 0, 0, 0, false, false},
        {"helper-ahead", 32, 5, 0, 0, 0, 20, true, false},     // everything queued, slow S2: helper leads
        {"helper-starved", 32, 5, 4, 50, 300, 0, true, false},  // helper slower than S2: S2 resolves most itself
        {"interleaved", 8, 10, 3, 20, 5, 5, true, false},
        {"lead-2", 2, 5, 0, 0, 0, 10, true, false},
        {"barriers-heavy", 16, 60, 4, 10, 0, 2, true, false},
        {"no-barriers", 64, 0, 16, 5, 0, 3, true, false},
    };
    return all;
}

void unit() {
    test::require(parse_mode("1") == Mode::on && parse_mode("verify") == Mode::verify, "modes");
    for (const char* v : {static_cast<const char*>(nullptr), "", "0", "2", "profile", "on", "Verify", "1 "})
        test::require(parse_mode(v) == Mode::off, "every other value is off");
    test::require(parse_lead(nullptr) == 32 && parse_lead("") == 32 && parse_lead("x") == 32 && parse_lead("1") == 32,
                  "lead default");
    test::require(parse_lead("2") == 2 && parse_lead("3") == 4 && parse_lead("64") == 64 && parse_lead("1000") == 256,
                  "lead rounds up to a power of two, at most 256");

    // helper_step outcomes on a hand-driven model
    Model m(6, 2, 1, 0);
    m.kinds[3] = Kind::barrier;
    Coordinator c(2);
    HelperSource src{m};
    test::require(helper_step(c, src) == Step::idle_empty, "nothing queued");
    m.head = 6;
    test::require(helper_step(c, src) == Step::resolved && c.resolved() == 1, "resolves 1");
    test::require(helper_step(c, src) == Step::resolved && c.resolved() == 2, "resolves 2 (lead 2: 2 <= 0 + 2)");
    test::require(helper_step(c, src) == Step::idle_lead, "3 > completed 0 + lead 2");
    m.tail = 1;
    test::require(helper_step(c, src) == Step::wait_barrier && c.resolved() == 2, "3 is a barrier: wait");
    {
        std::lock_guard l(c.baton());
        c.mark(3);  // the render thread ran it
    }
    m.tail = 3;
    test::require(helper_step(c, src) == Step::resolved && c.resolved() == 4, "past the barrier");
    m.failed_flag = true;
    test::require(helper_step(c, src) == Step::stopped, "failed ring stops the helper");
    m.failed_flag = false;
    c.stop();
    test::require(helper_step(c, src) == Step::stopped, "stop");

    // window line
    Counters k;
    k.helper = 300 * 400;
    k.self = 300 * 85;
    k.pass = 300 * 5;
    k.lead_sum = k.helper * 6;
    k.lead_max = 31;
    k.s1_ns = 300ull * 25 * 1000000;
    k.s1_self_ns = 300ull * 5 * 1000000;
    k.bad = 0;
    const std::string line = window_line(900, Mode::on, 300 * 490, 300 * 485, 300ull * 80 * 1000000, 70.5, 98.0, k);
    test::require(line.rfind("resolve: swap=900 mode=1 ", 0) == 0, "line head: " + line);
    test::require(field(line, "helper/f") == 400 && field(line, "self/f") == 85 && field(line, "pass/f") == 5,
                  "per-frame counts");
    test::require(field(line, "lead_avg") == 6 && field(line, "lead_max") == 31, "lead");
    test::require(field(line, "s1_ms/f") == 25 && field(line, "s1_self_ms/f") == 5 && field(line, "s2_ms/f") == 75,
                  "S1 / S2 split");
    test::require(field(line, "render_ms/f") == 70.5 && field(line, "main_ms/f") == 98, "thread CPU passed through");
    test::require(k.helper == 0 && k.self == 0, "window resets");
    k.bad = 3;
    const std::string l2 = window_line(1200, Mode::verify, 0, 0, 0, -1, -1, k);
    test::require(field(l2, "bad") == 3 && k.bad == 3, "bad is a running total");

    // nxresolves2: NWIIU_NX_RESOLVE_S2 parser
    {
        const auto same = [](const S2Config& c, bool uni, bool desc, bool so, bool verify, bool profile) {
            return c.uni == uni && c.desc == desc && c.so == so && c.verify == verify && c.profile == profile;
        };
        test::require(!parse_s2(nullptr).on() && !parse_s2("").on() && !parse_s2("0").on() && !parse_s2("x").on(),
                      "s2 off by default / unknown");
        test::require(same(parse_s2("uni"), true, false, false, false, false), "s2 uni");
        test::require(same(parse_s2("desc,uni"), true, true, false, false, false), "s2 desc,uni");
        test::require(same(parse_s2("so,desc,uni|verify"), true, true, true, true, false), "s2 list|verify");
        test::require(same(parse_s2("verify"), true, true, false, true, false), "s2 verify alone = all built parts");
        test::require(same(parse_s2("uni|verify"), true, false, false, true, false), "s2 uni|verify only uni");
        test::require(same(parse_s2("profile"), false, false, false, false, true) && !parse_s2("profile").parts(),
                      "s2 profile = counters only");
        test::require(same(parse_s2("all,profile"), true, true, false, false, true), "s2 all,profile");
        test::require(s2_name(parse_s2("desc|uni|verify")) == "uni,desc,verify" && s2_name(S2Config{}) == "off",
                      "s2 name");
        S2Counters c;
        c.r_tex_ns = 300ull * 4 * 1000000;
        c.r_uni_ns = 300ull * 6 * 1000000;
        c.h_uni = 300 * 420;
        c.r_uni_used = 300 * 400;
        c.bad = 2;
        const std::string prof = s2_line(parse_s2("all,profile"), c);
        test::require(prof.rfind(" s2=uni,desc,profile ", 0) == 0, "s2 line head: " + prof);
        test::require(field(prof, "s2_tex_ms/f") == 4 && field(prof, "s2_uni_ms/f") == 6 &&
                          field(prof, "s2h_uni/f") == 420 && field(prof, "s2_uni_used/f") == 400 &&
                          field(prof, "s2bad") == 2,
                      "s2 line fields");
        test::require(c.h_uni == 0 && c.r_uni_ns == 0 && c.bad == 2, "s2 window resets, s2bad running");
        const std::string plain = s2_line(parse_s2("uni"), c);
        test::require(plain.find("s2_tex_ms/f") == std::string::npos && plain.find("s2bad=2") != std::string::npos,
                      "clock fields only with profile");
    }
    // nxresolves2: SpanMemo against a std::map model
    {
        SpanMemo m;
        const uint8_t buf[64]{};
        test::require(m.size() == 0, "memo empty");
        const uint8_t* p = buf;
        test::require(!m.find(0x1000, 0x88, p) && p == buf, "miss leaves p");
        test::require(m.put(0x1000, 0x88, buf + 1) && m.put(0x1000, 0x9C, buf + 2) && m.put(0x2000, 8, nullptr),
                      "put");
        test::require(!m.put(0x1000, 0x88, buf + 9), "duplicate key: first value stays");
        test::require(m.find(0x1000, 0x88, p) && p == buf + 1 && m.find(0x1000, 0x9C, p) && p == buf + 2, "find");
        test::require(m.find(0x2000, 8, p) && p == nullptr, "a known miss (not captured) is a hit with null");
        test::require(!m.find(0x2000, 12, p) && !m.find(0x2004, 8, p), "size and address are both key");
        m.clear();
        test::require(m.size() == 0 && !m.find(0x1000, 0x88, p), "clear");
        std::mt19937 rng(7);
        for (int round = 0; round < 200; ++round) {
            m.clear();
            std::map<std::pair<uint32_t, uint32_t>, const uint8_t*> model;
            const int n = static_cast<int>(rng() % 80);
            for (int i = 0; i < n; ++i) {
                const uint32_t a = (rng() % 64) * 0x40, sz = (rng() & 1) ? 0x88 : 8;
                const uint8_t* v = buf + (rng() % 64);
                const bool ok = m.put(a, sz, v);
                const bool fresh = model.find({a, sz}) == model.end();
                if (fresh && model.size() < SpanMemo::kMax) {
                    test::require(ok, "put fits");
                    model[{a, sz}] = v;
                } else {
                    test::require(!ok, "put refused (dup or full)");
                }
            }
            test::require(m.size() == model.size(), "memo size = model");
            for (uint32_t a = 0; a < 64 * 0x40; a += 0x40)
                for (const uint32_t sz : {0x88u, 8u}) {
                    const auto it = model.find({a, sz});
                    const uint8_t* q = nullptr;
                    test::require(m.find(a, sz, q) == (it != model.end()) && (it == model.end() || q == it->second),
                                  "memo find = model");
                }
            size_t seen = 0;
            m.each([&](uint32_t a, uint32_t sz, const uint8_t* v) {
                ++seen;
                test::require(model.at({a, sz}) == v, "each = model");
            });
            test::require(seen == model.size(), "each visits every entry");
        }
    }
    std::puts("unit ok");
}

void model(size_t n, int rounds) {
    for (int r = 0; r < rounds; ++r) {
        for (const auto& s : schedules()) {
            const Outcome o = run(s, n, 1234 + r);
            std::printf("%-15s round=%d helper=%llu self=%llu pass=%llu\n", s.name, r,
                        static_cast<unsigned long long>(o.helper), static_cast<unsigned long long>(o.self),
                        static_cast<unsigned long long>(o.pass));
            if (std::string(s.name) == "helper-ahead")
                test::require(o.helper > o.self, "helper-ahead: most draws resolved by the helper");
        }
    }
    std::puts("model ok");
}

void stress(bool racy) {
    const Schedule s{racy ? "stress-racy" : "stress", 4, 7, 6, 0, 0, 0, true, racy};
    for (int r = 0; r < (racy ? 4 : 12); ++r) run(s, 20000, 99 + r);
    std::puts(racy ? "stress_racy finished (only a TSan report makes the control pass)" : "stress ok");
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "all";
    if (mode == "unit" || mode == "all") unit();
    if (mode == "model" || mode == "all") model(3000, 2);
    if (mode == "stress" || mode == "all") stress(false);
    if (mode == "stress_racy") stress(true);
    return 0;
}
