// featlog: feature registry (runtime/feat_registry.h) on synthetic environments: precedence and source of each
// layer, decisions (ON / OFF / IGNORED / UNUSED / ON-UNUSED / PENDING), evidence lines, summary counts; and the
// process hook (getenv/setenv go through the registry on this host).
#include "runtime/feat_registry.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace feat = nwii::runtime::feat;

static int fails = 0;
static void req(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        ++fails;
    }
}

namespace {
// A fake environment whose setenv/getenv report to a local registry, like the hooks do.
struct Env {
    feat::Registry& reg;
    std::map<std::string, std::string> vars;
    const char* raw(const char* k) const {
        auto it = vars.find(k);
        return it == vars.end() ? nullptr : it->second.c_str();
    }
    const char* get(const char* k) {  // hooked getenv
        reg.note_read(k);
        return raw(k);
    }
    void set(const char* k, const char* v, int overwrite) {  // hooked setenv
        const char* prev = raw(k);
        std::string p = prev ? prev : "";
        reg.note_set(k, v, prev ? p.c_str() : nullptr, overwrite);
        if (prev == nullptr || overwrite) vars[k] = v;
    }
    std::vector<std::string> names() const {
        std::vector<std::string> n;
        for (const auto& [k, v] : vars) n.push_back(k);
        return n;
    }
    auto getter() {
        return [this](const char* k) { return raw(k); };
    }
};
const feat::Registry::Row* find(const std::vector<feat::Registry::Row>& rows, const char* name) {
    for (const auto& r : rows)
        if (r.name == name) return &r;
    return nullptr;
}
bool has_line(const std::vector<std::string>& lines, const std::string& part) {
    for (const auto& l : lines)
        if (l.find(part) != std::string::npos) return true;
    return false;
}
}  // namespace

static void test_decide() {
    feat::Facts f;
    req(feat::decide(f) == feat::Decision::off, "unset, unread = OFF");
    f.present = true;
    req(feat::decide(f) == feat::Decision::pending, "set, unread, boot pass = PENDING");
    f.final_pass = true;
    req(feat::decide(f) == feat::Decision::unused, "set, unread, final = UNUSED");
    f.read = true;
    f.raw = "0";
    req(feat::decide(f) == feat::Decision::off, "=0 read = OFF");
    f.raw = "draw";
    req(feat::decide(f) == feat::Decision::on, "non-boolean value = ON");
    f.primary = 1;
    req(feat::decide(f) == feat::Decision::on_unused, "ON with primary evidence 0 at final = ON-UNUSED");
    f.primary_sum = 3;
    req(feat::decide(f) == feat::Decision::on, "evidence > 0 = ON");
    f.ignored = true;
    req(feat::decide(f) == feat::Decision::ignored, "refused wins over ON");
    f = {};
    f.read = true;
    f.raw = nullptr;
    req(feat::decide(f) == feat::Decision::off, "read but unset = OFF (code default)");
    for (const char* off : {"", "0", "off", "false", "no"}) req(!feat::value_on(off), "falsy values");
    for (const char* on : {"1", "2", "verify", "768", "draw"}) req(feat::value_on(on), "truthy values");
}

