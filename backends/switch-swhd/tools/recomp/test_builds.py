#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Unit tests for the build registry and the address maps: python3 test_builds.py

No game files. (shared2) This fork carries no regional maps (tools/recomp/builds/*.json is absent): the tests that
read the original port's USA/EU maps and hooks_*.txt files are rewritten on a synthetic map and synthetic hooks
files, so they test the code here instead of data this repository does not have. Titles of their own
(titles/<t>/title.toml) are checked against their profiles.
"""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import builds  # noqa: E402
import titles  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))

# a synthetic second build: code shifted +0x20 from 0x02100000 and +0x8C0 from 0x02800000; data +0x18 from 0x10100000;
# one function compiled shorter (0x02200000, 0x40 bytes canonical, 0x20 here)
FAKE = {"name": "ALT", "title_id": "0005000010FFFF00", "rpx_sha256": "f" * 64,
        "code_bounds": ["02000000", "02900000"], "data_bounds": ["10000000", "10600000"],
        "code_steps": [["02000000", 0], ["02100000", 32], ["02200040", 0], ["02800000", 0x8C0]],
        "data_steps": [["10000000", 0], ["10100000", 24]],
        "differing_functions": [["02200000", 64, "02200020", 32]]}


class Registry(unittest.TestCase):
    def setUp(self):
        self.old = os.environ.get("YEXP_TITLE")

    def tearDown(self):
        if self.old is None:
            os.environ.pop("YEXP_TITLE", None)
        else:
            os.environ["YEXP_TITLE"] = self.old

    def test_canonical_is_the_identity(self):
        c = builds.canonical_build()
        self.assertTrue(c.canonical)
        self.assertEqual(c.name, builds.canonical_name())
        for a in (0x02000020, 0x025F172C, 0x028F8250, 0x101F4BAC, 0x1046F0B0):
            self.assertEqual(c.code(a), a)
            self.assertEqual(c.data(a), a)
            self.assertFalse(c.body_differs(a))
        self.assertEqual(c.code_steps(), [(0, 0)])

    def test_registry_without_maps(self):
        names = [b.name for b in builds.all_builds()]
        self.assertEqual(names[0], builds.canonical_name())
        self.assertEqual(len(names), len(set(names)))
        self.assertIsNone(builds.by_name("nonesuch"))
        self.assertEqual(builds.by_name(builds.canonical_name().lower()).name, builds.canonical_name())

    def test_titles_and_hashes(self):
        for b in builds.all_builds():
            self.assertRegex(b.sha256, r"^[0-9a-f]{64}$")
            self.assertRegex(b.title_id, r"^00050000[0-9A-Fa-f]{8}$")

    @unittest.skipIf(titles.tomllib is None, "tomllib (Python 3.11+)")
    def test_title_profiles(self):
        for t in titles.names():
            builds.set_title(t)
            p = titles.load(t)
            c = builds.canonical_build()
            self.assertEqual((c.name, c.title_id, c.sha256), (p["recomp_name"], p["title_id"], p["rpx_sha256"]))
            self.assertEqual(builds.all_builds()[0].name, c.name)
            self.assertEqual(len(builds.all_builds()), 1)  # a title of its own: no other builds
            self.assertEqual(builds.hook_files(), [os.path.join(titles.TITLES_DIR, t, "hooks.txt")])
            self.assertEqual(builds.by_title(p["title_id"]).name, c.name)
        with self.assertRaises(SystemExit):
            builds.set_title("nonesuch")


class Identify(unittest.TestCase):
    def test_a_file_that_is_no_build(self):
        self.assertIsNone(builds.identify(__file__))

    def test_by_sha256(self):
        c = builds.canonical_build()
        self.assertEqual(builds.by_sha256(c.sha256).name, c.name)
        self.assertIsNone(builds.by_sha256("0" * 64))

    def test_identify_hashes_the_file(self):
        with tempfile.NamedTemporaryFile(delete=False) as f:
            f.write(b"abc")
        try:
            self.assertEqual(builds.file_sha256(f.name),
                             "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
        finally:
            os.unlink(f.name)


class Maps(unittest.TestCase):
    def setUp(self):
        self.alt = builds.Build(FAKE)

    def test_bounds_refuse_unverified_addresses(self):
        for kind in ("code", "data"):
            lo, hi = self.alt.bounds[kind]
            translate = getattr(self.alt, kind)
            for address in (lo - 1, hi, 0xFFFFFFFF):
                with self.assertRaises(ValueError):
                    translate(address)

    def test_noncanonical_map_requires_bounds(self):
        with self.assertRaisesRegex(ValueError, "bounds"):
            builds.Build({"name": "ALT", "title_id": "0005000010FFFF00", "rpx_sha256": "0" * 64})
        with self.assertRaisesRegex(ValueError, "bounds"):
            builds.Build(dict(FAKE, code_bounds=["02900000", "02000000"]))

    def test_invalid_shift_tables_are_refused(self):
        for steps in (([8, 0], [4, 0]), ([4, 0], [4, 1]), ([4, -8],), ([4, 0x80000000],)):
            with self.assertRaises(ValueError):
                builds._Shift(steps)

    def test_known_addresses(self):
        self.assertEqual(self.alt.code(0x02000020), 0x02000020)
        self.assertEqual(self.alt.code(0x02100000), 0x02100020)
        self.assertEqual(self.alt.code(0x028F8250), 0x028F8B10)
        self.assertEqual(self.alt.data(0x10000010), 0x10000010)
        self.assertEqual(self.alt.data(0x10100000), 0x10100018)

    def test_inverse_round_trip(self):
        for a in (0x02000020, 0x020FFFFC, 0x02100000, 0x02100004, 0x02200000, 0x02200040, 0x027FFFFC, 0x02800000,
                  0x028F8250):
            if self.alt.body_differs(a):
                continue
            self.assertEqual(self.alt.canon_code(self.alt.code(a)), a, "%08X" % a)

    def test_differing_function_entry_round_trips(self):
        for canon, _, addr, _ in self.alt.differing:
            self.assertEqual(self.alt.code(canon), addr)
            self.assertEqual(self.alt.canon_code(addr), canon)

    def test_inside_a_differing_function_has_no_mapping(self):
        self.assertTrue(self.alt.body_differs(0x02200000 + 0x30))
        self.assertFalse(self.alt.body_differs(0x02200000 - 4))
        self.assertFalse(self.alt.body_differs(0x02200040))
        with self.assertRaises(ValueError):
            self.alt.code(0x02200030)

    def test_steps_sorted(self):
        self.assertEqual([a for a, _ in self.alt.code_steps()], sorted(a for a, _ in self.alt.code_steps()))
        self.assertEqual(self.alt.data_steps()[0], (0x10000000, 0))


class Hooks(unittest.TestCase):
    def write(self, d, name, text):
        p = os.path.join(d, name)
        with open(p, "w") as f:
            f.write(text)
        return p

    def test_read_hooks_and_the_builds_directive(self):
        alt = builds.Build(FAKE)
        with tempfile.TemporaryDirectory() as d:
            a = self.write(d, "hooks.txt", "# comment\n02100000\n@02100004  # a site\n\n")
            b = self.write(d, "hooks_only.txt", "# builds: %s\n02000020\n" % builds.canonical_name())
            entries, skipped = builds.read_hooks([a, b, os.path.join(d, "missing.txt")], alt)
            self.assertEqual(skipped, [("hooks_only.txt", builds.canonical_name())])
            self.assertEqual([(s, c, x) for s, c, x, _ in entries], [(False, 0x02100000, 0x02100020),
                                                                      (True, 0x02100004, 0x02100024)])
            self.assertEqual(entries[1][3], "hooks.txt:3")
            entries, skipped = builds.read_hooks([a, b], builds.canonical_build())
            self.assertEqual(skipped, [])
            self.assertEqual(len(entries), 3)
            for _, canon, addr, _ in entries:
                self.assertEqual(canon, addr)

    def test_hook_files_and_decomp_only(self):
        old = os.environ.pop("YEXP_TITLE", None)
        try:
            with tempfile.TemporaryDirectory() as d:
                for n in ("hooks.txt", "hooks_x.txt", "decomp_only_hooks_font.txt"):
                    self.write(d, n, "")
                normal = builds.hook_files(d)
                decomp = builds.decomp_only_hook_files(d)
                self.assertEqual([os.path.basename(p) for p in normal], ["hooks.txt", "hooks_x.txt"])
                self.assertEqual([os.path.basename(p) for p in decomp], ["decomp_only_hooks_font.txt"])
                self.assertFalse(set(normal) & set(decomp))
        finally:
            if old is not None:
                os.environ["YEXP_TITLE"] = old

    def test_the_repository_hooks_read_for_the_canonical_build(self):
        entries, skipped = builds.read_hooks(builds.hook_files(), builds.canonical_build())
        self.assertEqual(skipped, [])
        self.assertGreater(len(entries), 0)  # (the repository's hooks.txt has rows: an empty read is a bug)
        for site, canon, addr, where in entries:
            self.assertEqual(canon, addr)
            self.assertTrue(0x02000000 <= canon < 0x10000000, where)


class NativeBoundaries(unittest.TestCase):
    def test_randomized_build_cannot_override_seed_code_with_decomp(self):
        from types import SimpleNamespace
        from unittest.mock import patch
        from recomp import Recompiler
        with patch('recomp.Program') as program:
            with self.assertRaisesRegex(ValueError, 'decompiled function replacements'):
                Recompiler('unused.rpx', SimpleNamespace(randomizer=True), decomp_hooks='decomp.txt')
            program.assert_not_called()

    def test_generated_identity_keeps_exact_rpx_hash_for_runtime_seed_check(self):
        from io import StringIO
        from recomp import Recompiler
        compiler = Recompiler.__new__(Recompiler)
        for identity in ('a'*64, 'b'*64):
            compiler.build = builds.Build(dict(name=builds.canonical_name(), title_id='0005000010143599', rpx_sha256=identity))  # (canonical: no bounds needed)
            output = StringIO()
            compiler.write_build_map(output)
            self.assertIn('const char g_guest_build_rpx_sha256[] = "%s";' % identity, output.getvalue())

    def test_hooks_and_sites_use_guarded_calls_in_each_symbol_map(self):
        from types import SimpleNamespace
        from recomp import Recompiler
        for address in (0x1000, 0x2000):
            compiler = Recompiler.__new__(Recompiler)
            compiler.p = SimpleNamespace(text_hi=address + 4, word=lambda _: 0x60000000)  # nop
            compiler.func_end = lambda _: address + 4
            compiler.hooks = {address}
            compiler.sites = {address}
            compiler.mod_hooks = False
            compiler.preserve_registers = False
            compiler.imm_override = {}
            compiler.canon_of = {address: 0x1000}
            compiler.build = SimpleNamespace(canon_code=lambda a: a)
            emitted, count = compiler.emit_function(address)
            self.assertEqual(count, 1)
            # (this fork) hooks: PPC_HOOK_CALL, ppc_host_call except on the Switch (runtime/include/ppc.h); sites
            # stay plain calls (leaflocal.py's register write-back recognises them by that form)
            self.assertIn("PPC_HOOK_CALL(c, hook_00001000)", emitted)
            self.assertIn("site_00001000(c)", emitted)
            self.assertNotIn("hook_00001000(c)", emitted)


if __name__ == "__main__":
    unittest.main(verbosity=2)
