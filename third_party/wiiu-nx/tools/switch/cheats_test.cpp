// A test for the PC of the runtime's cheat codes and memory search (third_party/WiiUrecomp/runtime/cheats.cpp), on a memory of its own:
//
//   R=third_party/WiiUrecomp/runtime; g++ -std=gnu++20 -O1 -I$R tools/switch/cheats_test.cpp $R/cheats.cpp -o cheats_test && ./cheats_test
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "cheats.h"
#include "kernel.h"
#include "loader.h"
#include "rt.h"

u8 *g_mem;
u64 g_frame;
GameInfo g_game;
std::vector<std::pair<u32, u32>> kernel::writable_ranges() { return {{0x00400000, 0x00410000}, {0x08000000, 0x08010000}, {0x14000000, 0x14001000}}; }
bool code_number(u32 addr) { return addr == 0x00100010; }
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    vprintf(f, a);
    va_end(a);
}

static int bad;
static void is(const char *what, unsigned long long got, unsigned long long want) {
    if (got == want) return;
    bad++;
    printf("WRONG %s: %llx, not %llx\n", what, got, want);
}
static void write_file(const char *p, const char *s) {
    FILE *f = fopen(p, "wb");
    fwrite(s, 1, strlen(s), f);
    fclose(f);
}

int main() {
    g_mem = (u8 *)calloc(1, 0x20000000);
    g_game.text_addr = 0x00100000, g_game.text_size = 0x200000;
    g_game.data_addr = 0x00400000, g_game.data_size = 0x10000;
    const char *codes = "cheats_test.txt", *state = "cheats_test.on.txt";
    remove(state);
    write_file(codes,
               "* a note\r\n[Writes]\r\n00400010 12345678\r\n10400014 0000ABCD\r\n20400016 000000EF\r\n\r\n"
               "[Conditions]\n50400100 00000005\n00400104 00000001\nD0000000 00000000\n60400100 00000005\n00400108 00000001\n"
               "30400100 00000001\n0040010C 00000001\nD0000000 00000000\nD0000000 00000000\n00400110 00000001\nD2000000 00000000\n"
               "[Pointer]\nB0400200 00000000\n00000008 00000063\nD2000000 00000000\n"
               "[Loop]\nC0000000 00000003\n00400300 00000007\nDC000000 00000004\nD1000000 00000000\nD2000000 00000000\n"
               "[Data register]\nD5000000 00000010\nD4000000 00000005\nD6000000 00400400\nD7000000 00400400\nD2000000 00000000\n"
               "[Buttons]\nDD000000 00000003\n00400500 00000001\nD0000000 00000000\n"
               "[Bytes]\nE0400600 0000000A\n04030201 08070605\n00000A09 00000000\n00400610 00000001\n"
               "[Copy]\nD3000000 00400600\nF0400620 00000006\nD2000000 00000000\n"
               "[Half with a mask]\n90400700 FF000034\n00400704 00000001\nD0000000 00000000\n"
               "[The game's code]\n00100000 E3A00001\n"
               "[Not all codes]\n00400800 00000001\nhello\n"
               "[A number in the code]\n00100010 3F800000\n"
               "[A heading]\n");
    cheats::open({"no such file", codes}, state);
    is("the cheats read", cheats::count(), 12);
    for (int i = 0; i < cheats::count(); i++) cheats::set(i, true);
    is("code: problem", cheats::problem(9) != nullptr, 1);
    is("not all codes: problem", cheats::problem(10) != nullptr, 1);
    is("a number in the code: no problem", cheats::problem(11) != nullptr, 0);
    is("writes: no problem", cheats::problem(0) != nullptr, 0);
    w32(0x00400100, 5);
    w32(0x00400200, 0x08000100);
    w16(0x00400700, 0x1234);
    w32(0x00100000, 0x11111111);
    cheats::tick(1);
    is("word", r32(0x00400010), 0x12345678);
    is("half", r16(0x00400014), 0xABCD);
    is("byte", r8(0x00400016), 0xEF);
    is("equal holds", r32(0x00400104), 1);
    is("not equal fails", r32(0x00400108), 0);
    is("a condition inside one that failed", r32(0x0040010C), 0);
    is("after the conditions", r32(0x00400110), 1);
    is("through a pointer", r32(0x08000108), 0x63);
    for (int i = 0; i < 5; i++) is("loop", r32(0x00400300 + i * 4), i < 4 ? 7 : 0);
    is("data register", r32(0x00400400), 0x15);
    is("data register, moved on", r16(0x00400404), 0x15);
    is("buttons not held", r32(0x00400500), 0);
    is("bytes", r32(0x00400600), 0x04030201);
    is("bytes, the end", r32(0x00400608), 0x0A09);
    is("after the bytes", r32(0x00400610), 1);
    is("copy", r32(0x00400620), 0x04030201);
    is("copy, the end", r32(0x00400624), 0x0605);
    is("a half with a mask", r32(0x00400704), 1);
    is("a number in the code", r32(0x00100010), 0x3F800000);
    cheats::tick(3 | 8);
    is("buttons held", r32(0x00400500), 1);
    cheats::set(0, false);
    cheats::save();
    cheats::open({codes}, state);
    is("off stays off", cheats::on(0), 0);
    is("on stays on", cheats::on(1), 1);
    for (int i = 0; i < cheats::count(); i++) cheats::set(i, false);

    // the search
    u32 v;
    is("a number", cheats::parse(cheats::T_U16, " 300 ", &v) && v == 300, 1);
    is("too large a number", cheats::parse(cheats::T_U8, "300", &v), 0);
    is("not a number", cheats::parse(cheats::T_U32, "12a", &v), 0);
    is("a negative number", cheats::parse(cheats::T_U8, "-1", &v) && v == 0xFF, 1);
    w32(0x08000200, 1234), w32(0x14000010, 1234), w32(0x00400900, 1234);
    v = 1234;
    is("a search begins", cheats::search_begin(cheats::T_U32, &v), 1);
    is("places", cheats::found(), 3);
    w32(0x08000200, 1235), w32(0x14000010, 1200);
    is("changed", cheats::search_keep(cheats::K_CHANGED, 0) ? cheats::found() : 99, 2);
    w32(0x08000200, 1240), w32(0x14000010, 1100);
    is("went up", cheats::search_keep(cheats::K_MORE, 0) ? cheats::found() : 99, 1);
    is("the place", cheats::places(10).at(0), 0x08000200);
    is("the same", cheats::search_keep(cheats::K_SAME, 0) ? cheats::found() : 99, 1);
    cheats::hold(cheats::T_U32, 0x08000200, 1240, true);
    w32(0x08000200, 3);
    cheats::tick(0);
    is("held", r32(0x08000200), 1240);
    cheats::hold(cheats::T_U32, 0x08000200, 0, false);
    is("no longer held", cheats::held(0x08000200), 0);
    cheats::keep_as_cheat(cheats::T_U16, 0x14000010, 77);
    cheats::keep_as_cheat(cheats::T_U32, 0x00400900, 88);
    cheats::open({codes}, state);
    is("kept as cheats", cheats::count(), 14);
    cheats::tick(0);
    is("kept, far address", r16(0x14000010), 77);
    is("kept", r32(0x00400900), 88);
    float f = 12.5f;
    memcpy(&v, &f, 4), w32(0x08000300, v);
    cheats::parse(cheats::T_FLOAT, "12.5", &v);
    cheats::search_begin(cheats::T_FLOAT, &v);
    is("a number with decimals", cheats::found(), 1);
    cheats::search_begin(cheats::T_U8, nullptr);
    is("every place", cheats::found(), 0x10000 + 0x10000 + 0x1000);
    cheats::search_end();
    is("the end", cheats::searching(), 0);
    remove(codes), remove(state);
    printf(bad ? "%d wrong\n" : "all right\n", bad);
    return bad != 0;
}
