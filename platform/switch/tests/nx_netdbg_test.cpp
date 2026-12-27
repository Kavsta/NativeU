// nxnetdbg: log ring (overflow, wrap, multi-producer), command parser, guest range checks, big-endian values, watch
// schedule + rate budget, peer rule (nx/netdbg.h).
#undef NDEBUG
#include "nx/netdbg.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

using namespace nwii::nx::netdbg;

static void ring_basic() {
    static LogRing<256> r;
    require(r.push("hello") && r.push("world!"), "push two");
    std::vector<std::string> got;
    require(r.drain([&](const char* p, size_t n) { got.emplace_back(p, n); }) == 2, "drain two");
    require(got.size() == 2 && got[0] == "hello" && got[1] == "world!", "order + text");
    require(r.used() == 0 && r.dropped() == 0, "empty after drain");
    // drain with max
    r.push("a"); r.push("b"); r.push("c");
    got.clear();
    require(r.drain([&](const char* p, size_t n) { got.emplace_back(p, n); }, 2) == 2 && got.back() == "b", "max");
    require(r.drain([&](const char* p, size_t n) { got.emplace_back(p, n); }) == 1 && got.back() == "c", "rest");
    // empty line
    require(r.push(""), "empty line ok");
    got.clear();
    r.drain([&](const char* p, size_t n) { got.emplace_back(p, n); });
    require(got.size() == 1 && got[0].empty(), "empty line round trip");
}

static void ring_overflow() {
    static LogRing<128> r;  // 16-byte records for <= 8-char lines: 8 fit
    int ok = 0;
    for (int i = 0; i < 20; ++i) {
        char b[16];
        std::snprintf(b, sizeof b, "line%02d", i);
        ok += r.push(b) ? 1 : 0;
    }
    require(ok == 8 && r.dropped() == 12, "overflow drops + counts, never blocks");
    std::vector<std::string> got;
    r.drain([&](const char* p, size_t n) { got.emplace_back(p, n); });
    require(got.size() == 8 && got.front() == "line00" && got.back() == "line07", "oldest kept, newest dropped");
    require(r.push("after"), "space again after drain");
    // a line longer than the ring is dropped, not split
    std::string big(200, 'x');
    require(!r.push(big.c_str()) && r.dropped() == 13, "too-long record dropped");
    // a line longer than kMaxLogLine is cut
    static LogRing<8192> r2;
    std::string huge(5000, 'y');
    require(r2.push(huge.c_str()), "huge line accepted (cut)");
    size_t len = 0;
    r2.drain([&](const char*, size_t n) { len = n; });
    require(len == kMaxLogLine, "cut to kMaxLogLine");
}

static void ring_wrap() {
    static LogRing<96> r;
    // records of varying size so headers and payloads land across the end of the buffer many times
    uint64_t seq = 0, next = 0;
    for (int round = 0; round < 2000; ++round) {
        for (int k = 0; k < 3; ++k) {
            char b[40];
            const int pad = static_cast<int>((seq * 7) % 23);
            std::snprintf(b, sizeof b, "%llu:%.*s", static_cast<unsigned long long>(seq), pad, "abcdefghijklmnopqrstuvw");
            if (r.push(b)) ++seq;
        }
        r.drain([&](const char* p, size_t n) {
            const std::string s(p, n);
            const unsigned long long v = std::strtoull(s.c_str(), nullptr, 10);
            require(v == next, "wrap: sequence in order, no loss between drains");
            const size_t pad = (v * 7) % 23;
            require(s.size() == std::to_string(v).size() + 1 + pad, "wrap: payload intact");
            require(s.compare(s.size() - pad, pad, std::string("abcdefghijklmnopqrstuvw").substr(0, pad)) == 0, "wrap: bytes");
            ++next;
        });
    }
    require(next == seq && seq > 3000, "wrap: everything pushed was read");
}

