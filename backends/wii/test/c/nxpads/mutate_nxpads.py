#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Mutation check of nx_pads.c's nxinput lines (other_players, the player 1 branch of pads_poll, nx_pads_stop): one
# line changed in a temporary copy at a time; checks.c or the golden comparison must fail for each.
# Usage: mutate_nxpads.py [nx_pads.c]. Exit 0 when every mutation is caught.
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import build  # noqa: E402

# (name, the text, its replacement); the text must be in the source exactly once.
# Left out as equivalent: state.triggers[] (ZL / ZR) in other_players, which nothing reads (pad_map.c works from the
# PAD_ZL / PAD_ZR button bits only); and motion_sample's style from players[0] vs the default pad minus handheld:
# that branch runs only with player 1 on No1, where both are No1's style.
MUTATIONS = [
    # (boomblox-switch-1231) the pointer glue
    ("P1 pointer never sent", "pointer_poll(player, sampled ? motion_accel : 0, sampled ? motion_gyro : 0, state.right, pressed, sideways, layout);", ";"),
    ("P1 pointer without its sample", "pointer_poll(player, sampled ? motion_accel : 0, sampled ? motion_gyro : 0,", "pointer_poll(player, 0, 0,"),
    ("P1 pointer reads the left stick", "sampled ? motion_gyro : 0, state.right, pressed", "sampled ? motion_gyro : 0, state.left, pressed"),
    ("P1 recentre never pressed", "sampled ? motion_gyro : 0, state.right, pressed, sideways", "sampled ? motion_gyro : 0, state.right, 0, sideways"),
    ("other players' pointer never sent", "pointer_poll(player, sample ? accel : 0, sample ? gyro : 0, state.right, pressed, sideways, layout);", ";"),
    ("route pointer does not win", "if (known && !strncmp(bare, \"pointer\", 7)) pointer_scripted = 1;", ";"),
    ("pointer sent to player 0 only", "    input_pointer(player, out[0], out[1]);", "    input_pointer(0, out[0], out[1]);"),
    ("pointer words not read", "getenv(\"NX_POINTER\"), getenv(\"NX_POINTER_SPEED\")", "0, getenv(\"NX_POINTER_SPEED\")"),
    ("P2 motion not sent", "      input_motion(player, remote, sideways && motion_front_left ? -roll : roll);\n      for (int i = 0; i < 3; i++) turn[i] = gyro[i] - pp->bias[i];",
     "      for (int i = 0; i < 3; i++) turn[i] = gyro[i] - pp->bias[i];"),
    ("P2 reads No1's sensor", "R_FAILED(hidGetSixAxisSensorHandles(handles, count, nxp_npad_id(d), tag))", "R_FAILED(hidGetSixAxisSensorHandles(handles, count, nxp_npad_id(0), tag))"),
    ("handheld P2 sensor ignored", "(P1 may use it too)\n    if (!motion_handheld_started) return 0;", "(P1 may use it too)\n    return 0;"),
    ("P2 roll from the pointer's gravity", "      const PadPointer *pp = &other_motion[player];", "      const PadPointer *pp = &pointers[player].pad;"),
    ("p2 route pointer not seen", "if (sscanf(command, \" p%d %n\", &number, &skipped) == 1 && skipped) bare = command + skipped;", ";"),
    ("motion off still reads P2", "if (!motion_on || d < 0 ||", "if (d < 0 ||"),
    ("P1 also run as an other player", "for (int player = 1; player < nxp_players;", "for (int player = 0; player < nxp_players;"),
    ("join state never remembered", "nxp_joined[player] = p->connected;", "nxp_joined[player] = 0;"),
    ("no release before the disconnect", "if (!p->connected) nxp_release(player);", ";"),
    ("release keeps the sticks", "  input_classic_sticks(player, centre, centre);\n  input_nunchuk_stick(player, 0, 0);\n  if (player > 0)",
     "  if (player > 0)"),
    ("release keeps the last buttons", "if (player > 0) nxp_last_buttons[player] = 0, nxp_last_stick[player] = 0;", ";"),
    ("a leave connects", "input_connect(player, p->connected);", "input_connect(player, 1);"),
    ("single keeps its attachment", "input_attach(player, ATTACHMENT_NONE);", "(void)0;"),
    ("saved attachment not restored", "else input_attach(player, nxp_saved_attachment[player]);", "else (void)0;"),
    ("single not turned sideways", "int sideways = p->single || settings->sideways;", "int sideways = settings->sideways;"),
    ("P2 gets P1's buttons", "state.buttons = nx_pad_buttons(p->buttons);", "state.buttons = nx_pad_buttons(nxp.core.players[0].buttons);"),
    ("right stick y wrong", "state.right[1] = p->ry;\n    state.stick", "state.right[1] = p->ly;\n    state.stick"),
    ("shake repeats while held", "nxp_last_buttons[player] = state.buttons;", ";"),
    ("P2's nunchuk stick to P1", "input_nunchuk_stick(player, state.left[0], state.left[1]);\n    if (pressed",
     "input_nunchuk_stick(0, state.left[0], state.left[1]);\n    if (pressed"),
    ("other players never run", "    other_players();\n", "\n"),
    ("stop skipped with 2 players", "if (nxp_players > 1) nxp_host_stop(&nxp, nxp_log_line", "if (nxp_players > 2) nxp_host_stop(&nxp, nxp_log_line"),
    ("stop does nothing", "nxp_host_stop(&nxp, nxp_log_line, 0);", ";"),
    ("nxplayers path with NX_PLAYERS=1", "if (nxp_players > 1) {\n    NxpAction", "if (nxp_players > 0) {\n    NxpAction"),
    ("applet releases P1 only", "for (int i = 0; i < nxp_players; i++) nxp_release(i);",
     "for (int i = 0; i < 1; i++) nxp_release(i);"),
    # review 12-30 fixes
    ("exit combos from P1 only", "nx_exit_keys(held | others_held,", "nx_exit_keys(held,"),
    ("no exit combos while P1 is away", "(void)nx_remote_buttons(nx_exit_keys(others_held,", "(void)(0 && nx_exit_keys(others_held,"),
    ("others' buttons not gathered", "others_held |= nxp.core.players[i].buttons;", ";"),
    ("tilt latched off No1", "if (nxp_p1_motion && motion_sample(player, sideways))", "if (!nxp_p1_motion) return 0;\n  if (motion_sample(player, sideways))"),
    ("sensor of the default pad", "if (nxp_players > 1 ? nxp.core.players[0].device == NXP_HANDHELD : padIsHandheld(&pad)) {", "if (padIsHandheld(&pad)) {"),
    ("quiet stop does nothing", "if (nxp_players > 1) nxp_host_stop(&nxp, 0, 0);", ";"),
    ("applet poll goes on", "nxp_host_act(&nxp, act, nxp_log_line, 0);\n      return;", "nxp_host_act(&nxp, act, nxp_log_line, 0);"),
    ("motion whatever P1's device", "nxp_p1_motion = p1->device == NXP_HANDHELD || p1->device == 0;", "nxp_p1_motion = 1;"),
    ("P1 released every poll", "if (p1_was) nxp_release(0);", "nxp_release(0);"),
    ("P1 never released again", "p1_was = 1;\n    if (p1->single", "if (p1->single"),
    ("P1 single keeps its attachment", "input_attach(0, ATTACHMENT_NONE);", "(void)0;"),
    ("P1 single not turned", "int single_joycon = p1 ? p1->single :", "int single_joycon = p1 ? 0 :"),
    ("P1 reads the default pad's buttons", "uint64_t held = p1 ? p1->buttons : padGetButtons(&pad);", "uint64_t held = padGetButtons(&pad);"),
    ("P1 reads the default pad's sticks", "if (p1) state.left[0] = p1->lx", "if (0) state.left[0] = p1->lx"),
    # (boomblox-nxmeter-1231) the throw meter and the route's right stick
    ("P1 meter not run", "input_pad_buttons(player, nxmeter_poll(&meters[0], player, controllers_motion(),",
     "input_pad_buttons(player, nxmeter_poll(&meters[0], player, 0,"),
    ("P1 throw button shakes", "if (pressed & pad_shake_buttons(layout, &settings->buttons) & ~throw_button) input_shake(player);\n  int sampled",
     "if (pressed & pad_shake_buttons(layout, &settings->buttons)) input_shake(player);\n  int sampled"),
    ("other players' meter not run", "input_pad_buttons(player, nxmeter_poll(&meters[player], player, controllers_motion(),",
     "input_pad_buttons(player, nxmeter_poll(&meters[player], player, 0,"),
    ("other players' meter is P1's", "nxmeter_poll(&meters[player], player,", "nxmeter_poll(&meters[0], player,"),
    ("other players' throw button shakes", "    if (pressed & pad_shake_buttons(layout, &settings->buttons) & ~throw_button) input_shake(player);\n    // (boomblox",
     "    if (pressed & pad_shake_buttons(layout, &settings->buttons)) input_shake(player);\n    // (boomblox"),
    ("leave keeps the meter", "  nxmeter_leave(&meters[player], player);  // (boomblox-nxmeter-1231)", "  //"),
    ("hint never ticks", "  throw_meter_hint_tick(poll_seconds);", "  (void)0;"),
    ("meter time never moves", "  poll_seconds = meter_tick ? (float)armTicksToNs(now - meter_tick) / 1e9f : 0;", "  poll_seconds = 0;"),
    ("no P1 join line", "  nxmeter_join_log(0, controllers_motion());", "  (void)0;"),
    ("no other join line", "      if (p->connected) nxmeter_join_log(player, controllers_motion());", "      ;"),
    ("route rstick ignored", "  if (script_rstick_on) state.right[0] = script_rstick[0], state.right[1] = script_rstick[1];", "  ;"),
    ("P1 gone keeps A held", "      nxmeter_leave(&meters[0], 0);\n      input_pad_buttons(0, 0);", "      nxmeter_leave(&meters[0], 0);"),
    ("route rstick never centred", "    script_rstick_on = x != 0 || y != 0;", "    script_rstick_on = 1;"),
]


