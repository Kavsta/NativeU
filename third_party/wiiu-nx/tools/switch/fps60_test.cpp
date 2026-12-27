// A check of port/switch/fps60_blend.h on the PC (the "60 fps" option's in-between uniforms):
//   g++ -O2 -I port/switch tools/switch/fps60_test.cpp -o fps60_test && ./fps60_test
#include <cstdio>
#include <cstdlib>

#include "fps60_blend.h"

static int failures;
static void expect(bool ok, const char *what) {
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}
static bool near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) <= e; }

// rotation about z by deg, scaled per column, then translated: three rows of four
static void make(float m[3][4], float deg, float sx, float sy, float sz, float tx, float ty, float tz) {
    const float c = std::cos(deg * 3.14159265f / 180), s = std::sin(deg * 3.14159265f / 180);
    const float r[3][3] = {{c, -s, 0}, {s, c, 0}, {0, 0, 1}};
    const float sc[3] = {sx, sy, sz}, t[3] = {tx, ty, tz};
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) m[i][j] = r[i][j] * sc[j];
        m[i][3] = t[i];
    }
}

int main() {
    float a[3][4], b[3][4], out[3][4], want[3][4];
    // 1. a turn of 40 degrees and a move: halfway is 20 degrees and the middle point
    make(a, 10, 1, 1, 1, 0, 0, 0);
    make(b, 50, 1, 1, 1, 4, -2, 6);
    make(want, 30, 1, 1, 1, 2, -1, 3);
    expect(fps60::blend_rows(a, b, 0.5f, out), "rigid pair blended");
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) expect(near(out[i][j], want[i][j]), "halfway rotation and translation");
    // 2. scaled per axis (columns)
    make(a, 0, 2, 3, 4, 1, 1, 1);
    make(b, 20, 2, 3, 4, 1, 1, 1);
    make(want, 10, 2, 3, 4, 1, 1, 1);
    expect(fps60::blend_rows(a, b, 0.5f, out), "scaled rigid pair blended");
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) expect(near(out[i][j], want[i][j], 1e-3f), "halfway with scale");
    // 3. the short way round: 170 to -170 degrees is 20 degrees through 180
    make(a, 170, 1, 1, 1, 0, 0, 0);
    make(b, -170, 1, 1, 1, 0, 0, 0);
    make(want, 180, 1, 1, 1, 0, 0, 0);
    expect(fps60::blend_rows(a, b, 0.5f, out), "across 180 blended");
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) expect(near(out[i][j], want[i][j]), "shorter arc");
    // 4. a cut (90 degrees at once) is not blended
    make(a, 0, 1, 1, 1, 0, 0, 0);
    make(b, 90, 1, 1, 1, 0, 0, 0);
    expect(!fps60::blend_rows(a, b, 0.5f, out), "a cut keeps the newer frame");
    // 5. a shear and a mirror are not rigid
    make(a, 0, 1, 1, 1, 0, 0, 0);
    make(b, 10, 1, 1, 1, 0, 0, 0);
    b[0][1] += 0.3f;
    expect(!fps60::blend_rows(a, b, 0.5f, out), "a shear is not blended");
    make(b, 10, -1, 1, 1, 0, 0, 0);
    expect(!fps60::blend_rows(a, b, 0.5f, out), "a mirror is not blended");
    // 6. 96 uniforms: a projection that stays, a model matrix at rows 4..6 that turns, a colour at row 10 that changes, a bone at 20..22
    // whose first row stays (a turn about x)
    float ua[96][4] = {}, ub[96][4] = {}, uo[96][4];
    for (int i = 0; i < 4; i++) ua[i][i] = ub[i][i] = 1.5f;
    make(a, 0, 1, 1, 1, 0, 0, 0);
    make(b, 30, 1, 1, 1, 3, 0, 0);
    memcpy(ua + 4, a, sizeof a), memcpy(ub + 4, b, sizeof b);
    ua[10][0] = 0.2f, ub[10][0] = 0.8f;
    const float c = std::cos(0.4f), s = std::sin(0.4f);
    const float bx[3][4] = {{1, 0, 0, 5}, {0, 1, 0, 0}, {0, 0, 1, 0}}, by[3][4] = {{1, 0, 0, 5}, {0, c, -s, 0}, {0, s, c, 0}};
    memcpy(ua + 20, bx, sizeof bx), memcpy(ub + 20, by, sizeof by);
    const unsigned n = fps60::blend_uniforms(ua, ub, 0.5f, uo);
    expect(n == 2, "two matrices blended");
    expect(!memcmp(uo, ub, 4 * 4 * sizeof(float)), "the projection kept");
    make(want, 15, 1, 1, 1, 1.5f, 0, 0);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) expect(near(uo[4 + i][j], want[i][j]), "the model matrix halfway");
    expect(uo[10][0] == 0.8f, "the colour is the newer frame's");
    expect(near(uo[21][1], std::cos(0.2f)) && near(uo[22][1], std::sin(0.2f)) && uo[20][3] == 5, "the bone halfway, its first row kept");
    printf(failures ? "%d failures\n" : "all fine\n", failures);
    return failures ? 1 : 0;
}