// NX layering: base env.txt (overwrite) < folder env.txt (overwrite) < profile (overwrite) < env_defaults (unset only)
// < NWIIU_PROFILE game rows (unset only).
static void test_layers() {
    auto reg = std::make_unique<feat::Registry>();
    Env env{*reg, {}};
    {
        reg->set_source(feat::Source::base);
        env.set("NWIIU_GX2_GATE", "own", 1);
        env.set("NWIIU_MUTE", "1", 1);
        env.set("NWIIU_NX_LOAD_BOOST", "2", 1);
        env.set("NWIIU_NX_PAK", "1", 1);
        reg->set_source(feat::Source::folder);
        env.set("NWIIU_GX2_GATE", "draw", 1);
        env.set("NWIIU_SO_FAST", "1", 1);
        env.set("NWIIU_NX_GPU_MHZ", "768", 1);
        env.set("NWIIU_TYPO_WORD", "1", 1);
        reg->set_source(feat::Source::profile);
        env.set("NWIIU_MUTE", "0", 1);
        reg->set_source(feat::Source::defaults);
        env.set("NWIIU_MUTE", "1", 0);       // loses: already set
        env.set("NWIIU_NX_AUDIO", "1", 0);   // wins: unset
        reg->set_source(feat::Source::game);
        env.set("NWIIU_SO_SPEC", "1", 0);
        env.set("NWIIU_SO_FAST", "0", 0);    // loses to the folder
        reg->set_source(feat::Source::none);
        env.set("NWIIU_GMEM_FAST", "1", 0);  // code-derived
    }
    auto get = env.getter();
    auto names = env.names();
    // boot pass: nothing read yet
    auto rows = reg->rows(get, names, false);
    const auto* gate = find(rows, "NWIIU_GX2_GATE");
    req(gate && gate->src == feat::Source::folder && gate->value == "draw", "folder overrides base");
    req(gate && gate->over.find("overrode base=own") != std::string::npos, "override of base recorded");
    req(gate && gate->dec == feat::Decision::pending, "unread at boot = PENDING");
    const auto* mute = find(rows, "NWIIU_MUTE");
    req(mute && mute->src == feat::Source::profile && mute->value == "0", "profile overrides base");
    req(mute && mute->over.find("defaults wanted 1, kept") != std::string::npos, "unset-only loser recorded");
    const auto* audio = find(rows, "NWIIU_NX_AUDIO");
    req(audio && audio->src == feat::Source::defaults, "defaults fill unset words");
    const auto* spec = find(rows, "NWIIU_SO_SPEC");
    req(spec && spec->src == feat::Source::game, "game profile row source");
    const auto* fast = find(rows, "NWIIU_SO_FAST");
    req(fast && fast->src == feat::Source::folder && fast->value == "1", "game row does not beat the folder");
    req(fast && fast->over.find("game wanted 0, kept") != std::string::npos, "game loser recorded");
    const auto* gm = find(rows, "NWIIU_GMEM_FAST");
    req(gm && gm->src == feat::Source::runtime, "setenv outside a loader = runtime");

    // the runtime reads some words
    env.get("NWIIU_GX2_GATE");
    env.get("NWIIU_MUTE");
    env.get("NWIIU_SO_FAST");
    env.get("NWIIU_SO_FAST");
    env.get("NWIIU_SO_SPEC");
    env.get("NWIIU_NX_PAK");
    env.get("NWIIU_NX_GPU_MHZ");
    env.get("NWIIU_NX_LOAD_BOOST");
    env.get("NWIIU_NX_AUDIO");
    env.get("NWIIU_RENDER_BOUND_UNSET");  // read, never set: code default
    {
        reg->quiet(1);  // a log loop looks at a word without using it
        env.get("NWIIU_TYPO_WORD");
        reg->quiet(-1);
    }
    reg->ignore("NWIIU_NX_GPU_MHZ", "needs charger (chg=0)");
    reg->use(feat::so_spec_jobs, 12);
    reg->use(feat::pak_open);
    reg->detail("NWIIU_NX_GPU_MHZ", "target=768 read=460");

    rows = reg->rows(get, names, true);
    req(find(rows, "NWIIU_GX2_GATE")->dec == feat::Decision::on, "read + value = ON");
    req(find(rows, "NWIIU_SO_FAST")->reads == 2, "reads counted");
    req(find(rows, "NWIIU_SO_FAST")->dec == feat::Decision::on_unused, "SO_FAST on, 0 jobs = ON-UNUSED");
    req(find(rows, "NWIIU_SO_SPEC")->dec == feat::Decision::on, "SO_SPEC with jobs = ON");
    req(find(rows, "NWIIU_NX_PAK")->dec == feat::Decision::on_unused, "pack opened but 0 hits = ON-UNUSED");
    req(find(rows, "NWIIU_MUTE")->dec == feat::Decision::off, "MUTE=0 = OFF");
    req(find(rows, "NWIIU_NX_GPU_MHZ")->dec == feat::Decision::ignored, "refused = IGNORED");
    req(find(rows, "NWIIU_TYPO_WORD")->dec == feat::Decision::unused, "quiet look does not count: UNUSED");
    req(find(rows, "NWIIU_GMEM_FAST")->dec == feat::Decision::unused, "set by code, never read = UNUSED");

    const auto table = reg->table(get, names, true);
    req(has_line(table, "nxfeat: NWIIU_GX2_GATE=draw src=folder dec=ON reads=1 over=\"overrode base=own\""),
        "table line with source, decision and override");
    req(has_line(table, "nxfeat: NWIIU_NX_GPU_MHZ=768 src=folder dec=IGNORED reads=1 why=\"needs charger (chg=0)\" "
                        "use=0/beats_at_target detail=\"target=768 read=460\""),
        "IGNORED line with reason, evidence and detail");
    req(has_line(table, "nxfeat: NWIIU_SO_SPEC=1 src=game dec=ON reads=1 use=12/jobs,0/verify_diffs"),
        "evidence on the table line");
    req(has_line(table, "nxfeat: NWIIU_NX_TIMED_PARK=- src=default dec=OFF reads=0 use=0/waits"),
        "evidence words listed even when unset");
    req(has_line(table, "nxfeat-default: 1 words read unset (code default): RENDER_BOUND_UNSET"),
        "unset read words on the default line");
    req(!has_line(reg->table(get, names, false), "nxfeat-default"), "no default line at boot");

    const auto uses = reg->uses(get, false);
    req(has_line(uses, "nxfeat-use: NWIIU_SO_FAST 0 jobs ON-UNUSED"), "ON-UNUSED use line");
    req(has_line(uses, "nxfeat-use: NWIIU_SO_SPEC 12 jobs"), "use line with count");
    req(!has_line(uses, "NWIIU_SO_SPEC 12 jobs ON-UNUSED"), "counted word not flagged");
    req(has_line(uses, "nxfeat-use: NWIIU_NX_PAK 0 hits ON-UNUSED"), "pack hits 0 flagged");
    req(!has_line(uses, "NWIIU_NX_TIMED_PARK"), "off word without counts not on use lines");
    auto beat = reg->uses(get, true);
    req(beat.size() == 2 && has_line(beat, "NWIIU_SO_SPEC 12 jobs") && has_line(beat, "NWIIU_NX_PAK 1 opened"),
        "beat: counters that moved");
    req(reg->uses(get, true).empty(), "beat: nothing moved, no lines");
    reg->use(feat::timed_park_waits, 5);
    beat = reg->uses(get, true);
    req(beat.size() == 1 && has_line(beat, "nxfeat-use: NWIIU_NX_TIMED_PARK 5 waits (word unset)"),
        "beat: counts of an unset word are shown with the word state");

    const std::string sum = reg->summary(get, names, true, "exit");
    // listed: set words (11) + evidence words not set
    req(sum.find("nxfeat-summary: pass=exit ") == 0, "summary prefix");
    req(sum.find(" ignored=1 ") != std::string::npos, "summary ignored count");
    req(sum.find(" unused=2 ") != std::string::npos, "summary unused count (typo + code-set)");
    req(sum.find(" on_unused=2 ") != std::string::npos, "summary on_unused count (SO_FAST + NX_PAK)");
    req(sum.find(" default_read=1") != std::string::npos, "summary default_read");
    req(sum.find("| IGNORED: NX_GPU_MHZ") != std::string::npos, "summary names refused words");
    req(sum.find("| UNUSED: GMEM_FAST,TYPO_WORD") != std::string::npos, "summary names unused words");
    req(sum.find("| ON-UNUSED: NX_PAK,SO_FAST") != std::string::npos, "summary names on-unused words");

    reg->ignore("NWIIU_NX_GPU_MHZ", nullptr);
    reg->use(feat::gpu_reached);
    req(find(reg->rows(get, names, true), "NWIIU_NX_GPU_MHZ")->dec == feat::Decision::on, "refusal cleared: ON");
}

