// nxproxy: SD-card cost model helpers (synthetic values; calibration numbers from the 2026-12-22 console logs).
#undef NDEBUG
#include "nx/sd_model.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::sdmodel;
    require(mode_from(nullptr) == Mode::off && mode_from("") == Mode::off && mode_from("0") == Mode::off &&
                mode_from("off") == Mode::off, "off spellings");
    require(mode_from("census") == Mode::census, "census");
    require(mode_from("1") == Mode::sleep && mode_from("sleep") == Mode::sleep, "sleep");

    Costs c;
    // calibration: a boot breadcrumb (open + small write + fsync + close) ~ 22 ms on the console
    const uint64_t line = c.cost_us(op_open, 0) + c.cost_us(op_write, 100) + c.cost_us(op_fsync, 0) + c.cost_us(op_close, 0);
    require(line >= 18000 && line <= 26000, "boot line ~22 ms");
    // calibration: the old frame dump, 2,764,816 bytes in 1 KiB newlib flushes ~ 37 s on the console (hw9)
    uint64_t dump = c.cost_us(op_open, 0) + c.cost_us(op_close, 0);
    for (size_t left = 2764816; left > 0;) { const size_t n = left < 1024 ? left : 1024; dump += c.cost_us(op_write, n); left -= n; }
    require(dump >= 30'000'000 && dump <= 45'000'000, "old frame dump 30-45 s");
    // the nxpadref writer (one 2.7 MB write) is cheap by comparison
    require(c.cost_us(op_write, 2764816) < 200'000, "single big write < 0.2 s");
    // reads: per KiB, rounded up
    require(c.cost_us(op_read, 1) == c.call_us[op_read] + c.read_kb_us, "read 1 byte = 1 KiB");
    require(c.cost_us(op_read, 0) == c.call_us[op_read], "read 0 bytes");
    require(c.cost_us(op_count, 10) == 0, "bad op");

    // overrides
    Costs o;
    require(apply_overrides(o, "write=1.5,open=0,write_kb=0.01,bogus=3,fsync=20") == 4, "4 applied");
    require(o.call_us[op_write] == 1500 && o.call_us[op_open] == 0 && o.write_kb_us == 10 && o.call_us[op_fsync] == 20000,
            "override values");
    require(o.call_us[op_close] == Costs{}.call_us[op_close], "untouched value kept");
    require(apply_overrides(o, nullptr) == 0 && apply_overrides(o, "") == 0 && apply_overrides(o, "garbage") == 0, "empty");
    require(apply_overrides(o, "read=-1") == 1 && o.call_us[op_read] == 0, "negative -> 0");

    // census from several threads
    Census cen;
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; ++t)
        ts.emplace_back([&cen, t] {
            for (int i = 0; i < 10000; ++i) cen.note(t % 2 == 0 ? role_guest : role_other, op_write, 3, 13000 + t);
        });
    for (auto& t : ts) t.join();
    require(cen.cell[role_guest][op_write].calls == 20000 && cen.cell[role_other][op_write].calls == 20000, "calls");
    require(cen.cell[role_guest][op_write].bytes == 60000, "bytes");
    require(cen.cell[role_other][op_write].max_us == 13003, "max");
    require(cen.role_us(role_guest) == 10000ull * 13000 + 10000ull * 13002, "us sum");
    require(cen.role_us(role_render) == 0, "render empty");
    cen.note(role_count, op_write, 1, 1);  // ignored
    cen.note(role_guest, op_count, 1, 1);  // ignored

    char b[400];
    cen.note(role_guest, op_open, 0, 2000);
    format_role(cen, role_guest, b, sizeof b);
    require(std::string(b).find("guest ms=") == 0, "role prefix");
    require(std::string(b).find(" open=1") != std::string::npos && std::string(b).find(" write=20000/58KB") != std::string::npos,
            "ops listed");
    require(std::string(b).find("fsync") == std::string::npos, "uncalled ops omitted");
    char small[12];
    format_role(cen, role_guest, small, sizeof small);  // truncation must not overflow
    require(std::string(small).size() < sizeof small, "truncated safely");
    // sleep debt: small costs batch up to min_us; host oversleep is paid back by later calls
    SleepDebt d;
    require(d.add(300, 2000) == 0 && d.add(300, 2000) == 0, "accrue below min");
    int64_t slept_total = 0;
    for (int i = 0; i < 1000; ++i) {  // 1000 reads of 0.3 ms = 300 ms modelled, host oversleeps x5
        const int64_t w = d.add(300, 2000);
        if (w > 0) { d.slept(w * 5); slept_total += w * 5; }
    }
    require(slept_total <= 300600 + 2000 * 5 && slept_total >= 290000, "oversleep paid back: total stays ~modelled");
    SleepDebt e;
    for (int i = 0; i < 100; ++i) e.slept(100000);
    require(e.debt_us == -1000000 || e.add(0, 0) == 0, "bank capped");
    require(e.add(0, 0) == 0 && e.debt_us >= -1000000, "bank cap applied on add");
    SleepDebt f;
    require(f.add(13000, 2000) == 13000, "big cost sleeps at once");
    std::puts("nx_sd_model_test OK");
    return 0;
}
