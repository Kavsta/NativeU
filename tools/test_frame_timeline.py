import io
import unittest

if __package__:
    from . import frame_timeline as timeline
else:
    import sys
    from pathlib import Path
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import frame_timeline as timeline


class TraceTests(unittest.TestCase):
    def load(self, *events, lost=0):
        return timeline.load(io.StringIO("kind,frame,ticket,ns,x,y,z\n" +
                             "\n".join(events) + f"\nend,0,0,0,{len(events)},{lost},0\n"))

    def test_overlap_and_wait_owners(self):
        rows = self.load("flip,1,1,100,1,125,50", "flip,2,5,240,3,245,150",
                         "wait,2,0,115,30,110,125", "wait,2,0,118,35,112,125",
                         "dispatch,2,0,129,35,125,60", "dispatch,2,0,133,30,125,75",
                         "commit,2,4,175,1,175,0", "commit,2,5,190,2,190,0",
                         "gpu,2,5,241,2,200,230", "gpu,2,4,242,1,190,220",
                         "drawable,1,1,110,6,0,0", "display,1,1,150,6,145,0",
                         "drawable,2,5,241,7,0,0", "display,2,5,270,7,260,0")
        item, = timeline.per_frame(rows, 2, 2, True)
        self.assertEqual(item["periods"], 2)
        self.assertEqual(item["waits"], 2)
        self.assertEqual(item["missing_dispatch"], 0)
        self.assertEqual(item["max_dispatch_delay_ms"], 8e-6)
        self.assertEqual(item["guest_cpu_ms"], 100e-6)
        self.assertEqual(item["gpu_busy_ms"], 40e-6)
        self.assertEqual(item["present_ms"], 115e-6)

    def test_unknowns_are_omitted(self):
        rows = self.load("flip,1,1,100,1,125,50", "flip,2,5,240,3,245,150",
                         "commit,2,5,185,1,175,0", "gpu,2,6,242,1,190,220")
        item, = timeline.per_frame(rows, 2, 2)
        self.assertEqual(item["missing_gpu"], 1)
        for key in ("gpu_busy_ms", "present_ms", "guest_cpu_ms"):
            self.assertNotIn(key, item)

    def test_reject_gaps(self):
        with self.assertRaises(ValueError):
            self.load("flip,2,5,240,3,245,150", lost=1)
        with self.assertRaises(ValueError):
            list(timeline.per_frame(self.load("flip,2,5,240,3,245,150"), 2, 2))


if __name__ == "__main__":
    unittest.main()
