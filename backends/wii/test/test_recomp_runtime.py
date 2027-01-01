"""Compiles small C harnesses around the hand-written runtime and runs them."""
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
FLAGS = ["-w", "-O1", "-fwrapv", f"-I{RUNTIME}", f"-I{HERE}", "-lm"]
# dispatch.c keeps discovered code in the title's data folder, from profile.c.
INTERPRETER = [HERE / "c/test_interp.c", RUNTIME / "dispatch.c", RUNTIME / "interp.c", RUNTIME / "quantized.c", RUNTIME / "modules.c", RUNTIME / "profile.c"]


def tree(folder):
    """Every path under a folder, with the hash and time of each file."""
    found = {}
    for path in sorted(Path(folder).rglob("*")):
        info = path.stat()
        data = hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else "folder"
        found[str(path)] = (data, info.st_mtime_ns)
    return found


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class Runtime(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.folder = Path(self.temporary.name)
        self.addCleanup(self.temporary.cleanup)

    def compile(self, sources, flags=()):
        program = self.folder / "program"
        subprocess.run(["clang", *map(str, sources), *flags, *FLAGS, "-o", str(program)], check=True,
                       capture_output=True, text=True)
        return program

    def build_and_run(self, sources, *arguments, flags=()):
        program = self.compile(sources, flags)
        result = subprocess.run([str(program), *map(str, arguments)], capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)

    def test_interpreter(self):
        self.build_and_run(INTERPRETER)

    def test_planned_vertex_decoding_matches_the_general(self):
        program = self.compile([HERE / "c/test_vertex_decode.c"])
        for wide in ("0", "1"):
            result = subprocess.run([str(program)], capture_output=True, text=True, timeout=30,
                                    env={**os.environ, "WII_RECOMP_VERTEX_MESH_WIDE": wide})
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)

    def test_graphics_hashes(self):
        """gx_hash.c: the eight-byte texture hash sees all the one-byte one sees and reads nothing past the end."""
        self.build_and_run([HERE / "c/test_gx_hash.c", RUNTIME / "gx_hash.c"], flags=["-fsanitize=address,undefined", "-fno-sanitize-recover=all"])

    def test_graphics_hash_words(self):
        program = self.compile([HERE / "c/test_gx_hash.c", RUNTIME / "gx_hash.c"])
        for texture, keys, want in ((None, None, "0 0"), ("1", None, "1 0"), (None, "1", "0 1"), ("1", "1", "1 1"), ("0", "0", "0 0"), ("yes", "", "0 0")):
            env = {k: v for k, v in os.environ.items() if k not in ("WII_RECOMP_FAST_HASH", "WII_RECOMP_FAST_KEYS")}
            if texture is not None:
                env["WII_RECOMP_FAST_HASH"] = texture
            if keys is not None:
                env["WII_RECOMP_FAST_KEYS"] = keys
            result = subprocess.run([str(program), "words"], capture_output=True, text=True, timeout=20, env=env)
            self.assertEqual(result.stdout.strip(), want + " 4096", (texture, keys))
        for places, want in (("128", "128"), ("16", "16"), ("15", "4096"), ("5000", "4096"), ("x", "4096")):
            env = {k: v for k, v in os.environ.items() if k != "WII_RECOMP_HASH_PLACES"}
            env["WII_RECOMP_HASH_PLACES"] = places
            result = subprocess.run([str(program), "words"], capture_output=True, text=True, timeout=20, env=env)
            self.assertEqual(result.stdout.strip().split()[2], want, places)

    def test_guest_memory_window(self):
        self.build_and_run([HERE / "c/test_guest_memory.c", RUNTIME / "guest_memory.c", RUNTIME / "memory_watch.c"])

    @unittest.skipIf(sys.platform == "win32", "uses a FIFO to block only the writer")
    def test_timeline_export_does_not_block_frames(self):
        program = self.compile([HERE / "c/test_timeline.c"], flags=["-pthread", "-fsanitize=undefined", "-fno-sanitize-recover=all"])
        result = subprocess.run([str(program)], cwd=self.folder, capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(result.stdout.endswith("ok\n"))
        for name in ("parallel.json", "retry.json"):
            events = json.loads((self.folder / name).read_text())["traceEvents"]
            self.assertTrue(events)
            self.assertTrue(all(e["name"] and e["ph"] in "BEi" and e["tid"] > 0 for e in events))
            self.assertTrue(all(0 <= e["ts"] < 20000000 for e in events))
        self.assertGreaterEqual(len(json.loads((self.folder / "parallel.json").read_text())["traceEvents"]), 20003)

    def test_cpu_time_log(self):
        program = self.compile([HERE / "c/test_cpu_log.c", RUNTIME / "cpu_log.c", RUNTIME / "gx_zones.c"])
        off = subprocess.run([str(program), "off"], capture_output=True, text=True, timeout=20,
                             env={k: v for k, v in os.environ.items() if k != "WII_RECOMP_CPU_LOG"})
        self.assertEqual((off.returncode, off.stdout, off.stderr), (0, "ok\n", ""))
        on = subprocess.run([str(program), "on"], capture_output=True, text=True, timeout=20,
                            env={**os.environ, "WII_RECOMP_CPU_LOG": "1"})
        self.assertEqual(on.returncode, 0, on.stdout + on.stderr)
        lines = on.stderr.splitlines()
        self.assertEqual(len(lines), 2, on.stderr)
        self.assertEqual(lines[0], "cpu game -1.000 commands -1.000 frames 30 mmio 0")
        game = float(re.match(r"cpu game (\S+) commands -1.000 frames 30 mmio 0$", lines[1]).group(1))
        self.assertGreater(game, 0.1)  # The loop's time, spread over 30 frames.

    def test_interrupt_zone(self):
        """threads.c: an interrupt handler's time is ZONE_GAME_IRQ; the interrupted code goes on in its own zone."""
        program = self.compile([HERE / "c/test_threads_zones.c", RUNTIME / "threads.c", RUNTIME / "gx_zones.c"])
        quiet = {k: v for k, v in os.environ.items() if k != "WII_RECOMP_GX_ZONES"}
        for mode in ("off", "on"):
            result = subprocess.run([str(program), mode], capture_output=True, text=True, timeout=20, env=quiet)
            self.assertEqual((result.returncode, result.stdout), (0, "ok\n"), mode + result.stdout + result.stderr)

    def test_gx_zones(self):
        program = self.compile([HERE / "c/test_gx_zones.c", RUNTIME / "gx_zones.c"])
        quiet = {k: v for k, v in os.environ.items() if k not in ("WII_RECOMP_GX_ZONES", "WII_RECOMP_CPU_LOG")}
        for mode in ("off", "format"):
            result = subprocess.run([str(program), mode], capture_output=True, text=True, timeout=20, env=quiet)
            self.assertEqual((result.returncode, result.stdout, result.stderr), (0, "ok\n", ""), mode)
        on = subprocess.run([str(program), "on"], capture_output=True, text=True, timeout=20, env={**quiet, "WII_RECOMP_GX_ZONES": "1"})
        self.assertEqual((on.returncode, on.stdout), (0, "ok\n"), on.stdout + on.stderr)
        lines = on.stderr.splitlines()
        self.assertEqual(len(lines), 2, on.stderr)
        first = dict(re.findall(r"(\S+) (\d+\.\d+)", lines[0].replace("| gx ", "gx-")))
        self.assertGreater(float(first["game"]), 1.9)     # 20 ms over 10 frames.
        self.assertGreater(float(first["vertex"]), 0.9)   # 10 of its own.
        self.assertGreater(float(first["backend"]), 0.4)
        self.assertEqual(float(first["gx-parse"]), 0.0)
        self.assertEqual(set(re.findall(r"\d+\.\d+", lines[1])), {"0.000"})

    @unittest.skipUnless(os.uname().machine in ("arm64", "aarch64"), "the flat window is arm64 only")
    def test_flat_guest_memory_window(self):
        self.build_and_run([HERE / "c/test_guest_memory_flat.c", RUNTIME / "guest_memory.c", RUNTIME / "memory_watch.c"])

    def test_copy_encoding_and_efb_values(self):
        self.build_and_run([HERE / "c/test_encode.c", RUNTIME / "gx_encode.c"])

    def test_viewport_and_scissor_share_the_programmed_origin(self):
        strip = "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"
        self.build_and_run([HERE / "c/test_viewport_origin.c"],
                           flags=["-ffunction-sections", "-fdata-sections", strip])

    def test_efb_coverage_learning_keeps_current_pixel_values(self):
        strip = "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"
        program = self.compile([HERE / "c/test_efb_regions.c", RUNTIME / "gx_encode.c"],
                               flags=["-ffunction-sections", "-fdata-sections", strip])
        results = []
        for mode in ("on", "off", "unsupported"):
            result = subprocess.run([str(program), mode], capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)
            results.append(re.search(r"values ([0-9a-f]+) reads (\d+)", result.stdout).groups())
        self.assertEqual(results[0][0], results[1][0])
        self.assertLess(int(results[0][1]), int(results[1][1]))
        self.assertEqual(results[1], results[2])

    def test_interpreter_logs_each_address_once(self):
        program = self.compile(INTERPRETER)
        result = subprocess.run([str(program), "logs"], capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(re.findall(r"interpreting (\w+)", result.stderr), ["80100000", "80100008"])

    def test_nonsense_addresses_stop_the_program(self):
        program = self.compile(INTERPRETER)
        for mode, status, message in (("null-call", 4, "no code at 00000000"), ("hardware-call", 4, "no code at cc003000"),
                                      ("unknown", 3, "unknown instruction 00000000")):
            result = subprocess.run([str(program), mode], capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, status, result.stderr)
            self.assertIn(message, result.stderr)

    def run_gaps(self, **environment):
        program = self.compile([HERE / "c/test_gaps.c", RUNTIME / "gaps.c"])
        listing = self.folder / "gaps.txt"
        result = subprocess.run([str(program)], capture_output=True, text=True, timeout=20,
                                env={**os.environ, "WII_RECOMP_GAPS": str(listing), **environment})
        return result, listing

    def test_gaps_log_once_and_count_in_the_file(self):
        result, listing = self.run_gaps()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(re.findall(r"^gap: .*$", result.stderr, re.M), ["gap: ios.setattr 0x0", "gap: ios.setattr 0x2"])
        lines = listing.read_text().splitlines()
        self.assertEqual(lines[0], "# id detail count first_lr")
        self.assertEqual(sorted(lines[1:]), ["cpu.sc 0x5 2 0x80001234", "ios.setattr 0x0 2 0x80001234",
                                             "ios.setattr 0x2 1 0x80001234"])

    def test_gaps_strict_mode_stops_at_the_first(self):
        result, listing = self.run_gaps(WII_RECOMP_GAPS_STRICT="1")
        self.assertEqual(result.returncode, 12, result.stderr)
        self.assertIn("stop: ios.setattr isn't done yet", result.stderr)
        self.assertEqual(listing.read_text().splitlines()[1:], ["ios.setattr 0x0 1 0x80001234"])

    def test_window_placement_settings(self):
        self.build_and_run([HERE / "c/test_window_place.c", RUNTIME / "window_place.c"])

    @unittest.skipUnless(sys.platform == "darwin" and Path("/opt/homebrew/include/spirv_cross/spirv_cross_c.h").exists(),
                         "needs macOS with Homebrew's shaderc and spirv-cross")
    def test_metal_shader_translation(self):
        libraries = ["-I/opt/homebrew/include", "-L/opt/homebrew/lib", "-lshaderc_shared"]
        libraries += [f"-lspirv-cross-{name}" for name in ["c", "msl", "glsl", "hlsl", "cpp", "reflect", "util", "core"]] + ["-lc++"]
        self.build_and_run([HERE / "c/test_metal_shader.c", RUNTIME / "gx_metal_shader.c"], flags=libraries)

    @unittest.skipUnless(sys.platform == "darwin" and Path("/opt/homebrew/include/GLFW/glfw3.h").exists(),
                         "needs macOS and Homebrew GLFW")
    def test_metal_efb_sampling_is_independent_of_region_size(self):
        flags = ["-fobjc-arc", "-ffunction-sections", "-fdata-sections", "-Wl,-dead_strip",
                 "-I/opt/homebrew/include", "-L/opt/homebrew/lib", "-lglfw",
                 "-framework", "Metal", "-framework", "QuartzCore", "-framework", "Cocoa"]
        program = self.compile([HERE / "c/test_metal_efb_sampling.m"], flags=flags)
        for numerator, denominator in ((1, 1), (2, 1), (3, 2), (3, 1)):
            result = subprocess.run([str(program), str(numerator), str(denominator)], capture_output=True,
                                    text=True, timeout=20)
            if result.returncode == 77:
                self.skipTest("no Metal device available")
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)

    @unittest.skipUnless(sys.platform == "darwin" and Path("/opt/homebrew/include/GLFW/glfw3.h").exists(),
                         "needs macOS and Homebrew GLFW")
    def test_metal_draw_reuse_preserves_order_and_invalidates_state(self):
        flags = ["-fobjc-arc", "-ffunction-sections", "-fdata-sections", "-Wl,-dead_strip",
                 "-I/opt/homebrew/include", "-L/opt/homebrew/lib", "-lglfw",
                 "-framework", "Metal", "-framework", "QuartzCore", "-framework", "Cocoa"]
        program = self.compile([HERE / "c/test_metal_draw_reuse.m"], flags=flags)
        for mode in ("on", "off"):
            result = subprocess.run([str(program), mode], capture_output=True, text=True, timeout=20)
            if result.returncode == 77:
                self.skipTest("no Metal device available")
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)

    def test_video_interface_timing(self):
        self.build_and_run([HERE / "c/test_vi.c", RUNTIME / "vi.c"])

    def test_clock_chip_on_the_expansion_bus(self):
        self.build_and_run([HERE / "c/test_exi.c"])

    def test_gamecube_disc_drive_registers(self):
        self.build_and_run([HERE / "c/test_di.c"])

    def test_controller_ports(self):
        self.build_and_run([HERE / "c/test_si.c"])

    def test_system_calls_and_floating_point_modes(self):
        self.build_and_run([HERE / "c/test_processor.c", RUNTIME / "processor.c"])

    def test_helpers_shared_with_translated_code(self):
        self.build_and_run([HERE / "c/test_cpu_helpers.c", RUNTIME / "quantized.c"])

    def test_clock(self):
        self.build_and_run([HERE / "c/test_clock.c"])

    def test_fifo_ring_and_bursts(self):
        self.build_and_run([HERE / "c/test_fifo.c"])

    def test_attachment_encryption_and_layout(self):
        self.build_and_run([HERE / "c/test_attachment.c"])

    def test_camera_dots_and_formats(self):
        self.build_and_run([HERE / "c/test_camera.c"])

    def test_board_calibration_and_readings(self):
        self.build_and_run([HERE / "c/test_board.c"])

    def test_storage_is_never_written(self):
        storage, saves = self.folder / "storage", self.folder / "saves"
        (storage / "shared2").mkdir(parents=True)
        (storage / "shared2/only_storage").write_text("old")
        (storage / "shared2/read_only").write_text("keep")
        saves.mkdir()
        before = tree(storage)
        os.chmod(storage / "shared2/read_only", 0o444)
        self.build_and_run([HERE / "c/test_storage.c", RUNTIME / "fs.c", RUNTIME / "files.c", RUNTIME / "gaps.c"], storage, saves)
        os.chmod(storage / "shared2/read_only", 0o644)
        self.assertEqual({k: v[0] for k, v in tree(storage).items()}, {k: v[0] for k, v in before.items()})
        self.assertEqual((saves / "shared2/only_storage").read_text()[:3], "new")

    def test_system_files_made_on_a_new_wii(self):
        storage, saves = self.folder / "storage", self.folder / "saves"
        (storage / "shared2/wc24").mkdir(parents=True)
        (storage / "shared2/wc24/nwc24msg.cfg").write_bytes(b"WcCf" + bytes(0x3fc))
        (saves / "tmp/sys").mkdir(parents=True)  # Half a save a game was making when the power went.
        (saves / "tmp/sys/partial").write_bytes(b"half")
        (saves / "kept").write_text("beside /tmp")
        before = tree(storage)
        self.build_and_run([HERE / "c/test_system_files.c", RUNTIME / "system_files.c", RUNTIME / "fs.c",
                            RUNTIME / "files.c", RUNTIME / "gaps.c", RUNTIME / "wc24.c"], storage, saves)
        self.assertEqual(tree(storage), before)
        # IOS empties /tmp as it starts, and only /tmp.
        self.assertTrue((saves / "tmp").is_dir())
        self.assertEqual(list((saves / "tmp").iterdir()), [])
        self.assertEqual((saves / "kept").read_text(), "beside /tmp")

    def test_low_memory_a_disc_starts_with(self):
        self.build_and_run([HERE / "c/test_loader.c", RUNTIME / "loader.c"])

    def test_modules_loaded_at_run_time(self):
        sources = [HERE / "c/test_modules.c", RUNTIME / "dispatch.c", RUNTIME / "interp.c", RUNTIME / "quantized.c", RUNTIME / "profile.c"]
        self.build_and_run(sources, "match")
        program = self.compile(sources)
        self.build_and_run(sources, "rel")
        for mode in ("mem2", "mem2-internal", "mem2-predicted"):
            result = subprocess.run([str(program), mode], capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        for mode, message in (("changed", "isn't what was translated"), ("no-native-import", "has no native code"),
                              ("rel-elsewhere", "where it was translated to call"), ("other-module", "no native code at")):
            result = subprocess.run([str(program), mode], capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 4, result.stdout + result.stderr)
            self.assertIn(message, result.stderr)

    def test_installed_titles(self):
        storage, saves = self.folder / "storage", self.folder / "saves"
        make_storage(storage)
        saves.mkdir()
        self.build_and_run([HERE / "c/test_titles.c", RUNTIME / "titles.c", RUNTIME / "files.c", RUNTIME / "gaps.c"], storage, saves)

    def test_es_requests(self):
        storage, saves, disc = self.folder / "storage", self.folder / "saves", self.folder / "disc"
        make_storage(storage)
        saves.mkdir()
        (saves / "opera.arc").write_bytes(opera_archive())  # test_es.c puts it in place of a content.
        (disc / "sys").mkdir(parents=True)
        (disc / "files").mkdir()
        (disc / "sys/boot.bin").write_bytes(b"SAAA01".ljust(0x440, b"\0"))  # A disc is in.
        (disc / "sys/fst.bin").write_bytes(struct.pack(">BBHII", 1, 0, 0, 0, 1) + b"\0")
        (disc / "sys/main.dol").write_bytes(bytes(0x100))
        disc_ticket = bytearray(ticket(0x0001000053414141))
        struct.pack_into(">I", disc_ticket, 0x1d0, 0x99887766)
        (disc / "ticket.bin").write_bytes(disc_ticket)
        sources = ["test_es.c", "es.c", "es_titles.c", "es_content.c", "opera_trust.c", "titles.c", "files.c", "drive.c", "disc_pack.c", "memory_watch.c", "title.c"]
        self.build_and_run([HERE / "c" / sources[0]] + [RUNTIME / name for name in sources[1:]], storage, saves, disc / "sys")


class ExitTasks(unittest.TestCase):
    def test_power_off_does_what_exit_would(self):
        # The console's power-off ends the program with _exit, which runs no atexit
        # handlers, so it calls each one itself (console.c). One left out there was the
        # local server left running after the window closed.
        registered = {name: source.name for source in RUNTIME.glob("*.c")
                      for name in re.findall(r"\batexit\((\w+)\)", source.read_text())}
        self.assertGreaterEqual(len(registered), 5)
        console = (RUNTIME / "console.c").read_text()
        power_off = re.search(r"void console_power_off\(const char \*how\) \{(.*?)\n\}", console, re.S).group(1)
        missing = {name: source for name, source in registered.items() if not re.search(rf"\b{name}\(\);", power_off)}
        self.assertEqual(missing, {})


def tmd(title, contents, ios=0x0000000100000050, version=0x1234, boot=1):
    """A made-up TMD: header fields only, no real signature. contents: (id, index, type, data)."""
    header = bytearray(0x1e4)
    header[0x180] = 1
    struct.pack_into(">QQ", header, 0x184, ios, title)
    struct.pack_into(">HHH", header, 0x1dc, version, len(contents), boot)
    for content_id, index, kind, data in contents:
        header += struct.pack(">IHHQ", content_id, index, kind, len(data)) + hashlib.sha1(data).digest()
    return bytes(header)


def ticket(title):
    data = bytearray(0x2a4)
    struct.pack_into(">QIQ", data, 0x1d0, 0x1122334455667788, 0, title)
    return bytes(data)


def opera_archive():
    """A U8 archive as a channel carries Opera in: opera/opcacrt6.dat, its list of trusted
    authorities (a 12-byte header, then entries), beside another file."""
    names = b"\0opera\0opcacrt6.dat\0readme\0"
    nodes_at, count = 0x20, 4
    data_at = (nodes_at + count * 12 + len(names) + 0x1f) & ~0x1f
    trusted, readme = b"0000HEADER00NINTENDO-CA", b"other file"
    nodes = struct.pack(">IIIIIIIIIIII", 1 << 24 | 0, 0, count, 1 << 24 | 1, 0, 3,
                        7, data_at, len(trusted), 20, data_at + 0x20, len(readme))
    header = struct.pack(">IIII", 0x55aa382d, nodes_at, count * 12 + len(names), data_at).ljust(nodes_at, b"\0")
    body = (header + nodes + names).ljust(data_at, b"\0") + trusted.ljust(0x20, b"\0") + readme
    return body


def make_storage(root):
    """A made-up console storage: a menu with a private and a shared content and a
    ticket, a channel with no ticket, and a channel whose TMD is cut short."""
    private, shared = b"private", b"share"
    menu = root / "title/00000001/00000002/content"
    menu.mkdir(parents=True)
    (menu / "title.tmd").write_bytes(tmd(0x0000000100000002, [(0x1f, 0, 1, private), (0x20, 1, 0x8001, shared)]))
    (menu / "0000001f.app").write_bytes(private)
    (root / "shared1").mkdir()
    (root / "shared1/00000007.app").write_bytes(shared)
    (root / "shared1/content.map").write_bytes(b"00000006" + bytes(20) + b"00000007" + hashlib.sha1(shared).digest())
    (root / "ticket/00000001").mkdir(parents=True)
    (root / "ticket/00000001/00000002.tik").write_bytes(ticket(0x0000000100000002))
    channel = root / "title/00010001/48414141/content"
    channel.mkdir(parents=True)
    (channel / "title.tmd").write_bytes(tmd(0x0001000148414141, []))
    broken = root / "title/00010001/48424242/content"
    broken.mkdir(parents=True)
    (broken / "title.tmd").write_bytes(tmd(0x0001000148424242, [(1, 0, 1, b"x")])[:-10])
    (root / "title/00010001/48434343").mkdir(parents=True)  # A save with no title installed.


if __name__ == "__main__":
    unittest.main()
