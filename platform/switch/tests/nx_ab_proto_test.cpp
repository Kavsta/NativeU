// nxabwifi: command parsing, window stats, W line round trip, tick ring, DNS / LAN / preflight rules (nx/ab_proto.h).
#undef NDEBUG
#include "nx/ab_proto.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}
static bool near(double a, double b) { return std::fabs(a - b) < 1e-6; }

int main() {
    using namespace nwii::nx::ab;
    // commands
    require(parse_cmd("HELLO").op == Op::hello && parse_cmd("HELLO\r\n").op == Op::hello, "HELLO (+CRLF)");
    require(parse_cmd("WORDS").op == Op::words && parse_cmd("QUIT\n").op == Op::quit, "WORDS, QUIT");
    {
        const Cmd c = parse_cmd("SET NWIIU_NX_CORE3 cafe2\n");
        require(c.op == Op::set && c.a == "NWIIU_NX_CORE3" && c.b == "cafe2", "SET word value");
        const Cmd d = parse_cmd("ARM  B2 ");
        require(d.op == Op::arm && d.a == "B2", "ARM name, extra spaces");
    }
    require(parse_cmd("SET X").op == Op::bad && parse_cmd("SET A B C").op == Op::bad, "SET arity");
    require(parse_cmd("ARM").op == Op::bad && parse_cmd("hello").op == Op::bad && parse_cmd("").op == Op::bad, "bad forms");
    require(parse_cmd(nullptr).op == Op::bad, "null line");
    require(parse_cmd("ARM a\x01").op == Op::bad, "control chars refused");
    require(parse_cmd(std::string(300, 'A').c_str()).op == Op::bad, "overlong line refused");
    require(parse_cmd(("ARM " + std::string(49, 'x')).c_str()).op == Op::bad, "token > 48 refused");
    require(is_live_word("NWIIU_NX_CORE3") && is_live_word("NWIIU_NX_GUEST_PRIO"), "live words");
    require(!is_live_word("NWIIU_NX_PLAN") && !is_live_word("NWIIU_NX_HW_ALPHA") && !is_live_word(nullptr), "boot-only words refused");

    // stats
    WinIn in;
    in.ms = 500;
    in.frames = 15;
    in.main_cpu_ms = 450;
    in.render_cpu_ms = 300;
    in.cafe0_cpu_ms = -1;
    in.draws = 45000;
    for (int i = 0; i < 19; ++i) in.intervals_ms.push_back(33.3);
    in.intervals_ms.push_back(66.6);
    const WinOut o = compute(in);
    require(near(o.wall_ms_f, 500.0 / 15) && near(o.main_ms_f, 30) && near(o.render_ms_f, 20), "per-frame ms");
    require(o.cafe0_ms_f == -1, "unknown CPU stays -1");
    require(near(o.draws_f, 3000), "draws per frame");
    require(o.pi_n == 20 && near(o.pi_max, 66.6) && near(o.pi_p95, 33.3), "p95 nearest rank (19 x 33.3 + 1 x 66.6)");
    require(near(o.pi_mean, (19 * 33.3 + 66.6) / 20), "interval mean");
    in.intervals_ms.push_back(66.6);  // 2 of 21 slow -> p95 hits the slow one
    require(near(compute(in).pi_p95, 66.6), "p95 picks the tail when > 5 % slow");
    WinIn empty;
    empty.ms = 500;
    const WinOut z = compute(empty);
    require(z.wall_ms_f == 0 && z.main_ms_f == -1 && z.pi_n == 0, "no frames: zeros / -1, no division by zero");
    require(near(pct({}, 0.95), 0) && near(pct({5}, 0.95), 5), "pct edge cases");

    const std::string w = format_w(7, "A1", true, o);
    double v = 0;
    require(w.rfind("W seq=7 arm=A1 settle=1 ", 0) == 0, "W line head");
    require(w_field(w, "main_ms_f", v) && near(v, 30) && w_field(w, "pi_n", v) && near(v, 20), "W line round trip");
    require(w_field(w, "cafe0_ms_f", v) && near(v, -1), "unknown CPU printed as -1");
    require(!w_field(w, "nope", v), "absent key");
    require(format_w(1, "", false, o).find("arm=- settle=0") != std::string::npos, "no arm -> '-'");
    require(w.size() < kMaxLine + 64, "W line bounded");

    // tick ring
    TickRing<8> r;
    uint64_t cur = 0, sum = 0;
    for (uint64_t t = 1; t <= 3; ++t) r.push(t);
    require(r.drain(&cur, [&](uint64_t t) { sum += t; }) == 3 && sum == 6 && cur == 3, "ring drain in order");
    require(r.drain(&cur, [&](uint64_t) {}) == 0, "nothing new");
    for (uint64_t t = 10; t < 30; ++t) r.push(t);
    uint64_t first = 0;
    size_t n = r.drain(&cur, [&](uint64_t t) { if (!first) first = t; });
    require(n == 7 && first == 23, "slow reader keeps the newest N-1");

    // DNS / LAN / preflight
    const uint32_t lo[] = {0x7F000001u}, zero[] = {0u}, real[] = {0x7F000001u, 0x5DB8D822u};
    require(classify_dns(true, lo, 1) == Dns::blocked && classify_dns(true, zero, 1) == Dns::blocked, "127/8 and 0.0.0.0 = blocked");
    require(classify_dns(false, nullptr, 0) == Dns::blocked && classify_dns(true, nullptr, 0) == Dns::blocked, "no answer = blocked");
    require(classify_dns(true, real, 2) == Dns::real, "any real address = real");
    require(peer_is_lan(0xC0A80105u) && peer_is_lan(0x0A000002u) && peer_is_lan(0xAC100001u) && peer_is_lan(0xAC1FFFFFu) &&
                peer_is_lan(0xA9FE0001u), "private ranges allowed");
    require(!peer_is_lan(0xAC200001u) && !peer_is_lan(0x08080808u) && !peer_is_lan(0xC0A90001u), "public / 172.32 refused");
    const char* why = "";
    Preflight p;
    p.dns_blocked = 4;
    require(preflight_ok(p, &why), "all blocked, emummc unknown -> ok");
    p.emummc_type = 2;
    p.blank_prodinfo = 1;
    require(preflight_ok(p, &why) && format_preflight(p) == "dns_blocked=4 dns_real=0 emummc=yes blank_prodinfo=on", "card state line");
    p.dns_real = 1;
    require(!preflight_ok(p, &why) && std::strstr(why, "real address"), "real answer refuses");
    p.dns_real = 0;
    p.emummc_type = 0;
    require(!preflight_ok(p, &why) && std::strstr(why, "sysNAND"), "sysNAND refuses");
    {   // conntest names redirected to a test server + services blocked = ok; any service real = refused
        Preflight q;
        for (const char* h : kConnTestHosts) record_probe(q, h, Dns::real);
        for (const char* h : kProbeHosts) record_probe(q, h, Dns::blocked);
        require(q.dns_real == 0 && q.conntest_open == 2 && q.dns_blocked == (int)(sizeof kProbeHosts / sizeof *kProbeHosts), "conntest not counted");
        require(preflight_ok(q, &why), "conntest redirected + services blocked -> ok");
        record_probe(q, "sun.hac.lp1.d4c.nintendo.net", Dns::real);
        require(!preflight_ok(q, &why) && std::strstr(why, "real address"), "service real -> refused");
        Preflight only_ct;
        record_probe(only_ct, "conntest.nintendowifi.net", Dns::blocked);
        require(!preflight_ok(only_ct, &why), "conntest alone is no probe -> refused");
    }
    Preflight none;
    require(!preflight_ok(none, &why), "no probe ran refuses");
    std::puts("nx_ab_proto_test OK");
    return 0;
}