static void test_limits() {
    auto reg = std::make_unique<feat::Registry>();
    reg->note_read("PATH");
    reg->note_set("HOME", "/x", nullptr, 1);
    auto none = [](const char*) -> const char* { return nullptr; };
    const auto rows = reg->rows(none, {}, true);
    for (const auto& r : rows) req(r.name.rfind("NWIIU_", 0) == 0, "only NWIIU_ words tracked");
    std::string long_name = "NWIIU_" + std::string(100, 'A');
    reg->note_read(long_name.c_str());  // too long: dropped, no crash
    for (int i = 0; i < 3000; ++i) reg->note_read(("NWIIU_FILL_" + std::to_string(i)).c_str());  // table full: no crash
    req(true, "full table survives");
}

// Many threads read while reports run: counts stay exact, nothing deadlocks (the lock never allocates).
static void test_threads() {
    auto reg = std::make_unique<feat::Registry>();
    auto none = [](const char*) -> const char* { return nullptr; };
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; ++t)
        ts.emplace_back([&reg, t] {
            for (int i = 0; i < 20000; ++i) {
                reg->note_read("NWIIU_HOT");
                if (i % 1000 == 0) reg->note_set("NWIIU_SET", std::to_string(t).c_str(), "x", 1);
            }
        });
    for (int i = 0; i < 20; ++i) (void)reg->table(none, {}, true);
    for (auto& t : ts) t.join();
    for (const auto& r : reg->rows(none, {}, true))
        if (r.name == "NWIIU_HOT") req(r.reads == 80000, "concurrent reads all counted");
}

