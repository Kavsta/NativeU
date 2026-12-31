"""The missing-shader fallback (gx_tev_fallback_key, gx_transform_fallback_key, gx_shader.c's WII_RECOMP_SHADER_FALLBACK and
WII_RECOMP_SHADER_WITHHOLD(_VERTEX), the pack tool's stand-in texts): test/c/test_shader_fallback.c on made-up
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
SOURCES = ["gx_shader.c", "gx_tev.c", "gx_transform.c", "gx_light.c", "gx_tint.c", "gx_hash.c", "gx_uber.c"]

# Each must make a test fail: (file, text as written, text of the mutant).
MUTANTS = [
    ("gx_tev.c", "if (wanted->depth_mode != DEPTH_OFF && wanted->depth_mode != DEPTH_FROZEN) return 0;", ""),
    ("gx_tev.c", "if (!wanted->stages || wanted->stages > MAX_STAGES) return 0;", ""),
    ("gx_tev.c", ".colors = a.colors | b.colors, .raster = a.raster ? a.raster : b.raster", ".raster = a.raster ? a.raster : b.raster"),
    ("gx_tev.c", ".raster = a.raster ? a.raster : b.raster", ".raster = a.raster"),
    ("gx_tev.c", ".blend = a.blend ? a.blend : b.blend", ".blend = a.blend & b.blend"),
    ("gx_tev.c", "if (keep_constants) out.registers", "out.registers"),
    ("gx_tev.c", "else if (in[2].zero) made = in[0];", ""),
    ("gx_tev.c", "else if (in[0].zero && in[1].zero) made = in[0];", ""),
    ("gx_tev.c", "else if (in[0].zero) made = joined(in[1], in[2], 1);", ""),
    ("gx_tev.c", "if (made.zero) return in[3];", ""),
    ("gx_tev.c", "if (in[3].zero) return made;", ""),
    ("gx_tev.c", "if (constant && !made.textures && !made.raster) return in[3];", ""),
    ("gx_tev.c", "if (compares) made = joined(joined(in[0], in[1], 0), in[2], 0);\n  else if", "if"),
    ("gx_tev.c", "s->texture_on && !wanted->no_coordinates ? (TevSource)", "s->texture_on ? (TevSource)"),
    ("gx_tev.c", "s->reads_raster && s->raster < RASTER_NONE ? (TevSource)", "s->reads_raster ? (TevSource)"),
    ("gx_tev.c", "rgb[n] = from & 1 ? spread(alpha[from >> 1]) : color[from >> 1];", "rgb[n] = color[from >> 1];"),
    ("gx_tev.c", "if (from == COLOR_TEXTURE) rgb[n].colors = texture.textures;", "rgb[n].colors = texture.textures;"),
    ("gx_tev.c", "if (firsts == 2 && by_texture", "if (firsts == 3 && by_texture"),
    ("gx_tev.c", "&& s->color_bias != BIAS_COMPARE) made_color.blend", ") made_color.blend"),
    ("gx_tev.c", "color[s->color_target] = made_color, alpha[s->alpha_target] = made_alpha;", "color[0] = made_color, alpha[0] = made_alpha;"),
    ("gx_tev.c", "if (first < 0) first = first_stage(a.textures);", ""),
    ("gx_tev.c", "alpha_reads_first = 1;\n    else if (mask < 0) mask = i;", "alpha_reads_first = 1;"),
    ("gx_tev.c", "a->coordinate == b->coordinate && a->texture_swap", "a->texture_swap"),
    ("gx_tev.c", " && a->texture_swap == b->texture_swap;", ";"),
    ("gx_tev.c", "alpha.spread = alpha.registers, alpha.registers = 0,", ""),
    ("gx_tev.c", "alpha.registers = 0, alpha.raster_spread = alpha.raster != 0;", "alpha.registers = 0;"),
    ("gx_tev.c", "  out.raster_spread = a.raster ? a.raster_spread : b.raster_spread;\n", ""),
    ("gx_tev.c", "a.raster ? a.raster_spread : b.raster_spread", "a.raster_spread"),
    ("gx_tev.c", "out.spread = a.spread | b.spread, ", ""),
    ("gx_tev.c", "from == COLOR_RASTER ? raster : spread(raster)", "raster"),
    ("gx_tev.c", "s[1].color_in[C] = raster_color", "s[1].color_in[C] = COLOR_RASTER"),
    ("gx_tev.c", "if (count < 2 && rgb.spread)", "if (0)"),
    ("gx_tev.c", " || s[i].color_in[n] == COLOR_RASTER_ALPHA;", ";"),
    ("gx_tev.c", "memset(out->stage, 0, sizeof out->stage);\n  memset(out->indirect_source", "memset(out->stage, 0, sizeof out->stage[0]);\n  memset(out->indirect_source"),
    ("gx_tev.c", "  memset(out->indirect_source, 0, sizeof out->indirect_source);\n", ""),
    ("gx_tev.c", "  out->wrap_output = 0;\n", ""),
    ("gx_tev.c", "  out->bump_alpha = 0;\n", ""),
    ("gx_tev.c", "if (rgb.raster) s[1].color_in[B] = 0, s[1].color_in[C] = raster_color, raster = rgb.raster - 1, second = 1;", ""),
    ("gx_tev.c", "factors[count++] = rgb.colors ? COLOR_TEXTURE : COLOR_TEXTURE_ALPHA", "factors[count++] = COLOR_TEXTURE"),
    ("gx_tev.c", "if (count < 2 && rgb.konst)", "if (0)"),
    ("gx_tev.c", "if (count < 2 && rgb.registers)", "if (0)"),
    ("gx_tev.c", "if (alpha_reads_first) factors", "if (0) factors"),
    ("gx_tev.c", "if (a.raster && (raster < 0 || raster == a.raster - 1)) factors", "if (a.raster) factors"),
    ("gx_tev.c", "if (count < 2 && a.konst)", "if (0)"),
    ("gx_tev.c", "if (count < 2 && a.registers)", "if (0)"),
    ("gx_tev.c", "if (!count) factors[count++] = ALPHA_KONST;", "if (!count) factors[count++] = ALPHA_ZERO;"),
    ("gx_tev.c", "if (mask >= 0) {", "if (0) {"),
    ("gx_tev.c", "else if (constant_left && a.konst) {", "else if (0) {"),
    ("gx_tev.c", "else if (constant_left && a.registers & ~1u) {", "else if (0) {"),
    ("gx_tev.c", "else if (constant_left && a.registers & ~1u) {", "else if (constant_left && a.registers) {"),
    ("gx_tev.c", "(uint8_t)first_stage(a.registers & ~1u), third", "(uint8_t)first_stage(a.registers), third"),
    ("gx_tev.c", "if (s[1].color_in[C] == COLOR_ZERO) s[1].color_in[D] = 0;", ""),
    ("gx_tev.c", "if (!third_alpha) s[1].alpha_in[D] = 0;", ""),
    ("gx_tev.c", "    memset(&s[1], 0, sizeof s[1]);\n", ""),
    ("gx_tev.c", "  out->projected &= (uint8_t)coordinates;\n", ""),
    ("gx_tev.c", "  out->biased_maps &= (uint8_t)maps;\n", ""),
    ("gx_tev.c", "  out->diagonal_maps &= (uint8_t)maps;\n", ""),
    ("gx_shader.c", "fallback_on = word && word[0] == '1';", "fallback_on = 1;"),
    ("gx_shader.c", 'if (!word) word = getenv("NX_WII_SHADER_FALLBACK");', ""),
    ("gx_shader.c", 'withhold[GX_STAGE_FRAGMENT] = number_word("WII_RECOMP_SHADER_WITHHOLD");', ""),
    ("gx_shader.c", 'withhold[GX_STAGE_VERTEX] = number_word("WII_RECOMP_SHADER_WITHHOLD_VERTEX");', ""),
    ("gx_shader.c", 'withhold[GX_STAGE_VERTEX] = number_word("WII_RECOMP_SHADER_WITHHOLD_VERTEX");', 'withhold[GX_STAGE_VERTEX] = withhold[GX_STAGE_FRAGMENT];'),
    ("gx_shader.c", "int have = fallback_on && gx_tev_fallback_key(&key->tev, &reduced);", "int have = gx_tev_fallback_key(&key->tev, &reduced);"),
    ("gx_shader.c", "int have = fallback_on && gx_transform_fallback_key(key, &reduced);", "int have = gx_transform_fallback_key(key, &reduced);"),
    ("gx_shader.c", "return !shader || (gx_backend->stage_ok && !gx_backend->stage_ok(shader));", "return !shader;"),
    ("gx_shader.c", "return fallback_on && stage_unusable(shader);", "return stage_unusable(shader);"),
    ("gx_shader.c", "return fallback_on && stage_unusable(shader);", "return 0;"),
    ("gx_shader.c", "if (!stage_unusable(other)) {", "if (other) {"),
    ("gx_shader.c", "    return other;\n", "    return missing;\n"),
    ("gx_shader.c", "return gx_backend->stage_ok && gx_backend->stage_ok(missing) ? 0 : missing;", "return missing;"),
    ("gx_shader.c", "return gx_backend->stage_ok && gx_backend->stage_ok(missing) ? 0 : missing;", "return 0;"),
    ("gx_shader.c", "kind == GX_STAGE_VERTEX ? &gx_shader_vertex_fallbacks :", "kind != GX_STAGE_VERTEX ? &gx_shader_vertex_fallbacks :"),
    ("gx_shader.c", "kind == GX_STAGE_VERTEX ? &gx_shader_vertex_fallbacks_none :", "kind != GX_STAGE_VERTEX ? &gx_shader_vertex_fallbacks_none :"),
    ("gx_shader.c", "gx_backend->stage_compile(kind, stand_in) : 0;", "gx_backend->stage_compile(kind, text) : 0;"),
    ("gx_shader.c", "gx_transform_write_shader(&reduced, &second);", "gx_transform_write_shader(key, &second);"),
    ("gx_shader.c", "if (stage_missing(GX_STAGE_VERTEX, shader, characters)) {", "if (0) {"),
    ("gx_transform.c", "channels = wanted->channels_read & ~(unsigned)wanted->channels_zero;", "channels = wanted->channels_read;"),
    ("gx_transform.c", "  memset(out->color, 0, sizeof out->color);\n", ""),
    ("gx_transform.c", "  memset(out->alpha, 0, sizeof out->alpha);\n", ""),
    ("gx_transform.c", "  if (!wanted->embossed) {", "  if (1) {"),
    ("gx_transform.c", "  if (!wanted->embossed) {", "  if (0) {"),
    ("gx_transform.c", "    out->coordinates_made = wanted->coordinates_read;\n", ""),
    ("gx_transform.c", "out->has_normal = out->normals_present = out->uses_lights = out->post_matrices = 0;", "out->has_normal = out->normals_present = out->uses_lights = 0;"),
    ("gx_transform.c", "out->has_normal = out->normals_present = out->uses_lights = out->post_matrices = 0;", "out->has_normal = out->normals_present = out->post_matrices = 0;"),
    ("gx_transform.c", "      memset(&out->coordinate[i], 0, sizeof out->coordinate[i]);\n", ""),
    ("gx_transform.c", "    if (c->from_color) channels |= 1u << (c->from_color - 1);\n    else if (c->generated) out", "    if (c->from_color) ;\n    else if (c->generated) out"),
    ("gx_transform.c", "    else if (c->generated) out->post_matrices = wanted->post_matrices;", "    else if (c->generated) out->post_matrices = 1;"),
    ("gx_transform.c", "    else if (c->generated) out->post_matrices = wanted->post_matrices;", ""),
    ("gx_transform.c", "  out->channels_used = (uint8_t)channels;\n", ""),
    ("gx_transform.c", "    if (!(channels & (1u << channel))) continue;\n    out", "    out"),
    ("gx_transform.c", "if (wanted->lit && !wanted->lights) key.lit = 1, key.vertex_start = wanted->vertex_start;", ""),
    ("gx_transform.c", "if (wanted->lit && !wanted->lights) key.lit = 1, key.vertex_start = wanted->vertex_start;", "if (wanted->lit) key.lit = 1, key.vertex_start = wanted->vertex_start;"),
    ("gx_transform.c", "key.lit = 1, key.vertex_start = wanted->vertex_start;", "key.lit = 1;"),
    ("gx_transform.c", "out->uses_lights = out->has_normal = 1, out->normals_present = wanted->normals_present;", "out->uses_lights = out->has_normal = 1;"),
    ("gx_transform.c", "if (out->color[channel].lit || out->alpha[channel].lit) out", "if (out->color[channel].lit) out"),
    ("gx_transform.c", "    out->color[channel] = without_lights(&wanted->color[channel]);\n", ""),
    ("gx_transform.c", "    out->alpha[channel] = without_lights(&wanted->alpha[channel]);\n", ""),
    ("gx_transform.c", "    out->alpha[channel] = without_lights(&wanted->alpha[channel]);\n", "    out->alpha[channel] = without_lights(&wanted->color[channel]);\n"),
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
                             (["withhold", "1"], {"WII_RECOMP_SHADER_WITHHOLD": "1", "WII_RECOMP_SHADER_FALLBACK": "1"}),
                             (["vertex_keys"], {}), (["vertex_flow", "0"], {}), (["vertex_flow", "1"], {"NX_WII_SHADER_FALLBACK": "1"}),
                             (["vertex_withhold", "0"], {"WII_RECOMP_SHADER_WITHHOLD_VERTEX": "1"}),
                             (["vertex_withhold", "1"], {"WII_RECOMP_SHADER_WITHHOLD_VERTEX": "1", "WII_RECOMP_SHADER_FALLBACK": "1"})):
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
            sources += sorted(texts.glob("*.vert"))
            self.assertEqual(len(sources), 140)
            for source in sources:
                source.write_text(prefix + source.read_text())
                checked = subprocess.run([shutil.which("glslangValidator"), "-G", str(source)], capture_output=True, text=True, cwd=folder)  # It leaves its output there.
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
                                    *[str(RUNTIME / name) for name in ("gx_tev.c", "gx_transform.c", "gx_light.c", "gx_tint.c", "gx_uber.c")], "-o", str(tool)],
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
            self.assertIn("7 new ubershader texts", ran.stdout)  # Always written, apart from the others.
            ubers = [path for path in out.glob("*.glsl") if "UberKey" in path.read_text()]
            self.assertEqual(sorted(path.name[-7:] for path in ubers), [".f.glsl"] * 6 + [".v.glsl"])
            fragments = sorted(path for path in out.glob("*.f.glsl") if path not in ubers)
            self.assertEqual(len(fragments), 6)
            texts = [path.read_text() for path in fragments]
            self.assertEqual(sum("Stage 1." in text for text in texts), 1)
            self.assertEqual(sum("discard" in text for text in texts), 3)  # B, and the two stand-ins with B's settings.
            # Run again: nothing new (texts are named by their own hash).
            ran = subprocess.run([str(tool), str(recipes), str(out)], capture_output=True, text=True)
            self.assertIn("2 recipes, 0 new texts", ran.stdout)
            self.assertIn("0 new ubershader texts", ran.stdout)
            validator = shutil.which("glslangValidator")
            if validator:
                prefix = ("#version 460\n#define GX_VARYING(n) layout(location = n)\n#define GX_BLOCK(n) layout(std140, binding = n)\n"
                          "#define GX_MAP(n) layout(binding = n)\n#define GX_DEPTH(z, w) ((z) + (w))\n#define GX_EARLY_TESTS\n")
                for index, text in enumerate(texts):
                    source = folder / f"{index}.frag"
                    source.write_text(prefix + text)
                    checked = subprocess.run([validator, "-G", str(source)], capture_output=True, text=True, cwd=folder)
                    self.assertEqual(checked.returncode, 0, checked.stdout)

    def test_pack_tool_writes_every_stand_in_of_many(self):
        """More different stand-ins than are crossed (256): each is still written."""
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            sources = [str(SWITCH / "src/nx_portable.c"), *[str(RUNTIME / name) for name in ("gx_tev.c", "gx_transform.c", "gx_light.c", "gx_tint.c", "gx_uber.c")]]
            (folder / "maker.c").write_text(
                "#define main tool_main\n#include \"" + str(SWITCH / "tools/wii_recipe_texts.c") + "\"\n#undef main\n" + """
