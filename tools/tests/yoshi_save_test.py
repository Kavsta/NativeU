#!/usr/bin/env python3
"""Unit tests for tools/yoshi_save.py on synthetic savedata.dat images only (no game data): header validation, slot layout,
course ids / warp list, clear-all + collectibles edits, resume label, beads cap, events, untouched bytes, CLI round trip.
Optional local check: YOSHI_SAVE=<path to a real savedata.dat> also round-trips that file (never committed)."""
import contextlib, io, json, os, struct, sys, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import yoshi_save as Y  # noqa: E402


def started_file():
    """Synthetic file whose slot 0 looks like a freshly started game: 55 course ids, a few events, a stage label."""
    b = Y.new_file()
    s = Y.slot_off(0)
    struct.pack_into(">Q", b, s, 0x3887502B7)
    Y.put(b, s + Y.COURSES, Y.NCOURSES)
    for i in range(Y.NCOURSES):
        Y.put(b, Y.rec_off(0, i), i)
    Y.put(b, s + Y.PROG + 0x4C, 197)
    Y.put(b, s + Y.EVENTS, 3)
    for k, eid in enumerate((0x4EB, 0x4EC, 0x4EE)):
        Y.put(b, s + Y.EVENTS + 4 + 8 * k, eid)
    return b


class Layout(unittest.TestCase):
    def test_constants_match_game(self):
        self.assertEqual(Y.SLOT_BASE + Y.NSLOTS * Y.SLOT_SIZE, Y.BODY_SIZE)
        self.assertEqual(Y.COURSES + 4 + Y.REC_MAX * Y.REC_SIZE, 0x82C)
        self.assertEqual(Y.EVENTS + 4 + Y.EVENT_MAX * 8, 0xD84)

    def test_new_file_valid_and_empty(self):
        b = Y.new_file()
        Y.check(b)
        d = Y.dump(b)
        self.assertIsNone(d["checksum"])
        self.assertEqual([s["used"] for s in d["slots"]], [False] * 3)
        self.assertTrue(all(b[i] == 0 for i in range(Y.BODY_SIZE, Y.FILE_SIZE)))

    def test_bad_header_and_size_rejected(self):
        b = Y.new_file()
        b[3] = 0x15
        with self.assertRaises(Y.SaveError):
            Y.check(b)
        with self.assertRaises(Y.SaveError):
            Y.check(bytearray(Y.FILE_SIZE))  # all zero (a fresh, never written file)
        with self.assertRaises(Y.SaveError):
            Y.check(Y.new_file()[:-1])

    def test_slot_range(self):
        with self.assertRaises(Y.SaveError):
            Y.slot_off(3)


class Courses(unittest.TestCase):
    def test_ids_and_names(self):
        self.assertEqual(Y.course_id(1, 1), 0)
        self.assertEqual(Y.course_id(6, 8), 52)
        self.assertEqual(Y.course_id(1, 9), 8)
        self.assertEqual(Y.course_id(0, 1), 54)
        self.assertEqual(Y.course_name(8), "W1-S")
        self.assertEqual(Y.course_name(52), "W6-8")
        with self.assertRaises(ValueError):
            Y.course_id(7, 1)

    def test_warp_list(self):
        w = Y.warp_list()
        self.assertEqual(len(w), Y.NCOURSES)
        self.assertEqual(sorted(x["id"] for x in w), list(range(Y.NCOURSES)))
        self.assertEqual(len({x["label"] for x in w}), Y.NCOURSES)
        self.assertEqual(sum(1 for x in w if x["secret"]), 7)
        by = {x["name"]: x for x in w}
        self.assertEqual(by["W1-1"]["label"], 197)
        self.assertEqual(by["W6-1"]["label"], 775)
        self.assertTrue(by["W6-8"]["stage"].startswith("W6_8_"))


