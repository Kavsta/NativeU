import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

if __package__:
    from . import native_edges as edges
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import native_edges as edges


def rpx(base=0x1000):
    data = bytearray(52 + 40 * 3 + 16 + 4)
    data[:9] = b"\x7fELF\x01\x02\x01\xca\xfe"
    struct.pack_into(">HH", data, 16, 0xfe01, 0x14)
    struct.pack_into(">I", data, 24, base)
    struct.pack_into(">I", data, 32, 52)
    struct.pack_into(">H", data, 40, 52)
    struct.pack_into(">HH", data, 46, 40, 3)
    struct.pack_into(">5I", data, 96, 1, 6, base, 172, 16)
    struct.pack_into(">5I", data, 136, 1, 0x08000006, base + 0x30, 188, 4)
    struct.pack_into(">I", data, 188, 0x20)
    return data


class TestNativeEdges(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        (root / "code").mkdir()
        self.source = root / "code/game.rpx"
        self.source.write_bytes(rpx())
        self.app = root / "code/app.xml"
        self.app.write_text("update-v1")
        self.inputs = [self.source]
        for name in ("config", "functions", "generator", "scope"):
            path = root / name
            path.write_text(name)
            self.inputs.append(path)
        self.scope = self.inputs[-1]
        self.scope.write_text("00001000\n00001004\n00001008\n0000100C\n00001040\n")
        self.raw = root / "capture"
        self.sidecar = root / "sidecar"
        self.identity = edges.identity(*self.inputs)
        self.header = f"NWIIU-EDGES 1 {edges.token(self.identity)}\n"
        self.plan_header = f"# RPX-SHA256 {self.identity['executable_sha256']}\n"

    def capture(self, *rows):
        hits = sum(int(line.split()[-1]) for line in rows)
        self.raw.write_text(self.header + "\n".join(rows) + f"\nEND {len(rows)} {hits} 0\n")

    def test_collection_and_use(self):
        if __package__:
            from . import native_build as builder
        else:
            import native_build as builder
        self.inputs[1].write_text('target_prefix = "fixture"')
        work = self.source.parent.parent / "cache"
        work.mkdir()
        self.inputs[3] = work / "runner/nWiiURecomp/nwiiu-recompile"
        self.inputs[3].parent.mkdir(parents=True)
        self.inputs[3].write_bytes(b"fixture")
        key = edges.token(edges.identity(*self.inputs))
        self.header = f"NWIIU-EDGES 1 {key}\n"
        self.capture("0 00001000 00001004 01 140")
        phases = []

        def simulate(command, **kwargs):
            if "--config" not in command:
                return
            out = command[-1]
            out.mkdir(exist_ok=True)
            (out / "program.cmake").touch()
            (out / "block_1.cpp").write_text("unaffected")
            if "--edge-sources" in command:
                phases.append("collect")
            else:
                path = command[command.index("--hot-successors") + 1]
                self.assertEqual(path.read_text(), self.plan_header + "00001000 00001004\n")
                phases.append("apply")
            (out / "block_2.cpp").write_text(phases[-1])

        with patch.object(builder, "run", side_effect=simulate):
            args = work, self.source, self.inputs[1], 2, work, self.inputs[2]
            builder.compile_wiiu(*args, fast=True, edge_sources=self.scope)
            stable = work / "generated/block_1.cpp"
            os.utime(stable, (1, 1))
            for _ in range(2):
                builder.compile_wiiu(*args, fast=True, edge_sources=self.scope, edge_profile=self.raw)
            self.assertEqual(phases, ["collect", "apply"])
            self.assertEqual(stable.stat().st_mtime, 1)
            self.app.write_text("different update")
            with self.assertRaises((ValueError, OSError)):
                builder.compile_wiiu(*args, fast=True, edge_sources=self.scope, edge_profile=self.raw)
            self.assertEqual(phases, ["collect", "apply"])

    def test_normalized_and_aggregated(self):
        self.capture("0 00001000 00001004 01 140", "1 00001000 00001004 01 60",
                     "0 00001004 00001004 02 180", "0 00001004 00001008 03 20",
                     "1 00001008 00001040 03 150", "1 00001040 00001040 02 95",
                     "0 0000100C 00001000 11 5", "0 00001040 80001234 34 5")
        result, report = edges.analyze(self.raw, self.identity)
        self.assertEqual(result, self.plan_header +
                         "00001000 00001004\n00001004 00001004\n00001008 00001040\n")
        self.assertEqual(report["hits"], 655)
        self.assertEqual(report["selected_hits"], 530)
        self.assertEqual(report["observed_sources"], 5)
        self.assertEqual(report["exits"], {"chain": 645, "guard": 5, "import": 5})
        self.assertEqual(report["edges"][-1]["to_offset"], None)
        self.assertEqual(report["edges"][2]["to_offset"], 8)
        self.assertEqual(report["edges"][3]["to_offset"], 0x40)
        self.assertEqual(edges.plan(self.raw, self.identity, limit=1),
                         self.plan_header + "00001000 00001004\n")

    def test_exits_and_outside_targets_never_selected(self):
        self.capture("0 00001000 00001004 01 400", "0 00001000 00001004 21 100",
                     "0 00001004 00001008 04 500", "0 00001008 00001000 60 10",
                     "0 00001008 00001018 01 500", "1 0000100C 00001004 43 500",
                     "0 00001040 00001004 54 500")
        with self.assertRaisesRegex(ValueError, "No observed"):
            edges.plan(self.raw, self.identity)
        self.assertEqual(edges.plan(self.raw, self.identity, percent=80),
                         self.plan_header + "00001000 00001004\n")
        for key, value in (("limit", 4097), ("minimum", 0), ("percent", 101)):
            with self.assertRaises(ValueError):
                edges.plan(self.raw, self.identity, **{key: value})

    def test_deterministic_ties(self):
        self.capture("0 00001000 00001008 02 200", "0 00001000 00001004 03 200")
        self.assertEqual(edges.plan(self.raw, self.identity, percent=50),
                         self.plan_header + "00001000 00001004\n")

    def test_build_identity_and_stale_capture(self):
        edges.write_sidecar(self.sidecar, self.identity)
        edges.write_sidecar(self.sidecar, self.identity)
        self.assertEqual(json.loads(self.sidecar.read_text()), self.identity)
        self.capture("0 00001000 00001004 01 400")
        for path in self.inputs[:-1] + [self.app, self.scope]:
            original = path.read_bytes()
            path.write_bytes(original + (b"00001030\n" if path == self.scope else b"changed"))
            changed = edges.identity(*self.inputs)
            with self.assertRaises(ValueError):
                edges.verify_sidecar(self.sidecar, changed)
            with self.assertRaises(ValueError):
                edges.plan(self.raw, changed)
            path.write_bytes(original)
        with patch.dict(os.environ, NWIIU_INTEGER_REGIONS=(
                "0" if self.identity["options"]["INTEGER_REGIONS"] else "1")):
            with self.assertRaises(ValueError):
                edges.plan(self.raw, edges.identity(*self.inputs))
        with patch.dict(os.environ, NWIIU_PAIR_SPANS=(
                "0" if self.identity["options"].get("PAIR_SPANS") else "1")):
            with self.assertRaises(ValueError):
                edges.plan(self.raw, edges.identity(*self.inputs))
        for key in ("abi", "architecture", "title_id", "schema"):
            with self.assertRaises(ValueError):
                edges.plan(self.raw, dict(self.identity, **{key: "different"}))
        self.source.write_bytes(rpx(0x2000))
        with self.assertRaises(ValueError):
            edges.identity(*self.inputs)
        self.scope.write_text("00002000\n")
        with self.assertRaises(ValueError):
            edges.plan(self.raw, edges.identity(*self.inputs))

    def test_reject_bad_scope(self):
        for text in ("00001010\n", "00001001\n", "00001000\n00001000\n", "", "xyz"):
            self.scope.write_text(text)
            with self.assertRaises(ValueError):
                edges.identity(*self.inputs)
        self.scope.write_text("00001000\n")
        self.source.write_bytes(rpx()[:-1])
        with self.assertRaises(ValueError):
            edges.identity(*self.inputs)

    def test_incomplete_or_lossy(self):
        row = "0 00001000 00001004 01 100\n"
        for end in ("", "END 1 100 0", "END 1 100 1\n", "END 2 100 0\n",
                    "END 1 101 0\n", "END 1 100 0\nextra", row + "END 2 200 0\n"):
            self.raw.write_text(self.header + row + end)
            with self.assertRaises(ValueError):
                edges.plan(self.raw, self.identity)
        for bad in ("0 00001030 00001004 01 100", "17 00001000 00001004 01 100",
                    "0 00001000 00001004 80 100", "0 00001000 00001004 01 0",
                    "0 00001000 00001004 10 100", "0 00001000 00001004 61 100"):
            self.capture(bad)
            with self.assertRaises(ValueError):
                edges.plan(self.raw, self.identity)


if __name__ == "__main__":
    unittest.main()
