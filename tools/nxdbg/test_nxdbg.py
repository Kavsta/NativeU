#!/usr/bin/env python3
"""Tests for nxdbg.py (nxnetdbg client): spec parsing, commands, display filter, fake-server end to end, reconnect."""
import io
import os
import socket
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nxdbg  # noqa: E402


class Args:
    def __init__(self, **kw):
        self.stats_ms, self.rest, self.log, self.w = 1000, [], False, False
        self.__dict__.update(kw)


class FakeServer(threading.Thread):
    """Accepts `conns` clients; for each, answers commands like the NRO and then sends `script` lines."""

    def __init__(self, script, conns=1, drop_first=False):
        super().__init__(daemon=True)
        self.ls = socket.socket()
        self.ls.bind(("127.0.0.1", 0))
        self.ls.listen(2)
        self.port = self.ls.getsockname()[1]
        self.script, self.conns, self.drop_first = script, conns, drop_first
        self.got = []

    def run(self):
        for n in range(self.conns):
            c, _ = self.ls.accept()
            f = c.makefile("rwb")
            if self.drop_first and n == 0:
                f.readline()
                f.close()
                c.close()
                continue
            while True:
                ln = f.readline().decode().strip()
                if not ln:
                    break
                self.got.append(ln)
                if ln == "HELLO":
                    f.write(b"HELLO nxab 1 port=1 win_ms=500 core3=0 live=x pre=dns_blocked=4\n")
                elif ln.startswith("PEEK"):
                    f.write(b"P 10000000 3f800000\n")
                elif ln.startswith("WATCH"):
                    f.write(b"OK WATCH 1 10000000 f32 10\n")
                elif ln.startswith("LOG") or ln.startswith("STATS"):
                    f.write(("OK " + ln + "\n").encode())
                f.flush()
                if ln == "LOG on" or ln.startswith("WATCH"):
                    for s in self.script:
                        f.write((s + "\n").encode())
                    f.flush()
                    break
            f.close()
            c.close()
        self.ls.close()


class T(unittest.TestCase):
    def test_watch_specs(self):
        self.assertEqual(nxdbg.watch_specs(["10001000", "f32", "30", "0x10002000", "u32"]),
                         [(0x10001000, "f32", 30), (0x10002000, "u32", 10)])
        for bad in (["10001000"], ["10001000", "s32"], ["10001000", "u8", "61"], ["zz", "u8"]):
            with self.assertRaises(ValueError):
                nxdbg.watch_specs(bad)

    def test_commands(self):
        self.assertEqual(nxdbg.commands("log", Args(stats_ms=500)), ["STATS 500", "LOG on"])
        self.assertEqual(nxdbg.commands("peek", Args(rest=["0x10000010", "8"])), ["PEEK 10000010 8"])
        self.assertEqual(nxdbg.commands("peek", Args(rest=["10000010"])), ["PEEK 10000010 16"])
        self.assertEqual(nxdbg.commands("watch", Args(rest=["10000010", "u16", "5"], log=True)),
                         ["WATCH 10000010 u16 5", "STATS 1000", "LOG on"])

    def test_show(self):
        a = Args()
        self.assertEqual(nxdbg.show("L nxm1: hi", "log", a), "nxm1: hi")
        self.assertIsNone(nxdbg.show("L nxm1: hi", "watch", a))
        self.assertIsNone(nxdbg.show("W seq=1", "log", a))
        self.assertEqual(nxdbg.show("W seq=1", "log", Args(w=True)), "W seq=1")
        self.assertEqual(nxdbg.show("S swaps=1", "log", a), "S swaps=1")

    def run_tool(self, srv, argv):
        srv.start()
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as d:
            rc = nxdbg.run(["127.0.0.1", *argv, "--port", str(srv.port), "--out", d], out=out, sleep=lambda s: None)
            files = os.listdir(d)
            saved = ""
            if files:
                with open(os.path.join(d, files[0])) as fh:
                    saved = fh.read()
        srv.join(5)
        return rc, out.getvalue(), saved

    def test_log_end_to_end(self):
        srv = FakeServer(["L nxm1: NativeU on Horizon", "S swaps=10 frames=10 wall_ms_f=33.4", "D dropped=2",
                          "W seq=1 arm=-"])
        rc, out, saved = self.run_tool(srv, ["log", "--once"])
        self.assertEqual(rc, 3)  # server closed, --once
        self.assertIn("nxm1: NativeU on Horizon", out)
        self.assertIn("S swaps=10", out)
        self.assertIn("D dropped=2", out)
        self.assertNotIn("W seq=1", out)
        self.assertIn("< W seq=1", saved)  # saved even when not shown
        self.assertIn("> LOG on", saved)
        self.assertEqual(srv.got[:3], ["HELLO", "STATS 1000", "LOG on"])

    def test_peek(self):
        srv = FakeServer([])
        rc, out, _ = self.run_tool(srv, ["peek", "10000000", "4"])
        self.assertEqual(rc, 0)
        self.assertIn("P 10000000 3f800000", out)
        self.assertIn("PEEK 10000000 4", srv.got)

    def test_watch(self):
        srv = FakeServer(["V 1 10000000 f32 1", "V 1 10000000 f32 1.5"])
        rc, out, _ = self.run_tool(srv, ["watch", "10000000", "f32", "10", "--once"])
        self.assertIn("V 1 10000000 f32 1.5", out)
        self.assertIn("WATCH 10000000 f32 10", srv.got)

    def test_reconnect(self):
        srv = FakeServer(["L after reconnect"], conns=2, drop_first=True)
        srv.start()
        out = io.StringIO()
        t = [0.0]

        def clock():
            t[0] += 0.01
            return t[0]

        with tempfile.TemporaryDirectory() as d:
            rc = nxdbg.run(["127.0.0.1", "log", "--port", str(srv.port), "--out", d, "--secs", "5"], out=out,
                           sleep=lambda s: None, clock=clock)
        srv.join(5)
        self.assertIn("reconnecting", out.getvalue())
        self.assertIn("after reconnect", out.getvalue())
        self.assertIn(rc, (0, 3))

    def test_bad_args(self):
        self.assertEqual(nxdbg.run(["1.2.3.4", "watch", "10000000", "s32"], out=io.StringIO()), 2)


if __name__ == "__main__":
    unittest.main()