int main(int argc, char **argv) {
  static GxRecipe recipe;
  static char characters[TEXT_BYTES];
  uint32_t header[8] = {0, 1, sizeof(GxRecipe)};
  memcpy(header, "WRSR", 4);
  FILE *out = fopen(argv[1], "wb");
  fwrite(header, sizeof header, 1, out);
  for (int i = 0; i < 300; i++) {  // Each its own konst choice and maps, and lit coordinate rows.
    memset(&recipe, 0, sizeof recipe);
    TevStage *s = recipe.tev.stage;
    recipe.tev.stages = 1;
    s->color_in[0] = s->color_in[3] = 15, s->color_in[1] = 8, s->color_in[2] = 14, s->alpha_in[0] = s->alpha_in[1] = s->alpha_in[2] = 7, s->alpha_in[3] = 4;
    s->reads_texture = s->texture_on = 1, s->map = i & 7, s->coordinate = (i >> 3) & 7, s->texture_swap = 0xe4, s->konst_color = 12 + (i >> 6);
    VertexKey *v = &recipe.vertex;
    v->coordinates_read = v->coordinates_made = 7;
    for (int n = 0, left = i; n < 3; n++, left /= 7) v->coordinate[n] = (CoordinateKey){.generated = 1, .source = 5 + left % 7};
    fwrite(&recipe, sizeof recipe, 1, out);
    TevKey reduced;
    VertexKey reduced_vertex;
    if (!gx_tev_fallback_key(&recipe.tev, &reduced) || !gx_transform_fallback_key(v, &reduced_vertex)) return 1;
    ShaderText text = {characters, 0, sizeof characters};
    gx_tev_write_shader(&reduced, 0, &text);
    printf("%016llx.f\\n", (unsigned long long)nx_glsl_key(GX_STAGE_FRAGMENT, characters));
    text.used = 0;
    gx_transform_write_shader(&reduced_vertex, &text);
    printf("%016llx.v\\n", (unsigned long long)nx_glsl_key(GX_STAGE_VERTEX, characters));
  }
  fclose(out);
  return 0;
}
""")
            for name, source in (("texts", SWITCH / "tools/wii_recipe_texts.c"), ("maker", folder / "maker.c")):
                built = subprocess.run(["clang", "-w", "-O1", f"-I{RUNTIME}", f"-I{SWITCH / 'src'}", str(source), *sources, "-o", str(folder / name)],
                                       capture_output=True, text=True)
                self.assertEqual(built.returncode, 0, built.stderr)
            made = subprocess.run([str(folder / "maker"), str(folder / "shaders.bin")], capture_output=True, text=True, check=True)
            wanted = set(made.stdout.split())
            self.assertEqual(len(wanted), 600)
            out = folder / "glsl"
            out.mkdir()
            ran = subprocess.run([str(folder / "texts"), str(folder / "shaders.bin"), str(out)], capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stderr)
            self.assertLessEqual(wanted, {path.name[:-5] for path in out.glob("*.glsl")})

    def test_pack_tool_crosses_vertex_keys(self):
        """Two recipes: one coordinate under a lit channel, two others under the vertex's own color. The
        stand-ins pair each one's coordinates with the other's channels, unlit; "likely" also pairs any of
        the three ways with the lit channel."""
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            (folder / "GLFW").mkdir()
            sources = [str(SWITCH / "src/nx_portable.c"), *[str(RUNTIME / name) for name in ("gx_tev.c", "gx_transform.c", "gx_light.c", "gx_tint.c", "gx_uber.c")]]
            tool, maker = folder / "texts", folder / "maker"
            built = subprocess.run(["clang", "-w", "-O1", "-fsanitize=address,undefined", f"-I{RUNTIME}", str(SWITCH / "tools/wii_recipe_texts.c"), *sources, "-o", str(tool)],
                                   capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            # The tool's own file with another main: its text writer and stand-ins for the running console.
            (folder / "maker.c").write_text(
                "#define main tool_main\n#include \"" + str(SWITCH / "tools/wii_recipe_texts.c") + "\"\n#undef main\n" + """
