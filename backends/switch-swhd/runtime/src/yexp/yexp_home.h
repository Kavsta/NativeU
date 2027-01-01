// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) Where this program may write, and nowhere else: the home folder (CMake YEXP_HOME, on the Switch
// sdmc:/switch/yexp unless the build says otherwise; elsewhere the working directory) and, when launched by a
// remote-test agent (--remote-home), one run folder sdmc:/nxport/runs/yexp-<unix time>/ for the log and the pictures.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace yexp {
const std::string& home_dir();
const std::string& run_dir();                 // where the log and frame pictures go; <home>/logs without an agent
std::string run_file(const std::string& name);  // run_dir()/name
void set_run_dir(const std::string& dir);

std::string normal_path(const std::string& path);  // absolute, "." and ".." resolved
// true when `path` is a write target we allow; otherwise logs "[fs] write outside home refused: <path>"
bool write_allowed(const std::string& path, const char* what);

#ifdef __SWITCH__
void install_write_guard();  // every write of the process to the SD card goes through write_allowed

// The way out: the next program is `next` (the agent), the threads end, what the kernel lent is given back, and the
// main thread returns to the loader. Callable from any thread; does not return.
[[noreturn]] void leave(const char* reason);
void request_exit(const char* reason);  // the main thread leaves at its next turn
bool exit_requested();
void set_next_load(const std::string& nro);
void set_launch_args(const std::vector<std::string>& args);  // (yexp30fix) for the exit record + fresh restart
void gpu_clock_start();              // yexp_clock_switch.cpp
void gpu_clock_restore();
// yexp_level30_switch.cpp (yexp30fix): YEXP_MODE_TOGGLE=1, ZL + ZR + Minus held 1 s switches the levels between the
// game's 60 and 30 fps modes; from the host's input poll (main thread), with the raw HID mask and the time in ns
void mode_toggle_buttons(uint64_t held, uint64_t now_ns);
void mode_overlay(std::string& fps_line);             // appends " MODE 30" / " MODE 60" (render thread)
void mode_overlay_hint(std::vector<std::string>& lines);  // the toggle's key hint and, for 3 s, what it did
void load_boost_start();             // yexp_load_boost_switch.cpp (swhd-base port): YEXP_LOAD_BOOST
void load_boost_stop();
uint64_t load_boost_epoch();         // changes whenever the CPU boost mode goes on or off
// runs fn(arg) with the boost held off for its duration, or not at all while it is on; returns the epoch seen
uint64_t load_boost_unless_on(void (*fn)(void*), void* arg);
uint64_t load_boost_unless_on_epoch(void (*fn)(void*, uint64_t), void* arg);
void export_start();                // yexp_export_switch.cpp
bool export_finished(int64_t ms);
bool goal_counting();         // (goal stops) gfx/deko/capture.cpp: a picture asked for now counts for the goal
void goal_picture_written();  // (goal stops) gfx/deko/capture.cpp: such a route / timed picture is on the card
bool main_loop_tick();  // from the main loop, every few ms: YEXP_EXIT_AFTER_S, _WATCHDOG_S, _SHOT_AT_S; true: leave
#endif
}  // namespace yexp
