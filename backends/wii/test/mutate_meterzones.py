# SPDX-License-Identifier: MPL-2.0
# (boomblox-meterzones-0102) Mutation check for the throw meter's parts and smooth marker (swing.c, hud.c), the gyro
# choices (gyro_prefs.c, pad_map.c's inverted axes) and the settings screen (settings_menu.c): each mutation breaks one
# rule in a temporary copy of the runtime (the tree is never touched); the C tests must then fail. Exit 0 = all killed.
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
RUNTIME = HERE.parent / "recomp/runtime"
FLAGS = ["-w", "-O1", "-fwrapv", f"-I{HERE}", "-I/opt/homebrew/include", "-I/usr/local/include", "-lm"]

TESTS = {
    "swing": ("test_swing.c", ["swing.c", "input.c", "pad_map.c"]),
    "hud": ("test_hud.c", ["hud.c", "swing.c", "input.c", "settings_menu.c", "gyro_prefs.c", "pad_map.c"]),
    "menu": ("test_settings_menu.c", ["settings_menu.c", "gyro_prefs.c", "pad_map.c"]),
    "padmap": ("test_pad_map.c", ["pad_map.c"]),
}

MUTANTS = [
    # file, name, old, new, tests
    ("swing.c", "zones ignored", "*medium_from = throw_meter_strength(1 - light, curve);", "*medium_from = 1.0f / 3;", ["swing", "hud"]),
    ("swing.c", "red start wrong", "*strong_from = throw_meter_strength(red, curve);", "*strong_from = 2.0f / 3;", ["swing", "hud"]),
    ("swing.c", "zone >= to >", "return strength >= strong_from ? METER_STRONG", "return strength > strong_from ? METER_STRONG", ["swing"]),
    ("swing.c", "no light gap", "settings->medium_g - METER_ZONE_GAP_G", "settings->medium_g", ["swing"]),
    ("swing.c", "no medium gap", "strong_from_g - METER_ZONE_GAP_G);", "strong_from_g);", ["swing"]),
    ("swing.c", "strong from medium", "between(strong_from_g, strong_g,", "between(medium_from_g, strong_g,", ["swing"]),
    ("swing.c", "no clamp", "float strong_from_g = fmaxf(fminf(settings->strong_from_g, settings->strong_g), medium_from_g);", "float strong_from_g = settings->strong_from_g;", ["swing"]),
    ("swing.c", "release time dropped", "    meter->seconds += seconds;\n    meter->position", "    meter->position", ["swing"]),
    ("settings_menu.c", "close keeps no swallow", "    if (menu.kept[p] & menu.button) menu.swallow[p] = 1;\n", "", ["menu"]),
    ("swing.c", "red may vanish", "1 - light - medium >= METER_ZONE_SMALLEST - 1e-6f", "1 - light - medium >= 0", ["swing"]),
    ("swing.c", "tiny light ok", "return light >= METER_ZONE_SMALLEST && light <= 0.9f", "return light >= 0 && light <= 0.9f", ["swing"]),
    ("swing.c", "junk after zones", "if (*end || !isfinite(light)", "if (!isfinite(light)", ["swing"]),
    ("swing.c", "default zones thirds", "settings->meter_zones[0] = METER_ZONE_LIGHT_DEFAULT;", "settings->meter_zones[0] = 1.0f / 3;", ["swing", "hud"]),
    ("swing.c", "published zones dropped", ".medium_from = medium_from, .strong_from = strong_from,", "", ["hud"]),
    ("swing.c", "marker not moved on", "copy.position = throw_meter_position(copy.seconds + (float)ahead, copy.sweep);", "", ["swing"]),
    ("swing.c", "no ahead cap", "if (ahead > THROW_METER_AHEAD) ahead = THROW_METER_AHEAD;", "", ["swing"]),
    ("swing.c", "strength not moved on", "copy.strength = throw_meter_strength(copy.position, copy.curve);", "", ["swing"]),
    ("swing.c", "moves after let go", "if (copy.visible && copy.held && copy.sweep > 0", "if (copy.visible && copy.sweep > 0", ["swing"]),
    ("hud.c", "colours by thirds", "return colors[zone_of(view, strength)];", "return colors[strength >= 2.0f / 3 ? 2 : strength >= 1.0f / 3];", ["hud"]),
    ("hud.c", "label by thirds", "return names[zone_of(view, strength)];", "return names[strength >= 2.0f / 3 ? 2 : strength >= 1.0f / 3];", ["hud"]),
    ("hud.c", "menu over meter lost", "    if (hud_menu_canvas(&menu, from, &canvas)) draw(&canvas, from);\n    return;", "    if (hud_menu_canvas(&menu, from, &canvas)) draw(&canvas, from);", ["hud"]),
    ("hud.c", "no chosen colour", "uint32_t color = row == view->row ? CHOSEN : TEXT;", "uint32_t color = TEXT;", ["hud"]),
    ("hud.c", "hint while open", "if (!view->hint || view->open || !view->button[0]) return 0;\n  GxRectangle area = visible(from);\n  if (area.width < 128",
     "if (!view->hint || !view->button[0]) return 0;\n  GxRectangle area = visible(from);\n  if (area.width < 128", ["hud"]),
    ("pad_map.c", "invert x lost", "  if (pointer->invert_x) yaw = -yaw;\n", "", ["padmap"]),
    ("pad_map.c", "invert y lost", "  if (pointer->invert_y) pitch = -pitch;\n", "", ["padmap"]),
    ("gyro_prefs.c", "scale table shifted", "return scales[sensitivity - 1];", "return scales[sensitivity > 1 ? sensitivity - 2 : 0];", ["menu"]),
    ("gyro_prefs.c", "steps unbounded", "step >= GYRO_SENSITIVITY_MIN && step <= GYRO_SENSITIVITY_MAX) pref->sensitivity", "step >= 0) pref->sensitivity", ["menu"]),
    ("gyro_prefs.c", "player 9 taken", "number >= 1 && number <= GYRO_PREFS_PLAYERS ? number - 1 : -1", "number >= 1 ? (number - 1) % GYRO_PREFS_PLAYERS : -1", ["menu"]),
    ("gyro_prefs.c", "temp not renamed", "ok = rename(temporary, path) == 0;", "ok = 1;", ["menu"]),
    ("gyro_prefs.c", "word ignored", "if (word && *word) {\n    snprintf(out, bytes, \"%s\", word);", "if (0) {\n    snprintf(out, bytes, \"%s\", word);", ["menu"]),
    ("settings_menu.c", "word ignored", "if (word && !strcmp(word, \"0\")) on = 0;", "", ["menu"]),
    ("settings_menu.c", "no tap", "if (!menu.chorded[player] && !(pressed & ~menu.button)) menu.tap_left[player] = SETTINGS_TAP_SECONDS;", "", ["menu"]),
    ("settings_menu.c", "tap after chord", "if (!menu.chorded[player] && !(pressed & ~menu.button)) menu.tap_left", "if (1) menu.tap_left", ["menu"]),
    ("settings_menu.c", "chord opens", "} else if (!menu.chorded[player] && (menu.held[player] += seconds)", "} else if ((menu.held[player] += seconds)", ["menu"]),
    ("settings_menu.c", "button leaks", "  out = buttons & ~menu.button & ~menu.kept[player];", "  out = buttons & ~menu.kept[player];", ["menu"]),
    ("settings_menu.c", "closing press leaks", "  menu.kept[player] &= buttons;\n", "  menu.kept[player] = 0;\n", ["menu"]),
    ("settings_menu.c", "others steer", "if (player == menu.opener) drive_locked(", "if (1) drive_locked(", ["menu"]),
    ("settings_menu.c", "opening press closes", "drive_locked(pressed & ~(menu.swallow[player] ? menu.button : 0));", "drive_locked(buttons);", ["menu"]),
    ("settings_menu.c", "no save", "    gyro_prefs_save_running();\n", "", ["menu"]),
    ("settings_menu.c", "always save", "  if (menu.dirty) {\n    menu.dirty = 0;", "  if (1) {\n    menu.dirty = 0;", ["menu"]),
    ("settings_menu.c", "speed unbounded", "if (step < GYRO_SENSITIVITY_MIN || step > GYRO_SENSITIVITY_MAX) return;", "", ["menu"]),
    ("settings_menu.c", "no wrap up", "menu.row = (menu.row + MENU_ROWS - 1) % MENU_ROWS;", "menu.row = menu.row > 0 ? menu.row - 1 : 0;", ["menu"]),
    ("settings_menu.c", "not live", "  gyro_prefs_set_player(menu.player, p);\n", "", ["menu"]),
    ("settings_menu.c", "leave keeps open", "  if (menu.open && menu.opener == player) {\n    close_locked();", "  if (0) {\n    close_locked();", ["menu"]),
    ("settings_menu.c", "hint every read", "!menu.hint_shown && strstr(name, menu.title_file)", "strstr(name, menu.title_file)", ["menu"]),
    ("settings_menu.c", "sticks reach game", "state->left[0] = state->left[1] = state->right[0] = state->right[1] = 0;", "", ["menu"]),
    ("settings_menu.c", "stick doesn't steer", "uint32_t steer = settings_menu_is_open() ? state->stick : 0;", "uint32_t steer = 0;", ["menu"]),
]