static char characters[TEXT_BYTES];
static void say(const char *name, const VertexKey *key) {
  ShaderText text = {characters, 0, sizeof characters};
  gx_transform_write_shader(key, &text);
  printf("%s %016llx.v\\n", name, (unsigned long long)nx_glsl_key(GX_STAGE_VERTEX, characters));
}
static void say_fragment(const char *name, const TevKey *key) {
  ShaderText text = {characters, 0, sizeof characters};
  gx_tev_write_shader(key, 0, &text);
  printf("%s %016llx.f\\n", name, (unsigned long long)nx_glsl_key(GX_STAGE_FRAGMENT, characters));
}
static void inputs(TevStage *s, const char *color, const char *alpha, int map) {
  memset(s, 0, sizeof *s);
  for (int n = 0; n < 4; n++) s->color_in[n] = (uint8_t)(color[n] == 'f' ? 15 : color[n] == 'a' ? 10 : color[n] - '0'), s->alpha_in[n] = (uint8_t)(alpha[n] - '0');
  s->color_clamp = s->alpha_clamp = 1;
  if (map >= 0) s->reads_texture = s->texture_on = 1, s->map = s->coordinate = (uint8_t)map, s->texture_swap = 0xe4;
  if (strchr(color, 'a') || strchr(alpha, '5')) s->reads_raster = 1, s->raster_swap = 0xe4;
}
int main(int argc, char **argv) {
  static GxRecipe a, b;
  a.tev.stages = b.tev.stages = 1;
  VertexKey *v = &a.vertex, *w = &b.vertex;
  v->coordinates_read = v->coordinates_made = 1, v->channels_read = v->channels_used = v->uses_lights = v->has_normal = v->normals_present = v->post_matrices = 1;
  v->color[0] = (ChannelKey){.lit = 1, .lights = 7, .diffuse = 2, .attenuation = 3};
  v->coordinate[0] = (CoordinateKey){.generated = 1, .source = 5};
  w->coordinates_read = w->coordinates_made = 3, w->coordinates_projected = 2, w->channels_read = w->channels_used = w->post_matrices = 1;
  w->color[0].vertex_base = w->alpha[0].vertex_base = 1;
  w->coordinate[0] = (CoordinateKey){.generated = 1, .source = 6};
  w->coordinate[1] = (CoordinateKey){.generated = 1, .source = 1, .projected = 1, .normalized = 1, .keeps_z = 1, .third_varies = 1};
  inputs(&a.tev.stage[0], "f8af", "7774", 0);  // Texture x color, the texture's alpha.
  inputs(&b.tev.stage[0], "fff8", "7775", 1);  // Another texture, the color's alpha, with an alpha test.
  b.tev.alpha_test = 1, b.tev.alpha_first = 4, b.tev.alpha_second = 7;
  uint32_t header[8] = {0, 1, sizeof(GxRecipe)};
  memcpy(header, "WRSR", 4);
  FILE *out = fopen(argv[1], "wb");
  fwrite(header, sizeof header, 1, out), fwrite(&a, sizeof a, 1, out), fwrite(&b, sizeof b, 1, out), fclose(out);
  say("met", v), say("met", w);
  VertexKey key = *v;
  key.color[0] = (ChannelKey){0}, key.uses_lights = key.has_normal = key.normals_present = 0;
  say("stand_in", &key);
  key.color[0].vertex_base = key.alpha[0].vertex_base = 1;
  say("stand_in", &key);  // a's coordinates, b's channels.
  VertexKey lit = *w;
  memcpy(lit.color, v->color, sizeof lit.color), memset(lit.alpha, 0, sizeof lit.alpha);
  lit.uses_lights = lit.has_normal = lit.normals_present = 1;
  say("likely", &lit);  // b's coordinates, a's lights.
  lit = *v, lit.coordinate[0] = w->coordinate[1], lit.coordinates_projected = 1;
  say("likely", &lit);
  lit = *v, lit.coordinates_read = lit.coordinates_made = 7, lit.coordinates_projected = 2;
  lit.coordinate[0] = w->coordinate[0], lit.coordinate[1] = w->coordinate[1], lit.coordinate[2] = v->coordinate[0];
  say("likely", &lit);
  lit.color[0].lights = 6;
  say("unseen", &lit);
  say_fragment("met", &a.tev), say_fragment("met", &b.tev);
  TevKey pixel = a.tev;
  pixel.alpha_test = 1, pixel.alpha_first = 4, pixel.alpha_second = 7;
  say_fragment("stand_in", &pixel);  // a's stage, b's test.
  inputs(&pixel.stage[0], "f8af", "7775", 0);
  say_fragment("likely", &pixel);  // a's color, b's alpha and test.
  pixel = a.tev;
  inputs(&pixel.stage[0], "f8af", "7775", 1);
  say_fragment("likely", &pixel);  // a's color from b's texture, b's alpha.
  inputs(&pixel.stage[0], "f8af", "7775", 2);
  say_fragment("unseen", &pixel);
  return 0;
}
""")
            built = subprocess.run(["clang", "-w", f"-I{RUNTIME}", f"-I{SWITCH / 'tools'}", str(folder / "maker.c"), *sources, "-o", str(maker)], capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            recipes = folder / "shaders.bin"
            named = [line.split() for line in subprocess.run([str(maker), str(recipes)], capture_output=True, text=True, check=True).stdout.splitlines()]
            for words, wanted in (([], {"met", "stand_in"}), (["likely"], {"met", "stand_in", "likely"})):
                out = folder / f"glsl{len(words)}"
                out.mkdir()
                ran = subprocess.run([str(tool), str(recipes), str(out), "2", *words], capture_output=True, text=True)
                self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
                there = {path.name[:-5] for path in out.glob("*.glsl") if "UberKey" not in path.read_text()}
                for name, key in named:
                    self.assertEqual(key in there, name in wanted, f"{name} {key} {words}")
                # Two met; stand-ins: 2 lists of coordinates x 2 unlit setups, one of them met. Likely: 3 + 9 + 27
                # lists x 3 setups (lit, and those two).
                self.assertEqual(sum(name.endswith(".v") for name in there), 39 * 3 if words else 5)
                self.assertIn("2 fragment, 3 vertex; ", ran.stdout)
            ran = subprocess.run([str(tool), str(recipes), str(folder), "2", "unlikely"], capture_output=True, text=True)
            self.assertEqual(ran.returncode, 2)


if __name__ == "__main__":
    unittest.main()
