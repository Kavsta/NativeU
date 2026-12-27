// nxrswview (fableshader2 brief 2): the GX2 component map as an image-view swizzle (runtime/rsw_view.h).
#include "runtime/rsw_view.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define CHECK(x) \
    do { if (!(x)) { std::fprintf(stderr, "rsw_view_test:%d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

namespace rsw = nwii::runtime::rsw;

// latte_rsw (latte_shader.cpp helper text): selectors 0-3 = R G B A, 5 = 1, else 0; X in the top byte.
static float shader_sel(const float t[4], uint32_t s) { return s < 4 ? t[s] : s == 5 ? 1.f : 0.f; }

int main() {
    // every map: the view selectors give what the uniform path gives
    const float t[4] = {2.f, 3.f, 4.f, 5.f};
    for (uint32_t a = 0; a < 7; ++a)
        for (uint32_t b = 0; b < 7; ++b)
            for (uint32_t c = 0; c < 7; ++c)
                for (uint32_t d = 0; d < 7; ++d) {
                    const uint32_t map = a << 24 | b << 16 | c << 8 | d;
                    const auto sel = rsw::selectors(map);
                    for (int i = 0; i < 4; ++i) {
                        CHECK(sel[i] < 6);
                        CHECK(shader_sel(t, sel[i]) == shader_sel(t, (map >> (24 - 8 * i)) & 0xFF));
                    }
                }
    const auto alpha_one = rsw::selectors(0x00010205);
    CHECK(alpha_one[0] == 0 && alpha_one[1] == 1 && alpha_one[2] == 2 && alpha_one[3] == 5);

    // cache: identity keeps the plain handle, one view per (base, map), release destroys them all
    rsw::Views<int*> views;
    int base = 0, other = 0;
    std::vector<int*> made, gone;
    const auto create = [&](int*, const std::array<uint8_t, 4>&) { made.push_back(new int(0)); return made.back(); };
    CHECK(views.get(&base, rsw::kIdentity, create) == &base && made.empty());
    int* v = views.get(&base, 0x00010205, create);
    CHECK(v != &base && made.size() == 1);
    CHECK(views.get(&base, 0x00010205, create) == v && made.size() == 1);
    CHECK(views.get(&base, 0x00040405, create) != v && made.size() == 2);
    views.get(&other, 0x00010205, create);
    CHECK(views.of(&base) && views.of(&base)->size() == 2);
    views.release(&base, [&](int* h) { gone.push_back(h); });
    CHECK(gone.size() == 2 && !views.of(&base) && views.of(&other));
    const auto fail = [](int*, const std::array<uint8_t, 4>&) { return static_cast<int*>(nullptr); };
    CHECK(views.get(&base, 0x00010205, fail) == nullptr && !views.of(&base));

    // word x pack record
    CHECK(!rsw::decide(nullptr, false).apply && !rsw::decide(nullptr, false).count && !rsw::decide(nullptr, false).note);
    CHECK(!rsw::decide("0", false).apply && !rsw::decide("0", false).count);
    // word without the record: uniform path, counters (step 0), one log line
    CHECK(!rsw::decide("1", false).apply && rsw::decide("1", false).count && rsw::decide("1", false).note);
    CHECK(!rsw::decide("verify", false).apply && rsw::decide("verify", false).count);
    CHECK(rsw::decide("1", true).apply && rsw::decide("1", true).count && !rsw::decide("1", true).verify);
    CHECK(rsw::decide("verify", true).apply && rsw::decide("verify", true).verify);
    // record without the word: the pack's shaders have no uniform path left, so the views are needed; log it
    CHECK(rsw::decide(nullptr, true).apply && rsw::decide(nullptr, true).note);
    CHECK(!rsw::decide("0", true).apply && rsw::decide("0", true).note);  // explicit 0 = negative control

    rsw::Stats s;
    s.bind(rsw::kIdentity);
    s.bind(0x00010205);
    s.bind(0x03020100);
    ++s.bad;
    const std::string line = s.take_line(300, 300);
    CHECK(line.find("nxrsw: swaps=300 ") == 0);
    CHECK(line.find(" rsw_nonid=2 ") != std::string::npos);
    CHECK(line.find(" rsw_xr=1 ") != std::string::npos);  // X selector is not R: gathers would differ
    CHECK(line.find(" rsw_bad=1") != std::string::npos);
    CHECK(s.take_line(600, 300).find(" rsw_nonid=0 ") != std::string::npos);
    std::puts("rsw_view_test: ok");
    return 0;
}
