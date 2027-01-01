// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// yexp route (yoshi-exp): a scripted controller. YEXP_ROUTE=<file> replaces the host's controller with
// a button plan evaluated per game swap where the game reads its pad (pad::read), so the same swap always sees
// the same buttons whatever the host's input thread does. Text file, one statement a line, '#' comments:
//
//   mark <name> file=<text>             fires in the swap in which the game opens a file whose path contains <text>;
//                                       marks fire in the order they are written (a mark waits for the one before it)
//   <from> <to> <buttons>               hold the buttons in the swaps from <= swap < to
//   <from> <to> <buttons> <period> <n>  in that range: n swaps down, period - n up, starting with down
//   shot <at>                           write the frame's picture (as WWHD_DUMP_FRAMES; the Switch renderer)
//   capture <at>                        write everything of the frame: picture, render targets, sampled textures, draw trace
//   blame <at>                          one picture per pixel shader of the frame with its draws hidden (diagnosis)
//   opt <at> <n> <0|1>                  a renderer option off / on (gfx/switch_renderer.h DrawOpt number; diagnosis)
//   poke <from> <to> <addr> <value>     (yshgather2) keep the guest u32 at <addr> equal to <value> in those swaps (a data
//                                       freeze, written at the swap whenever it differs; hex, addr 4-aligned inside the
//                                       guest data range kPokeLo..kPokeHi). Level warp: the stage label the 1-1 node
//                                       enters (Yoshi 0x102E02D0) = another course's label, then A on that node
//   peek <at> <addr> <n>                (yshgather2) log n (1..256) guest u32 from <addr> (hex), 8 a line
//
// <from>, <to>, <at>: a swap number, <mark> or <mark>+<n>. A range whose <from> mark has not fired is off; one
// whose <to> mark has not fired is open. <buttons>: names joined by '+': A B X Y L R ZL ZR PLUS MINUS UP DOWN
// LEFT RIGHT, LSTICK_UP/DOWN/LEFT/RIGHT, RSTICK_... (full deflection), TOUCH@<x>,<y> (asa-light2: the GamePad touch
// screen held at x, y, decimals 0..1 from its top left, as pad::State tx / ty; reaches the game with YEXP_VPAD_TOUCH=1;
// one TOUCH per step, and the last step in the file whose touch is down wins).
// YEXP_ROUTE_FILES=1 logs every file the game opens with its swap (to find marks); it works without a route.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pad { struct State; }

namespace yexp {

struct RoutePos {
    int mark = -1;     // -1: absolute
    uint64_t off = 0;
};
struct RouteStep {
    RoutePos from, to;
    uint32_t buttons = 0;
    float lx = 0, ly = 0, rx = 0, ry = 0;
    bool touch = false;   // (asa-light2) TOUCH@x,y
    float tx = 0, ty = 0;
    uint32_t period = 0, hold = 0;  // period 0: held
    std::string text;               // the buttons as written, for the log
};
struct RouteMark { std::string name, file; };
// (yshgather2) poke: a guest word held at a value over a swap range
struct RoutePoke {
    RoutePos from, to;
    uint32_t addr = 0, value = 0;
};
constexpr uint32_t kPokeLo = 0x10000000u, kPokeHi = 0x50000000u;  // [lo, hi): the guest data / heap range
struct RoutePlan {
    std::vector<RouteMark> marks;
    std::vector<RouteStep> steps;
    // kind: 's' shot, 'c' capture, 'b' blame, 'o' opt (n, on), 'p' peek (addr, n words)
    struct Action { RoutePos at; char kind; int n; bool on; uint32_t addr = 0; };
    std::vector<Action> shots;
    std::vector<RoutePoke> pokes;
};
constexpr uint64_t kNotFired = ~0ull;

// "" = parsed; else "line N: why"
std::string route_parse(const std::string& text, RoutePlan& out);
// is the step's range open / its button down in this swap (fired[i]: the swap mark i fired in, or kNotFired)
bool route_in_range(const RouteStep& s, const uint64_t* fired, uint64_t swap);
bool route_down(const RouteStep& s, const uint64_t* fired, uint64_t swap);
// (yshgather2) is the poke held in this swap (same range rule as a step: from <= swap < to; an unfired to = open)
bool route_poke_active(const RoutePoke& k, const uint64_t* fired, uint64_t swap);
// the steps down in this swap into out: buttons or'ed, sticks and the touch (asa-light2) of the last such step
void route_apply(const RoutePlan& plan, const uint64_t* fired, uint64_t swap, pad::State& out);

// ---- the hooks
void route_on_swap();
// YEXP_ROUTE_PACE_US=<us>: at least this long between swaps, for headless tests of a route at 30 / 60 frames per second
// (0: off). The caller gives up its guest core while route_pace() sleeps.
long route_pace_us();
void route_pace();                          // GX2SwapScanBuffers
void route_file_open(const std::string& path);  // every file the game opens (guest path)
bool route_pad(pad::State& out);               // true: a route is loaded and out is this swap's controller
bool route_since_mark(const char* name, uint64_t& swaps);  // (goal stops) game swaps since that mark fired; false: not yet

}  // namespace yexp
