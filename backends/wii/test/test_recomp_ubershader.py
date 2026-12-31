"""The ubershader (gx_uber.c, gx_shader.c's WII_RECOMP_UBERSHADER): test/c/test_ubershader.c on made-up keys and a
made-up backend (packing, which keys it draws, the order of choices); its texts through glslangValidator; and, on a
Mac, test/c/test_uber_metal.m drawing random keys both with their own shaders and with the ubershader on the GPU
and comparing what they give. Mutants of both files that the tests must catch."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
RUNTIME = HERE.parent / "recomp" / "runtime"
SOURCES = ["gx_shader.c", "gx_tev.c", "gx_transform.c", "gx_light.c", "gx_tint.c", "gx_hash.c", "gx_uber.c"]
METAL_SOURCES = ["gx_tev.c", "gx_transform.c", "gx_light.c", "gx_tint.c", "gx_uber.c", "gx_metal_shader.c"]
BREW = Path("/opt/homebrew")
SPIRV_CROSS = [f"-lspirv-cross-{name}" for name in ["c", "msl", "glsl", "hlsl", "cpp", "reflect", "util", "core"]]
HAS_METAL = sys.platform == "darwin" and (BREW / "lib/libshaderc_combined.a").exists() and (BREW / "lib/libspirv-cross-c.a").exists()

# Each must make a test fail: (file, text as written, text of the mutant, caught on the GPU only).
MUTANTS = [
    ("gx_uber.c", "if (value >> field->bits) return 0;", "", 0),
    ("gx_uber.c", "words[field->word] |= value << (field->shift + i * field->step);", "words[field->word] |= value << field->shift;", 0),
    ("gx_uber.c", "if (!key->stages || key->stages > MAX_STAGES) return 0;", "", 0),
    ("gx_uber.c", "for (int i = 0; i < key->stages; i++) {\n    if (!pack_kind", "for (int i = 0; i + 1 < key->stages; i++) {\n    if (!pack_kind", 0),
    ("gx_uber.c", "if (key->depth_mode != DEPTH_OFF && key->depth_mode != DEPTH_FROZEN) return -1;", "", 0),
    ("gx_uber.c", "(gx_blend_needs_second_output(key) ? GX_UBER_DUAL : 0)", "0", 0),
    ("gx_uber.c", "!((variant & GX_UBER_EARLY) && (variant & GX_UBER_FROZEN))", "1", 0),
    ("gx_uber.c", 'TEV("T_FOG_RANGE", 0, 22, 1, fog_range)', 'TEV("T_FOG_RANGE", 0, 21, 1, fog_range)', 0),
    ("gx_uber.c", 'CHANNEL("C_LIGHTS", 2, 7, 8, color, lights)', 'CHANNEL("C_LIGHTS", 2, 7, 7, color, lights)', 0),
    ("gx_uber.c", "  if (((T_PROJECTED >> c) & 1u) != 0u) return v.z != 0.0 ? v.xy / v.z : v.xy;\\n", "", 1),
    ("gx_uber.c", "mod(value, float(512u >> mode))", "mod(value, float(256u >> mode))", 1),
    ("gx_uber.c", "if (n == 13u) return vec3(0.5);", "if (n == 13u) return vec3(0.25);", 1),
    ("gx_uber.c", "if (mode == 1u) return a < reference;", "if (mode == 1u) return a > reference;", 1),
    ("gx_uber.c", "bump_alpha = (bytes[bump - 1u] <<", "bump_alpha = (bytes[0] <<", 1),
    ("gx_uber.c", "float bias = format == 0u ? -128.0 : 1.0;", "float bias = format == 0u ? -127.0 : 1.0;", 1),
    ("gx_uber.c", "stepped = S_ADD_PREVIOUS(s) != 0u ? stepped + texels : texels;", "stepped = texels;", 1),
    ("gx_uber.c", "        if (biased) D *= exp2(map_bias[m >> 2][m & 3u]);\\n", "", 1),
    ("gx_uber.c", "T = vec4(T_NO_COORDINATES != 0u ? 0.0 : 1.0);", "T = vec4(1.0);", 1),
    ("gx_uber.c", "C = vec4(float(bump_alpha | (bump_alpha >> 5)) / 255.0);", "C = vec4(float(bump_alpha) / 255.0);", 1),
    ("gx_uber.c", "kc < 16u ? konst[kc & 3u].rgb", "kc < 16u ? konst[kc & 3u].bgr", 1),
    ("gx_uber.c", "compared(ia, mode) > compared(ib, mode)) ? vec3(ic.rgb)", "compared(ia, mode) >= compared(ib, mode)) ? vec3(ic.rgb)", 1),
    ("gx_uber.c", "* scale_of(S_COLOR_SCALE(s));", "* scale_of(S_ALPHA_SCALE(s));", 1),
    ("gx_uber.c", "S_COLOR_CLAMP(s) != 0u ? clamp(color, 0.0, 1.0)", "S_ALPHA_CLAMP(s) != 0u ? clamp(color, 0.0, 1.0)", 1),
    ("gx_uber.c", "  if (T_WRAP_OUTPUT != 0u) result =", "  if (false) result =", 1),
    ("gx_uber.c", "logic == 2u ? first != second : first == second", "logic == 2u ? first != second : first != second", 1),
    ("gx_uber.c", "  if (T_CONSTANT_ALPHA != 0u) result.a = alpha_settings.z;\\n", "", 1),
    ("gx_uber.c", "fog_range_center.z * gl_FragCoord.x", "fog_range_center.w * gl_FragCoord.x", 1),
    ("gx_uber.c", "else if (fog_type == 5u) fog = 1.0 - exp2(-8.0 * fog * fog);", "else if (fog_type == 5u) fog = 1.0 - exp2(-8.0 * fog);", 1),
    ("gx_uber.c", "      fog_distance *= sqrt(fog_offset * fog_offset + fog_k * fog_k) / fog_k;\\n", "", 1),
    ("gx_uber.c", "vec4(help == 1u ? 0.0 : 1.0)", "vec4(help == 2u ? 0.0 : 1.0)", 1),
    ("gx_uber.c", "if ((alpha ? A_LIT(ch) : C_LIT(ch)) == 0u) return base;", "if (C_LIT(ch) == 0u) return base;", 1),
    ("gx_uber.c", "      if (K_KEEPS_Z(i) == 0u) from_value.z = 1.0;\\n", "", 1),
    ("gx_uber.c", "      if (V_POST_MATRICES != 0u) {", "      if (false) {", 1),
    ("gx_uber.c", "        if (K_NORMALIZED(i) != 0u) result = unit(result);\\n", "", 1),
    ("gx_uber.c", "source == 1u ? vec4(a_normal, 1.0)", "source == 1u ? vec4(a_position, 1.0)", 1),
    ("gx_uber.c", "  if (V_EXPANDED != 0u) {", "  if (false) {", 1),
    ("gx_uber.c", "result = made_get(K_EMBOSS_SOURCE(i)) +", "result = made_get(0u) +", 1),
    ("gx_uber.c", "V_NORMALS_PRESENT != 0u ? a_normal : cached_normal.xyz", "a_normal", 1),
    ("gx_uber.c", "(V_CHANNELS_ZERO & 2u) != 0u ||", "", 1),
    ("gx_uber.c", "if (K_THIRD_VARIES(i) != 0u && result.z == 0.0)", "if (result.z == 0.0)", 1),
    ("gx_uber.c", "/ map_size[source_map].xy", "/ map_size[source_uv].xy", 1),
    ("gx_uber.c", "sample_level0(m, stepped / map_size[m].xy)", "sample_level0(m, stepped / map_size[S_COORDINATE(s)].xy)", 1),
    ("gx_uber.c", '"  blend_alpha = result;\\n"\n    "  if (T_CONSTANT_ALPHA != 0u) result.a = alpha_settings.z;\\n");',
     '"  if (T_CONSTANT_ALPHA != 0u) result.a = alpha_settings.z;\\n"\n    "  blend_alpha = result;\\n");', 1),
    ("gx_uber.c", "fog_range_center.w * gl_FragCoord.y, 0.0, 1.0)", "fog_range_center.w * gl_FragCoord.y, 0.0, 0.5)", 1),
    ("gx_uber.c", "GX_DEPTH(clip.z, clip.w)", "GX_DEPTH(clip.z * 0.5, clip.w)", 1),
    ("gx_shader.c", "if (!(blocks_sent & (1u << declared[i].block)))", "if (0)", 0),
    ("gx_shader.c", "  blocks_sent |= 1u << binding;\n", "", 0),
    ("gx_shader.c", "uber_on = uber && uber[0] == '1';", "uber_on = 1;", 0),
    ("gx_shader.c", 'if (!uber) uber = getenv("NX_WII_UBERSHADER");', "", 0),
    ("gx_shader.c", "if (!vertex_missing && !fragment_missing) return", "if (!fragment_missing) return", 0),
    ("gx_shader.c", "if (!vertex_missing && !fragment_missing) return", "if (!vertex_missing) return", 0),
    ("gx_shader.c", "int variant = key->fragment.bounding_box ? -1 : gx_uber_fragment_variant", "int variant = gx_uber_fragment_variant", 0),
    ("gx_shader.c", "if (variant >= 0 && gx_uber_vertex_ok(&key->vertex)) {", "if (variant >= 0) {", 0),
    ("gx_shader.c", "uber_fragment = uber_vertex ? uber_stage(variant) : 0;", "uber_fragment = uber_stage(variant);", 0),
    ("gx_shader.c", "uber_stages[slot] = stage_unusable(made) ? 0 : made;", "uber_stages[slot] = made;", 0),
    ("gx_shader.c", "      gx_shader_uber_keys++;\n", "", 0),
    ("gx_shader.c", "  *decided = 0;\n  return 0;", "  return 0;", 0),
    ("gx_shader.c", "int absent = (withhold[kind] && text_hash(characters) % withhold[kind] == 0) || stage_unusable(shader);",
     "int absent = stage_unusable(shader);", 0),
    ("gx_shader.c", "if (preparing || !anything_used || in_use.fragment.bounding_box) return 0;", "if (!anything_used) return 0;", 0),
    ("gx_shader.c", "recipe->vertex = in_use.vertex;", "", 0),
    ("gx_shader.c", "(!gx_backend->pipeline_prepare || uber)", "(!gx_backend->pipeline_prepare)", 0),
    ("gx_shader.c", "gx_backend->constants_send(CONSTANTS_UBER, &block, sizeof block);", "", 0),
    ("gx_shader.c", "  in_use = key;\n  anything_used = 1;\n  int uber", "  anything_used = 1;\n  int uber", 0),
]

UNIT_RUNS = [  # (arguments, words)
    (["pack"], {}),
    (["flow", "0"], {"WII_RECOMP_UBERSHADER": "1"}),
    (["flow", "0"], {"NX_WII_UBERSHADER": "1"}),
    (["flow", "1"], {"WII_RECOMP_UBERSHADER": "1", "WII_RECOMP_SHADER_FALLBACK": "1"}),
    (["off"], {}),
    (["off"], {"WII_RECOMP_UBERSHADER": "0"}),
    (["no_uber"], {"WII_RECOMP_UBERSHADER": "1", "WII_RECOMP_SHADER_FALLBACK": "1"}),
    (["prepare"], {"WII_RECOMP_UBERSHADER": "1"}),
    (["progress"], {"WII_RECOMP_UBERSHADER": "1"}),
    (["withhold", "0"], {"WII_RECOMP_UBERSHADER": "1", "WII_RECOMP_SHADER_WITHHOLD": "1"}),
    (["withhold", "1"], {"WII_RECOMP_UBERSHADER": "1", "WII_RECOMP_SHADER_WITHHOLD": "1", "WII_RECOMP_SHADER_WITHHOLD_VERTEX": "1"}),
]


def clean_env():
    return {k: v for k, v in os.environ.items() if not k.startswith(("WII_RECOMP_SHADER", "NX_WII_SHADER", "WII_RECOMP_UBER", "NX_WII_UBER"))}


def build(folder, runtime=RUNTIME, sanitize=True):
    (folder / "GLFW").mkdir(exist_ok=True)
    (folder / "GLFW" / "glfw3.h").write_text("double glfwGetTime(void);\n")
    program = folder / "test_ubershader"
    flags = ["-fsanitize=address,undefined"] if sanitize else []
    built = subprocess.run(["clang", "-w", "-O1", *flags, f"-I{folder}", f"-I{runtime}", f"-I{HERE / 'c'}", str(HERE / "c/test_ubershader.c"),
                            *[str(runtime / name) for name in SOURCES], "-o", str(program)], capture_output=True, text=True)
    return program if built.returncode == 0 else None, built.stderr


def build_metal(folder, runtime=RUNTIME):
    program = folder / "test_uber_metal"
    built = subprocess.run(["clang", "-w", "-O1", "-fobjc-arc", f"-I{runtime}", f"-I{BREW / 'include'}", f"-I{HERE / 'c'}",
                            str(HERE / "c/test_uber_metal.m"), *[str(runtime / name) for name in METAL_SOURCES], f"-L{BREW / 'lib'}",
                            "-lshaderc_combined", *SPIRV_CROSS, "-lc++", "-framework", "Metal", "-framework", "Foundation", "-o", str(program)],
                           capture_output=True, text=True)
    return program if built.returncode == 0 else None, built.stderr


def run_units(program):
    for arguments, words in UNIT_RUNS:
        ran = subprocess.run([str(program), *arguments], env={**clean_env(), **words}, capture_output=True, text=True)
        if ran.returncode != 0 or "ok" not in ran.stdout:
            return False, f"{arguments} {words}: " + ran.stdout + ran.stderr[-4000:]
    return True, ""


def run_metal(program, fragment_keys, vertex_keys, seed):
    for mode, keys in (("fragment", fragment_keys), ("vertex", vertex_keys)):
        ran = subprocess.run([str(program), mode, str(keys), str(seed)], capture_output=True, text=True, timeout=1800)
        if ran.returncode == 4:
            raise unittest.SkipTest("no Metal device")
        if ran.returncode != 0 or not ran.stdout.rstrip().endswith("ok"):
            return False, ran.stdout[-4000:] + ran.stderr[-4000:]
    return True, ""


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class Ubershader(unittest.TestCase):
    def test_units(self):
        with tempfile.TemporaryDirectory() as folder:
            program, errors = build(Path(folder))
            self.assertIsNotNone(program, errors)
            passed, output = run_units(program)
            self.assertTrue(passed, output)

    def test_off_is_the_default_and_logs_nothing(self):
        with tempfile.TemporaryDirectory() as folder:
            program, errors = build(Path(folder))
            self.assertIsNotNone(program, errors)
            ran = subprocess.run([str(program), "off"], env=clean_env(), capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stdout)
            self.assertEqual(ran.stderr, "")

    @unittest.skipUnless(shutil.which("glslangValidator"), "needs glslangValidator")
    def test_texts_compile(self):
        prefixes = {  # The Switch pack's (wii_dksh_pack.py) and OpenGL's (gx_gl.c), which finds blocks by name.
            "deko": "#version 460\n#define GX_VARYING(n) layout(location = n)\n#define GX_BLOCK(n) layout(std140, binding = n)\n"
                    "#define GX_MAP(n) layout(binding = n)\n#define GX_DEPTH(z, w) ((z) + (w))\n#define GX_EARLY_TESTS\n",
            "gl": "#version 330 core\n#extension GL_ARB_explicit_attrib_location : require\n#define GX_VARYING(n)\n#define GX_BLOCK(n) layout(std140)\n"
                  "#define GX_MAP(n)\n#define GX_DEPTH(z, w) (z)\n",
        }
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            program, errors = build(folder)
            self.assertIsNotNone(program, errors)
            texts = folder / "texts"
            texts.mkdir()
            subprocess.run([str(program), "dump", str(texts)], check=True, capture_output=True)
            sources = sorted(texts.glob("*.frag")) + sorted(texts.glob("*.vert"))
            self.assertEqual(len(sources), 7)
            for name, prefix in prefixes.items():
                for source in sources:
                    checked_file = folder / f"{name}-{source.name}"
                    checked_file.write_text(prefix + source.read_text())
                    flags = ["-G"] if name == "deko" else []
                    checked = subprocess.run([shutil.which("glslangValidator"), *flags, str(checked_file)], capture_output=True, text=True, cwd=folder)
                    self.assertEqual(checked.returncode, 0, f"{name} {source.name}: {checked.stdout}")

    def test_pack_tool_writes_them_without_recipes(self):
        """A pack from dumped texts only (no recipes) still gets the ubershader: the build runs the tool with "-"."""
        switch = HERE.parent / "platform" / "switch"
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            tool = folder / "texts"
            built = subprocess.run(["clang", "-w", "-O1", f"-I{RUNTIME}", str(switch / "tools/wii_recipe_texts.c"), str(switch / "src/nx_portable.c"),
                                    *[str(RUNTIME / name) for name in ("gx_tev.c", "gx_transform.c", "gx_light.c", "gx_tint.c", "gx_uber.c")], "-o", str(tool)],
                                   capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            out = folder / "out"
            out.mkdir()
            ran = subprocess.run([str(tool), "-", str(out), "2"], capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stderr)
            self.assertIn("0 recipes, 0 new texts", ran.stdout)
            self.assertIn("7 new ubershader texts", ran.stdout)
            self.assertEqual(sorted(p.name[-7:] for p in out.iterdir()), [".f.glsl"] * 6 + [".v.glsl"])
            self.assertTrue(all("UberKey" in p.read_text() for p in out.iterdir()))
            cmake = (switch / "CMakeLists.txt").read_text()
            self.assertIn("set(_recipes -)", cmake)

    @unittest.skipUnless(HAS_METAL, "needs a Mac with Homebrew's shaderc and spirv-cross")
    def test_same_pictures_on_the_gpu(self):
        keys = int(os.environ.get("UBER_TEST_KEYS", "150"))
        with tempfile.TemporaryDirectory() as folder:
            program, errors = build_metal(Path(folder))
            self.assertIsNotNone(program, errors)
            passed, output = run_metal(program, keys, keys // 2, 1)
            self.assertTrue(passed, output)

    def test_mutants_are_caught(self):
        survivors, skipped = [], []
        only = {int(n) for n in os.environ.get("UBER_MUTANTS", "").split(",") if n}  # A few by number, when looking at one.
        for number, (name, written, mutant, gpu_only) in enumerate(MUTANTS):
            if only and number not in only:
                skipped.append(number)
                continue
            if gpu_only and not HAS_METAL:
                skipped.append(number)
                continue
            with tempfile.TemporaryDirectory() as folder:
                folder = Path(folder)
                copy = folder / "runtime"
                shutil.copytree(RUNTIME, copy, ignore=shutil.ignore_patterns("data", "win", "*.bin"))
                text = (copy / name).read_text()
                self.assertEqual(text.count(written), 1, f"mutant {number}: {written!r} must appear once in {name}")
                (copy / name).write_text(text.replace(written, mutant))
                program, _ = build(folder, copy, sanitize=False)
                if program is None:
                    continue  # Doesn't build: caught.
                passed, _ = run_units(program)
                if passed and HAS_METAL:
                    metal, _ = build_metal(folder, copy)
                    if metal is not None:
                        passed, _ = run_metal(metal, 200, 80, 5)
                if passed:
                    survivors.append((number, name, written))
        print(f"mutants: {len(MUTANTS) - len(skipped) - len(survivors)} caught of {len(MUTANTS) - len(skipped)} run, {len(skipped)} skipped (no GPU)")
        self.assertEqual(survivors, [])


if __name__ == "__main__":
    unittest.main()
