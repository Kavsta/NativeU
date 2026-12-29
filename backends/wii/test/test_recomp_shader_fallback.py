"""The missing-shader fallback (gx_tev_fallback_key, gx_shader.c's WII_RECOMP_SHADER_FALLBACK and
WII_RECOMP_SHADER_WITHHOLD, the pack tool's stand-in texts): test/c/test_shader_fallback.c on made-up
keys and a made-up backend, mutants of the runtime that the tests must catch, and the stand-in texts
through glslangValidator when the computer has one."""
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
RUNTIME = HERE.parent / "recomp" / "runtime"
SWITCH = HERE.parent / "platform" / "switch"
SOURCES = ["gx_shader.c", "gx_tev.c", "gx_hash.c"]

# Each must make a test fail: (file, text as written, text of the mutant).
MUTANTS = [
    ("gx_tev.c", "if (map < 0 && raster < 0) return 0;", "if (map < 0 && raster < -1) return 0;"),
    ("gx_tev.c", "if (wanted->depth_mode != DEPTH_OFF && wanted->depth_mode != DEPTH_FROZEN) return 0;", ""),
    ("gx_tev.c", "if (map < 0 && s->texture_on && !wanted->no_coordinates) map", "if (map < 0 && s->texture_on) map"),
    ("gx_tev.c", "if (raster < 0 && s->reads_raster && s->raster < RASTER_NONE) raster", "if (raster < 0 && s->reads_raster) raster"),
    ("gx_tev.c", "memset(out->stage, 0, sizeof out->stage);", "memset(out->stage, 0, sizeof out->stage[0]);"),
    ("gx_tev.c", "  out->wrap_output = 0;\n", ""),
    ("gx_tev.c", "out->projected = map < 0 ? 0 : (uint8_t)(wanted->projected & (1u << coordinate));", "out->projected = 0xff;"),
    ("gx_tev.c", "s->color_in[1] = COLOR_TEXTURE, s->color_in[2] = COLOR_RASTER;", "s->color_in[0] = COLOR_TEXTURE, s->color_in[2] = COLOR_RASTER;"),
    ("gx_tev.c", "s->alpha_in[3] = map >= 0 ? ALPHA_TEXTURE : ALPHA_RASTER;", "s->alpha_in[3] = ALPHA_ZERO;"),
    ("gx_tev.c", "    s->coordinate = (uint8_t)coordinate;\n    s->texture_swap", "    s->coordinate = 0;\n    s->texture_swap"),
    ("gx_shader.c", "fallback_on = word && word[0] == '1';", "fallback_on = 1;"),
    ("gx_shader.c", "int have = fallback_on && gx_tev_fallback_key(&key->tev, &reduced);", "int have = gx_tev_fallback_key(&key->tev, &reduced);"),
    ("gx_shader.c", "if (stage_missing(other, stand_in, 0)) other = 0;", ""),
    ("gx_shader.c", "return !shader || (gx_backend->stage_ok && !gx_backend->stage_ok(shader));", "return !shader;"),
    ("gx_shader.c", "      shader = other;\n", ""),
    ("gx_shader.c", "if (stage_missing(other, stand_in, 0)) other = 0;", "if (stage_missing(other, stand_in, 1)) other = 0;"),
    ("gx_shader.c", "if (gx_backend->stage_ok && gx_backend->stage_ok(shader)) shader = 0;", ""),
]


def build(folder, runtime=RUNTIME, sanitize=True):
    (folder / "GLFW").mkdir(exist_ok=True)
    (folder / "GLFW" / "glfw3.h").write_text("double glfwGetTime(void);\n")
    program = folder / "test_shader_fallback"
    flags = ["-fsanitize=address,undefined"] if sanitize else []
    built = subprocess.run(["clang", "-w", "-O1", *flags, f"-I{folder}", f"-I{runtime}", str(HERE / "c/test_shader_fallback.c"),
                            *[str(runtime / name) for name in SOURCES], "-o", str(program)], capture_output=True, text=True)
    return program if built.returncode == 0 else None, built.stderr