// The process hook: on this host getenv/setenv of NWIIU_ words reach feat::global().
static void test_hook() {
    if (!feat::hook_live()) {
        std::fprintf(stderr, "note: getenv hook not linked on this host\n");
        req(false, "hook live on the host build");
        return;
    }
    {
        feat::SourceScope s(feat::Source::folder);
        setenv("NWIIU_FEATTEST_ON", "1", 1);
    }
    setenv("NWIIU_FEATTEST_UNREAD", "1", 1);
    req(std::getenv("NWIIU_FEATTEST_ON") != nullptr, "getenv still returns the value");
    { feat::QuietScope q; (void)std::getenv("NWIIU_FEATTEST_UNREAD"); }
    feat::ignore("NWIIU_FEATTEST_ON", nullptr);
    auto get = [](const char* k) { return feat::real_getenv(k); };
    const auto names = feat::env_names();
    bool seen = false;
    for (const auto& n : names) seen |= n == "NWIIU_FEATTEST_ON";
    req(seen, "env_names walks the environment");
    const auto rows = feat::global().rows(get, names, true);
    const auto* on = find(rows, "NWIIU_FEATTEST_ON");
    req(on && on->reads >= 1 && on->src == feat::Source::folder && on->dec == feat::Decision::on,
        "hooked read + setenv source recorded");
    const auto* un = find(rows, "NWIIU_FEATTEST_UNREAD");
    req(un && un->dec == feat::Decision::unused && un->src == feat::Source::runtime, "hooked unread word = UNUSED");
    std::vector<std::string> lines;
    static std::vector<std::string>* sink;
    sink = &lines;
    feat::report(+[](const char* l) { sink->push_back(l); }, "exit", true);
    req(has_line(lines, "nxfeat: NWIIU_FEATTEST_ON=1 src=folder dec=ON"), "report prints the table");
    req(has_line(lines, "nxfeat-summary: pass=exit"), "report prints the summary");
}

int main() {
    test_decide();
    test_layers();
    test_limits();
    test_threads();
    test_hook();
    if (fails == 0) std::printf("feat_registry_test: ok\n");
    return fails == 0 ? 0 : 1;
}
