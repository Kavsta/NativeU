// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yexp30fix) A remote run ends in a FRESH process: the same contract as NativeU's nx/remote_fresh.h (nxfreshproc).
// Header only, no libnx: host-tested by runtime/tools/yexp_fresh_test.cpp.
//
// hbloader runs NROs chained by envSetNextLoad in one process, so the nxremote agent that the game hands back to finds
// what the game left (nvdrv sessions, GPU mappings) and its fresh-process gate refuses the next RUN (STAT
// process=dirty). With the agent-boot kit (a keyless exefs hbloader that boots sdmc:/switch/nxremote/nxremote.nro as its
// first NRO) the game instead asks am to restart the program (appletRestartProgram, Application only, param <= 0x1000)
// and sets the kit's exit sentinel as the next load: the kit ends the process, am starts the program again and the kit
// boots the agent in a new process. Every other case keeps the old next load back to the agent.
//
// The word: YEXP_REMOTE_FRESH=1 (or NativeU's NWIIU_NX_REMOTE_FRESH=1, so one arm file serves both); default off.
// The game also appends its end record to sdmc:/switch/nxremote/last.txt when the agent gave it a --remote-id, in the
// agent's format (t= id= arm= build= status= exit= run= report=), so nxremote files the run as done, not "no exit record".
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace yexp::fresh {

inline constexpr const char* kWord = "YEXP_REMOTE_FRESH";
inline constexpr const char* kNativeUWord = "NWIIU_NX_REMOTE_FRESH";
inline constexpr const char* kKitArg = "--remote-kit=agent1";         // agent -> game: "I was booted by the kit"
inline constexpr const char* kLoaderTag = "nxkit=agent1";             // in the kit hbloader's loader info
inline constexpr const char* kExitNro = "sdmc:/switch/nxremote/.nxkit-exit";  // kit: this next load = end the process
inline constexpr const char* kLastTxt = "sdmc:/switch/nxremote/last.txt";
inline constexpr size_t kMaxParam = 0x1000;  // appletRestartProgram launch parameter cap
inline constexpr int kAppletApplication = 0;  // AppletType_Application (libnx)

inline bool word_on(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }
inline bool words_on(const char* ours, const char* nativeu) { return word_on(ours) || word_on(nativeu); }

inline bool has_arg(const std::vector<std::string>& args, std::string_view tok) {
    for (size_t i = 1; i < args.size(); i++)
        if (args[i] == tok) return true;
    return false;
}
// "--name=value" in args[1..] -> value ("" when missing)
inline std::string arg_value(const std::vector<std::string>& args, std::string_view name) {
    for (size_t i = 1; i < args.size(); i++) {
        const std::string& a = args[i];
        if (a.size() > name.size() && a.compare(0, name.size(), name) == 0 && a[name.size()] == '=')
            return a.substr(name.size() + 1);
    }
    return {};
}
// The loader really is the kit (envGetLoaderInfo text carries kLoaderTag): a second check before the game hands the
// kit's exit sentinel to a loader (a stock hbloader would fail to load it).
inline bool loader_is_kit(const char* info, uint64_t size) {
    if (info == nullptr || size == 0) return false;
    return std::string_view(info, size_t(size)).find(kLoaderTag) != std::string_view::npos;
}

enum class Exit : uint8_t { none, next_load, restart };
struct ExitIn {
    bool remote = false;         // the agent gave a way home (--remote-home / YEXP_NEXT_LOAD)
    bool has_next_load = false;  // envHasNextLoad()
    bool word = false;           // YEXP_REMOTE_FRESH=1 / NWIIU_NX_REMOTE_FRESH=1
    bool kit = false;            // --remote-kit=agent1 in this process's argv AND loader_is_kit()
    int applet_type = -1;        // appletGetAppletType()
};
struct ExitPlan {
    Exit how = Exit::none;
    const char* why = "";
};
inline ExitPlan decide(const ExitIn& in) {
    if (!in.remote) return {Exit::none, "no agent to go back to"};
    if (!in.has_next_load) return {Exit::none, "loader has no next-load"};
    if (!in.word) return {Exit::next_load, "fresh word off"};
    if (!in.kit) return {Exit::next_load, "fresh word on but no agent-boot kit: next load"};
    if (in.applet_type != kAppletApplication) return {Exit::next_load, "not an Application: next load"};
    return {Exit::restart, "fresh process via appletRestartProgram"};
}

// The exit reason -> nxremote's last.txt status set (ok | takeover | timeout | error | aborted:<step>). The two ways a
// run is meant to end (the timed exit, the player's chord) are ok; the watchdog is a timeout; anything else an error.
inline const char* status_of(std::string_view reason) {
    if (reason == "YEXP_EXIT_FAIL_WHEN") return "aborted:goal-fail";  // (goal stops) the run's answer is no
    if (reason == "YEXP_EXIT_WHEN" || reason == "PMCS_PORT_COMPLETE" || reason == "YEXP_EXIT_AFTER_S" || reason == "exit chord")
        return "ok";
    if (reason.rfind("watchdog", 0) == 0) return "timeout";
    return "error";
}
// goal_bad (yexp_goal.h problems()): a clean end with a goal clause that was never checked is not ok
inline const char* status_of(std::string_view reason, bool goal_bad) {
    const std::string_view s = status_of(reason);
    return goal_bad && s == "ok" ? "aborted:goal-bad" : status_of(reason);
}

// (swhd-base shared1) YEXP_PACK_REQUIRED=1 (unattended queue arms): a run whose precompiled shader pack is missing,
// unreadable or not this NRO's leaves at boot (status error, reason "pack required: <what>") instead of compiling every
// shader live (a live-compile run is no measurement, and pmcs-up once hit a GPU fault that way). Unset / "0": the old
// behaviour (the PACK MISMATCH line, live compiles) for playtests.
inline constexpr const char* kPackWord = "YEXP_PACK_REQUIRED";
enum class Pack : uint8_t { ok, missing, unreadable, mismatch };
inline bool pack_gate_leaves(const char* word, Pack p) { return word_on(word) && p != Pack::ok; }
inline const char* pack_reason(Pack p) {
    switch (p) {
    case Pack::missing: return "pack required: no pack";
    case Pack::unreadable: return "pack required: pack unreadable";
    case Pack::mismatch: return "pack required: pack not this NRO's";
    default: return "";
    }
}

// A record field: printable ASCII without spaces ('_' instead), "-" when empty, max 96 bytes (nxremote's rule).
inline std::string field(std::string_view v) {
    if (v.empty()) return "-";
    std::string out;
    for (char c : v.substr(0, 96)) out += (c > ' ' && c <= '~') ? c : '_';
    return out;
}
// the last path part: "sdmc:/nxport/runs/yexp-1798480841" -> "yexp-1798480841"
inline std::string_view leaf(std::string_view p) {
    const size_t s = p.rfind('/');
    return s == std::string_view::npos ? p : p.substr(s + 1);
}
// the arm (--overlay=.../arms/<arm>) and the build (".../builds/<sha16>.nro" in argv[0]) as the agent launched them
inline std::string arm_of(const std::vector<std::string>& args) { return std::string(leaf(arg_value(args, "--overlay"))); }
inline std::string build_of(const std::vector<std::string>& args) {
    if (args.empty()) return {};
    std::string_view b = leaf(args[0]);
    if (b.size() > 4 && b.substr(b.size() - 4) == ".nro") b.remove_suffix(4);
    return std::string(b);
}
inline std::string format_record(uint64_t t, std::string_view id, std::string_view arm, std::string_view build,
                                 std::string_view status, int exit_code, std::string_view run) {
    char head[32];
    std::snprintf(head, sizeof head, "t=%llu", (unsigned long long)t);
    return std::string(head) + " id=" + field(id) + " arm=" + field(arm) + " build=" + field(build) + " status=" +
           field(status) + " exit=" + std::to_string(exit_code) + " run=" + field(leaf(run)) + " report=-\n";
}

// The launch parameter for the restarted program (<= kMaxParam, printable).
inline std::string restart_param(std::string_view id, std::string_view status) {
    std::string s = "nxfresh1 from=yexp id=" + std::string(id.substr(0, 16)) + " status=" + std::string(status.substr(0, 32));
    for (char& c : s)
        if (c < ' ' || c > '~') c = '_';
    if (s.size() > kMaxParam) s.resize(kMaxParam);
    return s;
}
// after appletRestartProgram: ok -> the kit's exit sentinel; failed -> the old next load home
inline const char* after_restart(bool rc_ok, const char* home) { return rc_ok ? kExitNro : home; }

}  // namespace yexp::fresh