static void ring_mpsc() {
    static LogRing<kRingBytes> r;
    constexpr int kThreads = 4, kPer = 50000;
    std::atomic<bool> go{false}, done{false};
    std::vector<std::thread> th;
    std::atomic<uint64_t> accepted{0};
    for (int t = 0; t < kThreads; ++t)
        th.emplace_back([&, t] {
            while (!go.load()) {}
            for (int i = 0; i < kPer; ++i) {
                char b[64];
                std::snprintf(b, sizeof b, "t%d %d payload-%d", t, i, i % 97);
                if (r.push(b)) accepted.fetch_add(1);
            }
        });
    std::map<int, int> last;
    for (int t = 0; t < kThreads; ++t) last[t] = -1;
    uint64_t read = 0;
    std::thread consumer([&] {
        auto eat = [&](const char* p, size_t n) {
            int t = -1, i = -1, pay = -1;
            require(std::sscanf(std::string(p, n).c_str(), "t%d %d payload-%d", &t, &i, &pay) == 3, "mpsc: record parses");
            require(t >= 0 && t < kThreads && i > last[t] && pay == i % 97, "mpsc: per-producer order + intact");
            last[t] = i;
            ++read;
        };
        while (!done.load()) r.drain(eat);
        r.drain(eat);
    });
    go = true;
    for (auto& x : th) x.join();
    done = true;
    consumer.join();
    require(read == accepted.load(), "mpsc: every accepted record read once");
    require(read + r.dropped() == uint64_t{kThreads} * kPer, "mpsc: accepted + dropped = pushed");
    std::printf("mpsc: accepted %llu dropped %llu\n", static_cast<unsigned long long>(read),
                static_cast<unsigned long long>(r.dropped()));
}

static void parser() {
    require(parse("HELLO").op == Op::none && parse("SET A B").op == Op::none && parse("").op == Op::none,
            "nxab commands pass through");
    require(parse(nullptr).op == Op::none, "null");
    Cmd c = parse("LOG on\r\n");
    require(c.op == Op::log && c.on, "LOG on");
    require(parse("log OFF").op == Op::log && !parse("log OFF").on, "log off, case");
    require(parse("LOG maybe").op == Op::bad && parse("LOG").op == Op::bad, "LOG arity/value");
    require(parse("STATS 500").op == Op::stats && parse("STATS 500").ms == 500 && parse("STATS 0").ms == 0, "STATS");
    require(parse("STATS 50").op == Op::bad && parse("STATS 20000").op == Op::bad && parse("STATS x").op == Op::bad,
            "STATS range");
    c = parse("PEEK 0x10001000 16");
    require(c.op == Op::peek && c.addr == 0x10001000u && c.len == 16, "PEEK hex 0x");
    c = parse("peek 1000abcd 4");
    require(c.op == Op::peek && c.addr == 0x1000abcdu, "PEEK bare hex");
    require(parse("PEEK 0x10000000 0").op == Op::bad && parse("PEEK 0x10000000 257").op == Op::bad, "PEEK len bounds");
    require(parse("PEEK 0x00001000 4").op == Op::bad, "PEEK null page refused");
    require(parse("PEEK 0x4FFFFFFE 4").op == Op::bad, "PEEK across range end refused");
    require(parse("PEEK 0x100000000 4").op == Op::bad && parse("PEEK zz 4").op == Op::bad, "PEEK bad addr");
    require(parse("PEEK 0x10000000").op == Op::bad, "PEEK arity");
    c = parse("WATCH 0x10000010 f32 30");
    require(c.op == Op::watch && c.type == VType::f32 && c.hz == 30 && c.len == 4, "WATCH f32");
    require(parse("WATCH 0x10000011 u32 5").op == Op::bad, "WATCH unaligned refused");
    require(parse("WATCH 0x10000011 u8 5").op == Op::watch, "WATCH u8 any alignment");
    require(parse("WATCH 0x10000010 s32 5").op == Op::bad, "WATCH bad type");
    require(parse("WATCH 0x10000010 u16 0").op == Op::bad && parse("WATCH 0x10000010 u16 61").op == Op::bad, "WATCH hz");
    require(parse("WATCH 0xFF000000 u32 5").op == Op::bad, "WATCH outside map");
    require(parse("UNWATCH all").op == Op::unwatch && parse("UNWATCH all").id == -1, "UNWATCH all");
    require(parse("UNWATCH 3").id == 3 && parse("UNWATCH x").op == Op::bad, "UNWATCH id");
    require(parse("SYM main").op == Op::sym && parse("SYM main").name == "main" && parse("SYM").op == Op::bad, "SYM");
    require(parse("PEEK 0x10000000 4\x01").op == Op::bad, "control chars");
    require(parse(std::string(300, 'P').c_str()).op == Op::none, "overlong line ignored");
}

