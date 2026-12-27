// nxswhd49: NWIIU_NX_PRESENT_IV / NWIIU_NX_PRESENT_LATE decisions (nx/present_iv.h), synthetic present times.
#include "nx/present_iv.h"

#include <cstdio>
#include <string>

namespace pv = nwii::nx::presentiv;
static int failures = 0;
#define CHECK(c)                                                                       \
    do {                                                                               \
        if (!(c)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
            ++failures;                                                                \
        }                                                                              \
    } while (0)

int main() {
    CHECK(pv::parse_mode(nullptr) == pv::Mode::off);
    CHECK(pv::parse_mode("auto") == pv::Mode::automatic);
    CHECK(pv::parse_mode("2") == pv::Mode::two);
    CHECK(pv::parse_mode("1") == pv::Mode::off && pv::parse_mode("") == pv::Mode::off);
    CHECK(pv::parse_late_us(nullptr) == 4000 && pv::parse_late_us("2500") == 2500);
    CHECK(pv::parse_late_us("x") == 4000 && pv::parse_late_us("-1") == 4000 && pv::parse_late_us("20000") == 4000);
    CHECK(pv::parse_flag("1") && !pv::parse_flag("0"));

    const int64_t v = pv::kVblankNs;
    bool ch = false;
    {  // off: never touches the swapchain
        pv::Pacer p(pv::Mode::off, true, 4000);
        CHECK(!p.on());
    }
    {  // auto: follows the GX2 interval, sets the swapchain only on a change
        pv::Pacer p(pv::Mode::automatic, false, 4000);
        CHECK(p.decide(1, 1 * v, &ch) == 1 && ch);   // first present: always set
        CHECK(p.decide(1, 2 * v, &ch) == 1 && !ch);
        CHECK(p.decide(2, 4 * v, &ch) == 2 && ch);   // FRAME_PIN_30 took effect
        CHECK(p.decide(2, 6 * v, &ch) == 2 && !ch);
        CHECK(p.decide(2, 20 * v, &ch) == 2 && !ch);  // late, but LATE off
        CHECK(p.decide(0, 21 * v, &ch) == 1 && ch);   // immediate-flip phase
        CHECK(p.stats().changes == 3 && p.stats().iv2 == 3 && p.stats().iv1 == 3 && p.stats().late == 0);
    }
    {  // 2 + LATE: a present later than 2 vblanks + 4 ms goes out with 1, the next on-time one with 2
        pv::Pacer p(pv::Mode::two, true, 4000);
        int64_t t = 1000;
        CHECK(p.decide(1, t, &ch) == 2 && ch);
        t += 2 * v;
        CHECK(p.decide(1, t, &ch) == 2 && !ch);
        t += 2 * v + 3000000;  // 3 ms late: inside the margin
        CHECK(p.decide(1, t, &ch) == 2 && !ch);
        t += 2 * v + 5000000;  // 5 ms late
        CHECK(p.decide(1, t, &ch) == 1 && ch);
        t += 2 * v;
        CHECK(p.decide(1, t, &ch) == 2 && ch);
        CHECK(p.stats().late == 1 && p.stats().presents == 5);
        const std::string l = p.line();
        CHECK(l == "nxpresentiv: mode=2 late=1 presents=5 iv2=4 iv1=1 late_flips=1 changes=3");
    }
    std::printf(failures ? "nx_present_iv_test FAILED (%d)\n" : "nx_present_iv_test OK\n", failures);
    return failures ? 1 : 0;
}