class Edits(unittest.TestCase):
    def test_clear_all_only_touches_course_fields(self):
        b = started_file()
        before = bytes(b)
        Y.edit(b, 0, clear=True)
        d = Y.dump(b)["slots"][0]
        self.assertEqual(d["cleared"], Y.NCOURSES)
        self.assertEqual(d["perfect"], 0)
        for c in d["courses"]:
            self.assertEqual(c["flags"] & 1, 1)
            self.assertEqual(c["clears"], 1)
            self.assertEqual(c["best"], Y.DEBUG_BEST)
        lo, hi = Y.rec_off(0, 0), Y.rec_off(0, Y.NCOURSES)
        nodes = Y.slot_off(0) + Y.COURSE_FLAGS
        diff = [i for i in range(Y.FILE_SIZE) if before[i] != b[i]]
        self.assertTrue(diff and all(lo <= i < hi or nodes <= i < nodes + Y.NCOURSES for i in diff))

    def test_clear_all_opens_map_nodes(self):
        b = started_file()
        f = Y.slot_off(0) + Y.COURSE_FLAGS
        b[f + 7] = 0x4  # a freshly opened node: the reveal flag is replaced by "seen"
        Y.edit(b, 0, clear=True)
        self.assertEqual(Y.dump(b)["slots"][0]["open"], Y.NCOURSES)
        self.assertEqual(set(b[f:f + Y.NCOURSES]), {Y.COURSE_OPEN | Y.COURSE_SEEN})
        self.assertEqual(b[f + Y.NCOURSES], 0)

    def test_open_nodes_can_be_skipped(self):
        b = started_file()
        Y.edit(b, 0, clear=True, open_nodes=False)
        self.assertEqual(Y.dump(b)["slots"][0]["open"], 0)

    def test_collectibles_make_every_course_perfect(self):
        b = started_file()
        Y.edit(b, 0, collectibles=True)
        d = Y.dump(b)["slots"][0]
        self.assertEqual(d["perfect"], Y.NCOURSES)
        c = d["courses"][17]
        self.assertEqual((c["stamps"], c["set_a"], c["set_b"], c["hearts"]), (20, 5, 5, Y.HEARTS_FULL))

    def test_existing_progress_kept(self):
        b = started_file()
        r = Y.rec_off(0, 3)
        Y.put(b, r + 4, 0x2)
        Y.put(b, r + 0x14, 25)
        Y.put(b, r + 0x18, 1234)
        Y.put(b, r + 0x1C, 7)
        Y.edit(b, 0, clear=True, collectibles=True)
        c = Y.read_course(b, 0, 3)
        self.assertEqual((c["flags"], c["hearts"], c["best"], c["clears"]), (3, 25, 1234, 7))

    def test_only_subset(self):
        b = started_file()
        Y.edit(b, 0, clear=True, only=[0, 52])
        d = Y.dump(b)["slots"][0]
        self.assertEqual([c["name"] for c in d["courses"] if c["cleared"]], ["W1-1", "W6-8"])

    def test_empty_slot_gets_course_table(self):
        b = Y.new_file()
        Y.edit(b, 2, clear=True)
        d = Y.dump(b)["slots"]
        self.assertEqual(d[2]["course_count"], Y.NCOURSES)
        self.assertEqual(d[2]["cleared"], Y.NCOURSES)
        self.assertFalse(d[0]["used"])

    def test_corrupt_course_ids_refused(self):
        b = started_file()
        Y.put(b, Y.rec_off(0, 5), 9)
        with self.assertRaises(Y.SaveError):
            Y.edit(b, 0, clear=True)

    def test_beads_cap_events_and_resume(self):
        b = started_file()
        Y.edit(b, 0, beads=5000000, events_seen=True, at=Y.course_id(6, 3))
        d = Y.dump(b)["slots"][0]
        self.assertEqual(d["beads"], Y.BEADS_CAP)
        self.assertEqual([e["flags"] & 1 for e in d["events"]], [1, 1, 1])
        self.assertEqual(d["stage_label"], 244)
        p = Y.slot_off(0) + Y.PROG
        self.assertEqual([Y.u32(b, p + o) for o in (0x20, 0x44, 0x48)], [1, 6, 47])
        Y.edit(b, 0, at=54)
        self.assertEqual([Y.u32(b, p + o) for o in (0x20, 0x44, 0x48, 0x4C)], [1, 0, 54, 251])
        with self.assertRaises(Y.SaveError):
            Y.edit(b, 0, at=99)

    def test_noop_edit_is_identity(self):
        b = started_file()
        self.assertEqual(bytes(Y.edit(bytearray(b), 0)), bytes(b))

    def test_idempotent(self):
        b = started_file()
        Y.edit(b, 0, clear=True, collectibles=True)
        once = bytes(b)
        Y.edit(b, 0, clear=True, collectibles=True)
        self.assertEqual(bytes(b), once)


