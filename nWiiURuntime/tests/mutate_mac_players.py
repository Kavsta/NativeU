#!/usr/bin/env python3
"""macyoshi2p: mutants of the NWIIU_PLAYERS code; each must make mac_players_test fail.

  mutate_mac_players.py pure  [CXX]          mac_players.h mutants, the pure test built standalone (seconds)
  mutate_mac_players.py guest BUILD_DIR      cafe_padscore.cpp mutants, `cmake --build BUILD_DIR --target
                                             mac_players_test` + run (rebuilds one TU + relinks)

Every mutant is applied to the source in place and the file is restored afterwards (also on Ctrl+C).
"""
import os
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
RT = HERE.parent
HDR = RT / "include/runtime/mac_players.h"
PAD = RT / "src/cafe_padscore.cpp"

PURE = [
    ("P1 refill off", "if (allow_p1 && !slots_[0].live && !held(0, now_ms)) return 0;\n        for", "if (false) return 0;\n        for"),
    ("no P1 hold", "if (allow_p1 && !slots_[0].live && !held(0, now_ms)) return 0;\n        for", "if (allow_p1 && !slots_[0].live) return 0;\n        for"),
    ("hold forever", "now_ms - slot.left_ms < kHoldMs;", "true;"),
    ("no alias merge", "if (primary != 0) {\n            aliases_.push_back", "if (false) {\n            aliases_.push_back"),
    ("merge same driver", "a.backend != b.backend && a.id != b.id", "a.id != b.id"),
    ("alias any pad", "if (aliases_[i].primary != id) continue;", ""),
    ("no takeover", "                assigner_.take_over(slot, keep);\n                place(keep, slot);\n                return;", "                (void)keep;"),
    ("late add kept", "if (!backend_.present(id)) return;", ""),
    ("no tick promote", "        promote_waiting();  // a held slot", "        // a held slot"),
    ("pin off", "if (!pinned) allow_p1 = false;", ""),
    ("no return to own slot", "slot.key == device.key &&\n                slot.kind == device.kind", "slot.key == device.key && false &&\n                slot.kind == device.kind"),
    ("kind ignored on return", "slot.key == device.key &&\n                slot.kind == device.kind", "slot.key == device.key &&\n                true"),
    ("freed before never-used", "if (!slots_[s].used) return s;", "if (!slots_[s].live) return s;"),
    ("no free slot reuse", "        for (int s = 1; s < max_; ++s) {\n            if (!slots_[s].live) return s;\n        }\n        if (allow_p1", "        if (allow_p1"),
    ("removed keeps live", "            slots_[s].live = false;\n", ""),
    ("waiting not dropped", "waiting_.erase(waiting_.begin() + static_cast<long>(i));\n                return -1;", "return -1;"),
    ("promote off", "if (waiting_.empty()) return -1;", "return -1;"),
    ("players clamp", "return n > kMaxPlayers ? kMaxPlayers : n;", "return n;"),
    ("players 1 parse", "value[1] != '\\0') return 1;", "value[1] != '\\0') return 2;"),
    ("gamepad mode offset", "static_cast<int>(chan) + 1;", "static_cast<int>(chan);"),
    ("channel limit", "return p < players ? p : -1;", "return p <= players ? p : -1;"),
    ("notifier repeats", "reported[chan] == connected) return false;", "false) return false;"),
    ("reason swapped", "*reason = connected ? kConnected : kDisconnected;", "*reason = connected ? kDisconnected : kConnected;"),
    ("synth may take P1", "assigner_.added(synth, false, now_ms_)", "assigner_.added(synth, true, now_ms_)"),
    ("synth no index lag", "static_cast<uint64_t>(index < 0 ? 0 : index) * 1200u", "0u"),
    ("later synth never added", "synth_added_ < synth_count_", "synth_added_ < 1"),
    ("synth count ignored", "synth_count_ = synth_count < 1 ? 1 : (synth_count > kMaxPlayers - 1 ? kMaxPlayers - 1 : synth_count);", "synth_count_ = 1;"),
    ("synth no A", "if (t % 1000 < 150) in.buttons |= vpad_button::a;", ""),
    ("synth no walk-back", "phase < 1800 ? 1.0f : -1.0f", "1.0f"),
    ("opens P1", "if (s >= 1 && !is_synth(device.id) && handles_[s] == nullptr)", "if (!is_synth(device.id) && handles_[s] == nullptr)"),
    ("no close on remove", "if (handles_[s] != nullptr) backend_.close(handles_[s]);\n            handles_[s] = nullptr;", "handles_[s] = nullptr;"),
    ("added not idempotent", "if (assigner_.device(s) == id) return;", "(void)s;"),
    ("read P1", "if (p < 1 || p >= assigner_.max_players()", "if (p < 0 || p >= assigner_.max_players()"),
    ("no joycon swap", "        if (is_joycon(device.kind)) {\n            for (int j", "        if (false) {\n            for (int j"),
    ("swap window unbounded", "now_ms - slot.left_ms <= kJoyconSwapMs", "true"),
    ("swap takes any kind", "if (slot.used && !slot.live && is_joycon(slot.kind) &&", "if (slot.used && !slot.live &&"),
    ("force no-op", "        unknown[chan] = false;\n        reported[chan] = connected;\n        *reason", "        unknown[chan] = false;\n        return false;\n        *reason"),
    ("no player lights", "if (s >= 1 && handles_[s] != nullptr) backend_.set_player(handles_[s], s);", ""),
    ("no destructor close", "if (h != nullptr) backend_.close(h);\n            h = nullptr;", "h = nullptr;"),
]

