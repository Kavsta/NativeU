"""recomp/tools/shader_seed.py on made-up recipes and a made-up capture: every key with every pipeline state."""
import importlib.util
import pathlib
import struct
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("shader_seed", pathlib.Path(__file__).parent.parent / "recomp/tools/shader_seed.py")
shader_seed = importlib.util.module_from_spec(spec)
spec.loader.exec_module(shader_seed)

SIZE = 20 + shader_seed.STATE
NONE = bytes(shader_seed.STATE)


def header(title=1):
    return struct.pack("<4s7I", b"WRSR", 1, SIZE, 0x00010000, title, 0, 0, 0)


def recipe(key, state=NONE):
    return bytes([key]) * 20 + state


def state(blend=0, source=0, depth=0, color=1, alpha=0, cull=0):
    return bytes([blend, 0, 0, source, 0, 0, 0, depth, 0, 0, color, alpha, cull])


def capture(*recipes):
    out = b"YSHCAP01" + struct.pack("<II", 1, 0)
    body = b""
    for one in recipes:
        blob = struct.pack("<QII", 5, shader_seed.RECIPE_BLOB, 0) + header() + one
        other = struct.pack("<QII", 6, 1, 0) + b"state"
        for item in (other, blob):
            body += struct.pack("<II", 1, len(item)) + item + bytes(-len(item) % 4)
    return out + struct.pack("<IIIIQ", shader_seed.CHUNK_TAG, 0, len(body), len(body), 0) + body


class Seed(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)

    def write(self, name, data):
        path = pathlib.Path(self.folder.name) / name
        path.write_bytes(data)
        return str(path)

    def merged(self, *paths):
        out = str(pathlib.Path(self.folder.name) / "out.bin")
        self.assertEqual(shader_seed.main([out, *paths]), 0)
        return shader_seed.records(pathlib.Path(out).read_bytes())[1]

    def test_keys_without_a_state_get_every_state_seen(self):
        blended, plain = state(blend=1, source=6), state()
        bare = self.write("switch.bin", header() + recipe(1) + recipe(2))
        mac = self.write("mac.bin", header() + recipe(2, plain))
        cap = self.write("wcap.yshcap", capture(recipe(3, blended)))
        out = self.merged(bare, mac, cap)
        self.assertEqual(sorted(out), sorted(recipe(k, s) for k in (1, 2, 3) for s in (plain, blended)))

    def test_states_that_build_the_same_pipeline_count_once(self):
        # Depth, culling and the factors of blending that is off are not part of a pipeline.
        path = self.write("a.bin", header() + recipe(1, state(depth=1)) + recipe(1, state(cull=2)) + recipe(1, state(source=3)))
        self.assertEqual(len(self.merged(path)), 1)

    def test_a_bounding_box_program_stays_one_in_every_state(self):
        boxed = state(depth=1)[:9] + b"\x80" + state()[10:]
        path = self.write("a.bin", header() + recipe(1, boxed) + recipe(1, state(blend=1, source=6)))
        out = self.merged(path)
        self.assertEqual(sorted((one[-shader_seed.STATE + 9], one[-shader_seed.STATE]) for one in out),
                         [(0, 0), (0, 1), (0x80, 0), (0x80, 1)])

    def test_no_state_anywhere_keeps_the_keys(self):
        self.assertEqual(self.merged(self.write("a.bin", header() + recipe(1))), [recipe(1)])

    def test_another_title_is_refused(self):
        first, second = self.write("a.bin", header() + recipe(1)), self.write("b.bin", header(2) + recipe(1))
        with self.assertRaises(SystemExit):
            self.merged(first, second)

    def test_a_torn_capture_chunk_and_record_end_the_reading(self):
        cap = self.write("t.yshcap", capture(recipe(1, state()))[:-3])
        whole = self.write("a.bin", header() + recipe(2, state()) + b"torn")
        self.assertEqual(self.merged(whole, cap), [recipe(2, state())])


if __name__ == "__main__":
    unittest.main()