static void ranges() {
    const char* why = "";
    require(range_ok(0x10000000u, 256, 256, &why) && std::strcmp(why, "mem2") == 0, "mem2 start");
    require(range_ok(0x4FFFFF00u, 256, 256, &why), "mem2 last bytes");
    require(!range_ok(0x4FFFFF01u, 256, 256, &why), "mem2 end + 1");
    require(range_ok(0xF4000000u, 4, 256, &why) && std::strcmp(why, "mem1") == 0, "mem1");
    require(!range_ok(0xF6000000u, 4, 256, &why), "after mem1");
    require(range_ok(0x02000000u, 4, 256, &why) && std::strcmp(why, "code+rodata") == 0, "code");
    require(!range_ok(0x00000000u, 4, 256, &why) && !range_ok(0xFFFFFFFCu, 4, 256, &why), "low / top refused");
    require(!range_ok(0xFFFFFFFFu, 2, 256, &why), "wrap refused");
    require(!range_ok(0x10000000u, 0, 256, &why) && !range_ok(0x10000000u, 300, 256, &why), "len bounds");
    require(!range_ok(0x0FFFFFFEu, 4, 256, &why), "straddling two ranges refused");
}

static void values() {
    const uint8_t a[8] = {0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0};
    require(be_load(a, 2) == 0x1234 && be_load(a, 4) == 0x12345678u && be_load(a, 8) == 0x123456789abcdef0ull, "be_load");
    require(format_value(VType::u8, a) == "18 (0x12)", "u8");
    require(format_value(VType::u16, a) == "4660 (0x1234)", "u16");
    require(format_value(VType::u32, a) == "305419896 (0x12345678)", "u32");
    const uint8_t f1[4] = {0x3f, 0x80, 0x00, 0x00};  // 1.0f BE
    require(format_value(VType::f32, f1) == "1", "f32 1.0");
    const uint8_t f2[4] = {0xc0, 0x49, 0x0f, 0xdb};  // -pi f32
    require(format_value(VType::f32, f2) == "-3.14159274", "f32 -pi");
    const uint8_t d1[8] = {0x40, 0x09, 0x21, 0xfb, 0x54, 0x44, 0x2d, 0x18};  // pi f64
    require(format_value(VType::f64, d1) == "3.1415926535897931", "f64 pi");
    require(hex_bytes(a, 3) == "123456", "hex bytes");
    require(type_size(VType::f64) == 8 && type_size(VType::u16) == 2 && type_size(VType::bad) == 0, "sizes");
}

static void watches() {
    Watches w;
    const char* why = "";
    require(w.add(0x10000000u, VType::u32, 60, 0, &why) == 1, "add 1");
    require(w.add(0x10000004u, VType::u32, 60, 0, &why) == 2, "add 2");
    require(w.add(0x10000008u, VType::u32, 60, 0, &why) == 3, "add 3");
    require(w.add(0x1000000cu, VType::u32, 60, 0, &why) == 4 && w.total_hz() == 240, "add 4 = budget");
    require(w.add(0x10000010u, VType::u32, 1, 0, &why) == -1 && std::strstr(why, "rate"), "rate budget refused");
    require(w.remove(-1) == 4 && w.size() == 0, "remove all");
    for (int i = 0; i < 8; ++i) require(w.add(0x10000000u + 4u * static_cast<uint32_t>(i), VType::u8, 1, 0, &why) > 0, "8 watches");
    require(w.add(0x10000100u, VType::u8, 1, 0, &why) == -1 && std::strstr(why, "too many"), "max watches");
    w.remove(-1);
    const int id = w.add(0x10000000u, VType::f32, 10, 1000, &why);
    require(w.remove(id + 99) == 0, "remove unknown id");
    // schedule: 10 Hz over 1 s of 1 ms steps = 10 samples, no burst after a stall
    int n = 0;
    for (uint64_t t = 1000; t < 1001000; t += 1000) n += static_cast<int>(w.due(t, [](const Watch&) {}));
    require(n == 10, "10 Hz -> 10 samples per second");
    n = static_cast<int>(w.due(5000000, [](const Watch&) {}));  // 4 s stall
    require(n == 1, "stall: one sample, no catch-up burst");
    require(w.wait_us(5000000) == 100000, "next sample one period later");
    require(Watches{}.wait_us(0) == UINT64_MAX, "empty wait");
}

static void misc() {
    require(peer_ok(0x7F000001u, false), "loopback allowed");
    require(peer_ok(0xC0A80102u, true), "LAN allowed");
    require(!peer_ok(0x08080808u, false), "public refused");
    const std::string s = format_stats(4200, 30, 33.4, 12.5, 812.0, 1024, 3);
    require(s.rfind("S swaps=4200 frames=30 wall_ms_f=33.400 main_ms_f=12.500 draws_f=812.0", 0) == 0, "S line");
    require(s.find("ring_used=1024 dropped=3") != std::string::npos, "S line ring");
}

int main() {
    ring_basic();
    ring_overflow();
    ring_wrap();
    ring_mpsc();
    parser();
    ranges();
    values();
    watches();
    misc();
    std::puts("nx_netdbg_test: OK");
    return 0;
}
