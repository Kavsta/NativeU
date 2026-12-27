// nxhwdbg: boot breadcrumb line format + swap policy + env switch (synthetic values).
#undef NDEBUG
#include "nx/boot_log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::bootlog;
    MemSnap m;
    m.total = 3285ull << 20;
    m.used = 2687ull << 20;
    m.heap_in_use = 12ull << 20;
    m.system_resource = 0;
    m.alias_region = 6144ull << 20;
    char buf[256];
    int n = format_line(buf, sizeof buf, 7, 1234, "main: log open", m, false);
    require(n == static_cast<int>(std::strlen(buf)), "length returned");
    require(std::string(buf) == "B007 +1234ms main: log open | mem used/total=2687/3285 MiB free=598 MiB heap=12 MiB",
            "short line");
    format_line(buf, sizeof buf, 1, 0, "ctor101", m, true);
    require(std::string(buf).find(" sysres=0 KiB alias=6144 MiB") != std::string::npos, "full tail");
    // used > total must not underflow
    MemSnap odd = m;
    odd.used = odd.total + (1ull << 20);
    format_line(buf, sizeof buf, 2, 5, "x", odd, false);
    require(std::string(buf).find("free=0 MiB") != std::string::npos, "free clamps at 0");
    // truncation stays NUL-terminated
    char small[16];
    n = format_line(small, sizeof small, 3, 9, "a very long stage name", m, true);
    require(n == 15 && small[15] == '\0' && std::strlen(small) == 15, "truncated");
    require(format_line(small, 0, 1, 1, "x", m, false) == 0, "cap 0");
    format_line(buf, sizeof buf, 1, 1, nullptr, m, false);
    require(std::string(buf).rfind("B001 +1ms ? | mem", 0) == 0, "null stage");

    // swap policy
    require(!swap_due(0), "0 no");
    for (uint64_t s : {1, 2, 3, 10, 60, 300, 600, 1200, 7200}) require(swap_due(s), "due");
    for (uint64_t s : {4, 9, 11, 59, 61, 299, 301, 599, 601, 1199}) require(!swap_due(s), "not due");

    // env switch
    require(enabled_from(nullptr) && enabled_from("") && enabled_from("1") && enabled_from("on"), "on");
    require(!enabled_from("0") && !enabled_from("off"), "off");
    // nxrcpu NWIIU_RCPU_MALLINFO_S
    require(mallinfo_period_s(nullptr) == 0 && mallinfo_period_s("0") == 0 && mallinfo_period_s("-3") == 0 &&
                mallinfo_period_s("30") == 30 && mallinfo_period_s("99999") == 3600, "mallinfo period parse");
    {  // nxfmcover: a call before env.txt is known must not latch "every call" for the session
        PeriodLatch l;
        require(l.get(false, nullptr) == 0 && l.v == -1, "before env: walk, undecided");
        require(l.get(true, "30") == 30 && l.get(true, "0") == 30 && l.get(false, nullptr) == 30, "latched after env");
        PeriodLatch u;
        require(u.get(true, nullptr) == 0 && u.v == 0, "env known, unset: legacy");
    }
    {
        HeapInfoCache c;
        require(c.refresh(5, 0) && c.refresh(5, 0) && c.refresh(6, 0), "period 0: always walk (legacy)");
        HeapInfoCache d;
        require(d.refresh(100, 50), "first call walks");
        require(!d.refresh(120, 50) && !d.refresh(149, 50), "inside the period: cached");
        require(d.refresh(150, 50) && !d.refresh(151, 50), "period elapsed: walk again, then cached");
    }
    std::puts("nx_boot_log_test OK");
    return 0;
}