def passes(runtime, test, folder):
    source, files = TESTS[test]
    program = Path(folder) / f"t_{test}"
    built = subprocess.run(["clang", str(HERE / "c" / source), *[str(runtime / f) for f in files], f"-I{runtime}", *FLAGS, "-o", str(program)],
                           capture_output=True, text=True)
    if built.returncode:
        return False
    scratch = Path(folder) / "scratch"
    scratch.mkdir(exist_ok=True)
    try:
        run = subprocess.run([str(program), str(scratch)], capture_output=True, text=True, timeout=60, cwd=scratch)
    except subprocess.TimeoutExpired:
        return False
    return run.returncode == 0 and run.stdout.endswith("ok\n")


def main():
    survived = bad = 0
    with tempfile.TemporaryDirectory() as folder:
        plain = Path(folder) / "plain"
        shutil.copytree(RUNTIME, plain, ignore=shutil.ignore_patterns("data"))
        for test in TESTS:
            if not passes(plain, test, folder):
                print(f"the unmutated {test} test fails")
                return 1
        for file, name, old, new, tests in MUTANTS:
            text = (plain / file).read_text()
            if text.count(old) != 1:
                print(f"BAD MUTANT {file}: {name}: pattern found {text.count(old)} times")
                bad += 1
                continue
            mutated = Path(folder) / "mutated"
            if mutated.exists():
                shutil.rmtree(mutated)
            shutil.copytree(plain, mutated)
            (mutated / file).write_text(text.replace(old, new))
            alive = all(passes(mutated, t, folder) for t in tests)
            print(f"{'SURVIVED' if alive else 'killed'}: {file}: {name}")
            survived += alive
    print(f"{len(MUTANTS) - survived - bad}/{len(MUTANTS)} killed")
    return 1 if survived or bad else 0


if __name__ == "__main__":
    sys.exit(main())