def caught(folder, index, text, objs, old_logs, checks_only=False):
    """What caught this source, or "" when nothing did."""
    try:
        checks = build.program(folder, f"checks{index}", "checks.c", text, objs)
        golden = build.program(folder, f"golden{index}", "golden.c", text, objs)
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"mutation {index} does not compile:\n{error.stderr[-2000:]}")
    try:
        if subprocess.run([str(checks)], capture_output=True, timeout=30).returncode:
            return "checks"
        for scenario, log in old_logs.items():
            if build.golden_log(golden, scenario) != log:
                return "golden"
    except (subprocess.TimeoutExpired, subprocess.CalledProcessError):
        return "died"
    return ""


def main():
    source = (Path(sys.argv[1]) if len(sys.argv) > 1 else build.SRC / "nx_pads.c").read_text()
    survivors = []
    with tempfile.TemporaryDirectory() as folder:
        objs = build.objects(folder)
        plain = build.program(folder, "plain", "golden.c", source, objs)
        logs = {s: build.golden_log(plain, s) for s in build.scenarios(plain)}
        if caught(folder, "base", source, objs, logs):
            raise SystemExit("the unchanged source already fails")
        for index, (name, old, new) in enumerate(MUTATIONS):
            if source.count(old) != 1:
                raise SystemExit(f"mutation '{name}': its text is there {source.count(old)} times")
            by = caught(folder, index, source.replace(old, new), objs, logs)
            print(f"{'caught (' + by + ')' if by else 'SURVIVED'}: {name}")
            if not by:
                survivors.append(name)
    print(f"mutation score: {len(MUTATIONS) - len(survivors)}/{len(MUTATIONS)}")
    return 1 if survivors else 0


if __name__ == "__main__":
    sys.exit(main())