def run_all(program):
    """True when every mode passes."""
    env = {k: v for k, v in os.environ.items() if not k.startswith(("WII_RECOMP_SHADER", "NX_WII_SHADER"))}
    for arguments, words in ((["keys"], {}), (["flow", "0"], {}), (["flow", "0"], {"WII_RECOMP_SHADER_FALLBACK": "0"}),
                             (["flow", "1"], {"WII_RECOMP_SHADER_FALLBACK": "1"}), (["flow", "1"], {"NX_WII_SHADER_FALLBACK": "1"}),
                             (["withhold", "0"], {"WII_RECOMP_SHADER_WITHHOLD": "1"}),
                             (["withhold", "1"], {"WII_RECOMP_SHADER_WITHHOLD": "1", "WII_RECOMP_SHADER_FALLBACK": "1"})):
        ran = subprocess.run([str(program), *arguments], env={**env, **words}, capture_output=True, text=True)
        if ran.returncode != 0 or "ok" not in ran.stdout:
            return False, ran.stdout + ran.stderr
    return True, ""


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class ShaderFallback(unittest.TestCase):
    def test_keys_and_flow(self):
        with tempfile.TemporaryDirectory() as folder:
            program, errors = build(Path(folder))
            self.assertIsNotNone(program, errors)
            passed, output = run_all(program)
            self.assertTrue(passed, output)

    def test_off_is_the_default_and_logs_nothing(self):
        with tempfile.TemporaryDirectory() as folder:
            program, errors = build(Path(folder))
            self.assertIsNotNone(program, errors)
            env = {k: v for k, v in os.environ.items() if not k.startswith(("WII_RECOMP_SHADER", "NX_WII_SHADER"))}
            ran = subprocess.run([str(program), "flow", "0"], env=env, capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stdout)
            self.assertNotIn("fallback", ran.stderr)

    @unittest.skipUnless(shutil.which("glslangValidator"), "needs glslangValidator")
    def test_stand_in_texts_compile(self):
        prefix = ("#version 460\n#define GX_VARYING(n) layout(location = n)\n#define GX_BLOCK(n) layout(std140, binding = n)\n"
                  "#define GX_MAP(n) layout(binding = n)\n#define GX_DEPTH(z, w) ((z) + (w))\n#define GX_EARLY_TESTS\n"
                  "#define GX_BOUNDING_BOX layout(std430, binding = 7)\n")
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            program, errors = build(folder)
            self.assertIsNotNone(program, errors)
            texts = folder / "texts"
            texts.mkdir()
            subprocess.run([str(program), "dump", str(texts)], check=True, capture_output=True)
            sources = sorted(texts.glob("*.frag"))
            self.assertEqual(len(sources), 60)
            for source in sources:
                source.write_text(prefix + source.read_text())
                checked = subprocess.run([shutil.which("glslangValidator"), "-G", str(source)], capture_output=True, text=True, cwd=folder)
                self.assertEqual(checked.returncode, 0, checked.stdout + source.read_text())

    def test_mutants_are_caught(self):
        survivors = []
        for number, (name, written, mutant) in enumerate(MUTANTS):
            with tempfile.TemporaryDirectory() as folder:
                folder = Path(folder)
                copy = folder / "runtime"
                shutil.copytree(RUNTIME, copy, ignore=shutil.ignore_patterns("data", "win", "*.bin", "*.m"))
                text = (copy / name).read_text()
                self.assertEqual(text.count(written), 1, f"mutant {number}: {written!r} must appear once in {name}")
                (copy / name).write_text(text.replace(written, mutant))
                program, errors = build(folder, copy, sanitize=False)
                if program is None:
                    continue  # Doesn't build: caught.
                passed, _ = run_all(program)
                if passed:
                    survivors.append((number, name, written))
        self.assertEqual(survivors, [])

    def test_pack_tool_writes_the_stand_ins(self):
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            tool = folder / "texts"
            built = subprocess.run(["clang", "-w", "-O1", f"-I{RUNTIME}", str(SWITCH / "tools/wii_recipe_texts.c"), str(SWITCH / "src/nx_portable.c"),
                                    *[str(RUNTIME / name) for name in ("gx_tev.c", "gx_transform.c", "gx_light.c")], "-o", str(tool)],
                                   capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            sizer = folder / "sizer"
            (folder / "sizer.c").write_text('#include <stdio.h>\n#include <stddef.h>\n#include "gx_backend.h"\nint main(void) {\n'
                                            '  printf("%zu %zu %zu %zu %zu %zu\\n", sizeof(GxRecipe), offsetof(GxRecipe, tev), offsetof(TevKey, stages),\n'
                                            '         offsetof(TevKey, stage), sizeof(TevStage), offsetof(TevKey, alpha_test));\n'
                                            '  printf("%zu %zu %zu %zu %zu %zu\\n", offsetof(TevStage, color_in), offsetof(TevStage, alpha_in), offsetof(TevStage, reads_texture),\n'
                                            '         offsetof(TevStage, texture_on), offsetof(TevStage, reads_raster), offsetof(TevStage, raster));\n  return 0;\n}\n')
            subprocess.run(["clang", "-w", f"-I{RUNTIME}", str(folder / "sizer.c"), "-o", str(sizer)], check=True)
            lines = subprocess.run([str(sizer)], capture_output=True, text=True, check=True).stdout.split("\n")
            recipe_bytes, tev_at, stages_at, stage_at, stage_bytes, alpha_test_at = map(int, lines[0].split())
            color_in, alpha_in, reads_texture, texture_on, reads_raster, raster = map(int, lines[1].split())
            # Two recipes. A: two stages, a texture then a colour mixed in a way the stand-in doesn't keep.
            # B: one stage, a colour alone, with an alpha test. Stand-ins: A's, B's (B itself is not one: its
            # inputs differ), and each one's stage under the other's settings.
            def stage(recipe, index):
                return tev_at + stage_at + index * stage_bytes
            a = bytearray(recipe_bytes)
            a[tev_at + stages_at] = 2
            a[stage(a, 0) + reads_texture] = a[stage(a, 0) + texture_on] = 1
            a[stage(a, 0) + color_in + 3] = 8
            a[stage(a, 0) + alpha_in + 3] = 4
            a[stage(a, 1) + reads_raster] = 1
            a[stage(a, 1) + color_in:stage(a, 1) + color_in + 4] = bytes([10, 0, 13, 15])
            b = bytearray(recipe_bytes)
            b[tev_at + stages_at] = 1
            b[tev_at + alpha_test_at] = 1
            b[tev_at + alpha_test_at + 1] = 4
            b[tev_at + alpha_test_at + 2] = 7
            b[stage(b, 0) + reads_raster] = 1
            b[stage(b, 0) + color_in:stage(b, 0) + color_in + 4] = bytes([10, 15, 15, 0])
            recipes = folder / "shaders.bin"
            recipes.write_bytes(b"WRSR" + struct.pack("<II", 1, recipe_bytes) + bytes(20) + bytes(a) + bytes(b))
            out = folder / "glsl"
            out.mkdir()
            ran = subprocess.run([str(tool), str(recipes), str(out)], capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
            # Texts: one vertex (both recipes' vertex keys are the same), fragments A and B, and 4 stand-ins.
            self.assertIn("2 recipes, 7 new texts", ran.stdout)
            self.assertIn("4 of them fallback stand-ins", ran.stdout)
            fragments = sorted(out.glob("*.f.glsl"))
            self.assertEqual(len(fragments), 6)
            texts = [path.read_text() for path in fragments]
            self.assertEqual(sum("Stage 1." in text for text in texts), 1)
            self.assertEqual(sum("discard" in text for text in texts), 3)  # B, and the two stand-ins with B's settings.
            # Run again: nothing new (texts are named by their own hash).
            ran = subprocess.run([str(tool), str(recipes), str(out)], capture_output=True, text=True)
            self.assertIn("2 recipes, 0 new texts", ran.stdout)
            validator = shutil.which("glslangValidator")
            if validator:
                prefix = ("#version 460\n#define GX_VARYING(n) layout(location = n)\n#define GX_BLOCK(n) layout(std140, binding = n)\n"
                          "#define GX_MAP(n) layout(binding = n)\n#define GX_DEPTH(z, w) ((z) + (w))\n#define GX_EARLY_TESTS\n")
                for index, text in enumerate(texts):
                    source = folder / f"{index}.frag"
                    source.write_text(prefix + text)
                    checked = subprocess.run([validator, "-G", str(source)], capture_output=True, text=True, cwd=folder)
                    self.assertEqual(checked.returncode, 0, checked.stdout)


if __name__ == "__main__":
    unittest.main()