class Cli(unittest.TestCase):
    def run_cli(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = Y.main(list(args))
        return rc, out.getvalue()

    def test_edit_dump_roundtrip(self):
        with tempfile.TemporaryDirectory() as t:
            src, dst = os.path.join(t, "in.dat"), os.path.join(t, "out.dat")
            open(src, "wb").write(started_file())
            rc, msg = self.run_cli("edit", src, dst, "--clear-all", "--collectibles", "--beads", "500000", "--at", "W6-3")
            self.assertEqual(rc, 0)
            self.assertIn("55 open, 55 cleared, 55 perfect", msg)
            self.assertEqual(open(src, "rb").read(), bytes(started_file()))
            rc, js = self.run_cli("dump", "--brief", dst)
            d = json.loads(js)
            self.assertEqual(d["slots"][0]["beads"], 500000)
            self.assertNotIn("courses", d["slots"][0])
            with self.assertRaises(Y.SaveError):
                self.run_cli("edit", src, src, "--clear-all")

    def test_warps_cli(self):
        rc, js = self.run_cli("warps")
        self.assertEqual(len(json.loads(js)), Y.NCOURSES)


@unittest.skipUnless(os.environ.get("YOSHI_SAVE"), "local only: set YOSHI_SAVE=<savedata.dat>")
class LocalSave(unittest.TestCase):
    def test_roundtrip_real_save(self):
        raw = open(os.environ["YOSHI_SAVE"], "rb").read()
        b = bytearray(raw)
        Y.check(b)
        self.assertEqual(bytes(Y.edit(b, 0)), raw)
        Y.edit(b, 0, clear=True, collectibles=True)
        Y.check(b)
        self.assertEqual(Y.dump(b)["slots"][0]["perfect"], Y.NCOURSES)
        lo, hi = Y.rec_off(0, 0), Y.rec_off(0, Y.NCOURSES)
        nodes = Y.slot_off(0) + Y.COURSE_FLAGS
        self.assertTrue(all(lo <= i < hi or nodes <= i < nodes + Y.NCOURSES for i in range(len(raw)) if raw[i] != b[i]))


class OutOfRangeCourseTest(unittest.TestCase):
    def test_only_out_of_range_is_refused_and_leaves_buffer_untouched(self):
        for bad in (55, 60, 99, -1):
            b = Y.new_file()
            before = bytes(b)
            with self.assertRaises(Y.SaveError):
                Y.edit(b, 0, clear=True, only=[bad])
            self.assertEqual(bytes(b), before, bad)

    def test_cli_unknown_course_name_is_a_clean_error(self):
        with tempfile.TemporaryDirectory() as d:
            src, out = os.path.join(d, "in"), os.path.join(d, "out")
            open(src, "wb").write(bytes(Y.new_file()))
            for flag in ("--only", "--at"):
                with self.assertRaises(Y.SaveError):
                    Y.main(["edit", src, out, "--clear-all", flag, "W9-9"])
            self.assertFalse(os.path.exists(out))


if __name__ == "__main__":
    unittest.main()