GUEST = [
    ("tick off", "    if (players_count() <= 1) {\n        return;\n    }\n    struct Call", "    return;\n    struct Call"),
    ("no callback wait", "if (callback == 0 || !(notifier_.unknown[chan]", "if (!(notifier_.unknown[chan]"),
    ("drop ignored", "const bool connected = present && !chan_dropped_[chan];", "const bool connected = present;"),
    ("no button reconnect", "if (chan_dropped_[chan] && present && kpad_pro::from_vpad(input.vpad_buttons) != 0) {", "if (false) {"),
    ("read ignores drop", "connected = !chan_dropped_[chan] && player_input(chan, input);", "connected = player_input(chan, input);"),
    ("no 1 ms spacing", "take = chan_reader_[chan].take(now, length);", "take = length != 0;"),
    ("err codes swapped", "connected ? kpad_pro::kErrNoSampleData\n                                                           : kpad_pro::kErrNoController", "connected ? kpad_pro::kErrNoController\n                                                           : kpad_pro::kErrNoSampleData"),
    ("pro mode ignored", "kpad_pro_mode() != kpad_pro::Mode::off, count);", "false, count);"),
    ("registration no re-tell", "                notifier_.reported[channel] = false;", ""),
    ("WPADDisconnect ignored", "                    chan_dropped_[cpu.gpr[3]] = true;", ""),
    ("connected ignores drop", "    return !chan_dropped_[chan] && player_input(chan, unused);", "    return player_input(chan, unused);"),
    ("re-register re-tells", "channel_player(channel) >= 0 && callback != previous", "channel_player(channel) >= 0"),
    ("state load ignored", "    notifier_.unknown.fill(true);\n", ""),
    ("KPADReadEx no tick", "            players_tick();  // macyoshi2p (no-op with NWIIU_PLAYERS <= 1)\n            if (cpu.gpr[3] < 4 && channel_player(cpu.gpr[3]) >= 0) {\n                cpu.gpr[3] = read_player(memory, cpu.pc, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6]);", "            if (cpu.gpr[3] < 4 && channel_player(cpu.gpr[3]) >= 0) {\n                cpu.gpr[3] = read_player(memory, cpu.pc, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6]);"),
]


def run(cmd, **kw):
    return subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **kw).returncode


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "pure"
    if mode == "pure":
        target, mutants = HDR, PURE
        cxx = sys.argv[2] if len(sys.argv) > 2 else os.environ.get("CXX", "clang++")
        out = pathlib.Path(os.environ.get("TMPDIR", "/tmp")) / "mac_players_mut"
        inc = [f"-I{RT / 'include'}", f"-I{RT.parent / 'nWiiUAnalyzer/include'}",
               f"-I{RT.parent / 'nWiiUAnalyzer/tests'}", "-I/opt/homebrew/include"]
        def test():
            if run([cxx, "-std=c++20", "-DMAC_PLAYERS_PURE", *inc, str(HERE / "mac_players_test.cpp"),
                    "-L/opt/homebrew/lib", "-lz", "-o", str(out)]) != 0:
                return "build-fail"
            return "pass" if run([str(out)], timeout=60) == 0 else "fail"
    else:
        target, mutants = PAD, GUEST
        build = sys.argv[2]
        def test():
            if run(["cmake", "--build", build, "--target", "mac_players_test"]) != 0:
                return "build-fail"
            exe = next(pathlib.Path(build).rglob("mac_players_test"), None)
            return "pass" if exe and run([str(exe)], timeout=120) == 0 else "fail"
    original = target.read_text()
    assert test() == "pass", "the unmutated test must pass first"
    killed = 0
    try:
        for name, old, new in mutants:
            if old not in original:
                print(f"MISSING  {name}")
                continue
            target.write_text(original.replace(old, new, 1))
            r = test()
            ok = r != "pass"
            killed += ok
            print(f"{'KILLED ' if ok else 'SURVIVED'} {name} ({r})")
    finally:
        target.write_text(original)
        if mode != "pure":
            run(["cmake", "--build", build, "--target", "mac_players_test"])
    print(f"{killed}/{len(mutants)} killed")
    return 0 if killed == len(mutants) else 1


if __name__ == "__main__":
    sys.exit(main())
