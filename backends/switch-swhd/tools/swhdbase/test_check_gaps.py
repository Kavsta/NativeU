# SPDX-License-Identifier: MPL-2.0 (MPL-2.0)
"""Synthetic tests for check_gaps.py (no game data): python3 -I tools/swhdbase/test_check_gaps.py"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_gaps as c  # noqa: E402

FAILS = 0


def expect(name, got, want):
    global FAILS
    ok = got == want
    FAILS += not ok
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f": got {got!r}, want {want!r}"))


ZERO = {k: 0.0 for k in ("gx2_skip_so", "gx2_skip_gs", "gx2_skip_shader", "gx2_skip_unsup", "gx2_skip_other",
                          "gx2_fmt_unsup", "gx2_pm4_unhandled", "so_cpu_refused", "so_cpu_vdiff", "gs_not_ready",
                          "unimpl_imports", "rect_refused", "so_cpu_reuse_vdiff")}


def window(frames=300, compiled=0, **rates):
    f = dict(ZERO, gx2_draws=500.0, gx2_stub_calls=55.0, dk_translations=0.0)
    f.update(rates)
    return [f"[yexp] backend frames={frames} draws_f=6.0 skip_shader_f=0.00 shaders_translated=0 "
            f"shaders_compiled={compiled}",
            "[yexp] work (per frame) " + " ".join(f"{k}={v:.2f}" for k, v in f.items())]


def mark(name, swap=100):
    return [f"[route] swap {swap}: mark {name} (vol/content/x)"]


def stage(n):
    return [f"[yexp] scene file vol/content/stage/map{n:03d}.gfa (swap 2052, 40.5 s after the first)"]


def run(lines, allowed=()):
    rep = c.scan("\n".join(lines))
    return c.summary(rep, set(allowed)), rep


CLEAN = (window() + mark("title") + ["[dk-want] vs 409711370b9e2cd3 loaded-pack", "[dk-want] ps c1feb8258a478220 loaded-pack",
         "[dk-want] asked 2: ready 2, pending 0, failed 0",
         "[dk] shaders: queue 0 (0 asked by draws, 0 done waiting for a frame), 0.0 compiles/s, 0 ms per compile, 0 failures "
         "(0 since start-up); 0 translations: cache hits 4 offline / 0 local / 0 this session; 0 draws skipped for a pending "
         "shader; shader code 1 KiB", "[yexp-pack] pack matches this NRO (stamp abc1234)",
         "[unimpl-table] 0 unimplemented imports hit (yexp_unimpl_counts; order of first hit)",
         "[dk] draws into 0x1234 skipped from frame 3: GamePad picture only",
         "[dk] ambient occlusion skipped: the occlusion pass's target cleared to \"none\" instead",
         "[dk] capture frame_9.png skipped: no TV picture presented yet",
         "[dk] capture x.png skipped: no CPU conversion for deko3d format R8; y"]
         + mark("level") + stage(8) + window(dk_translations=0.5))

# 1. a clean run passes; info counters are not gaps
(state, words), rep = run(CLEAN)
expect("clean PASS", (state, words), ("PASS", []))
expect("clean windows", rep.windows, 2)
expect("stub calls are info", rep.info.get("gx2_stub_calls", {}).get("boot"), 55.0)
expect("translations after the boot are info", rep.info.get("dk_translations"), {"level:map008": 0.5})
(state, _), rep = run(window(dk_translations=3.0))
expect("translations in the boot not even info", (state, "dk_translations" in rep.info), ("PASS", False))

# 2. every counter class fails on its own, totals = rate x frames, scene attributed
GAP_COUNTERS = ["gx2_skip_so", "gx2_skip_gs", "gx2_skip_shader", "gx2_skip_unsup", "gx2_skip_other", "gx2_fmt_unsup",
                "gx2_pm4_unhandled", "so_cpu_refused", "so_cpu_vdiff", "gs_not_ready", "unimpl_imports",
                "rect_refused", "so_cpu_reuse_vdiff"]
expect("counter classes", list(c.COUNTER_CLASSES), GAP_COUNTERS)
for k in GAP_COUNTERS:
    (state, words), rep = run(mark("level") + stage(15) + window(frames=200, **{k: 0.5}))
    expect(f"counter {k} FAIL", state, "FAIL")
    expect(f"counter {k} word", words, [f"{k}=100(level:map015)"])
    expect(f"counter {k} peak", rep.gaps[k]["level:map015"][1], 0.5)
(state, words), _ = run(window(frames=10, gx2_skip_unsup=0.01))
expect("small total printed with decimals", words, ["gx2_skip_unsup=0.10(boot)"])
(state, words), _ = run(window(frames=0, gx2_skip_gs=3.0))
expect("frames 0 counts one frame", words, ["gx2_skip_gs=3(boot)"])
(state, words), _ = run(window(frames=100, gx2_skip_gs=1.0) + window(frames=50, gx2_skip_gs=2.0))
expect("windows add up", words, ["gx2_skip_gs=200(boot)"])
_, rep = run(window(frames=100, gx2_skip_gs=2.0) + window(frames=50, gx2_skip_gs=1.0))
expect("peak per frame kept", rep.gaps["gx2_skip_gs"]["boot"][1], 2.0)
(state, words), _ = run(["[yexp] backend frames=100 draws_f=1"] + window(frames=0, gx2_skip_so=1.0)[1:]
                        + window(frames=0, gx2_skip_so=1.0)[1:])
expect("frames used once per window", words, ["gx2_skip_so=101(boot)"])

# 3. scenes
(state, words), rep = run(mark("map") + window(gx2_skip_unsup=1.0) + mark("level") + stage(15) + stage(16)
                          + window(gx2_skip_unsup=1.0) + mark("music") + window(gx2_skip_unsup=1.0))
expect("scenes", sorted(rep.gaps["gx2_skip_unsup"]), ["level:map016", "map", "music"])
expect("scene list in the word", words, ["gx2_skip_unsup=900(level:map016,map,music)"])

# 4. live compiles
(state, words), rep = run(window() + ["[dk-want] gs e81e36846cc136cc queued", "[dk-want] vs 673c84f733d25d77 compiled",
                                       "[dk-want] ps 0123456789abcdef loaded-local"])
expect("dk-want not loaded = live", words, ["live=2(boot)"])
expect("live details", sorted(rep.gaps["live"]["boot"][2]), ["gs e81e36846cc136cc queued", "vs 673c84f733d25d77 compiled"])
(state, words), _ = run(window(compiled=3))
expect("shaders_compiled = live", (state, words), ("FAIL", ["live=3(boot)"]))
(state, words), _ = run(window() + ["[dk] shaders: queue 0 (0 asked), 0.4 compiles/s, 485 ms per compile, 0 failures "
                                     "(0 since start-up); 4 translations: cache hits 83 offline / 0 local / 0 this session; "
                                     "57 draws skipped for a pending shader; shader code 92040 KiB"])
expect("pending skips = live", words, ["live=57(boot)"])
(state, words), _ = run(window() + ["[yexp-pack] !!! PACK MISMATCH !!! made for NRO build 'aaa', this NRO is 'bbb'",
                                     "[yexp-pack] !!! PACK MISMATCH !!! 1 problem(s): shaders not in a matching pack compile live"])
expect("pack mismatch once", words, ["pack=1(boot)"])

# 5. one-off line classes
ONE = [
    ("[dk] vertex shader at 10000000 (64 bytes, program 0011223344556677): Latte GLSL translation failed; its draws are "
     "skipped", "failed"),
    ("[dk] draws with the failed pixel shader 0011223344556677 skipped", "failed"),
    ("[dk] geometry shader 1 (GLSL 2): uam: x; its draws are skipped", "failed"),
    ("[dk] draws with the unsupported primitive type 17 skipped", "prim"),
    ("[dk] null texture: image descriptor 5 (transparent black, 1x1)", "standin"),
    ("[dk] copy_image a slice 1 level 0 -> b skipped: the copy engine reads slice > 0 only from a layered", "standin"),
    ("[dk] blit a (1x1) -> b (2x2) skipped: formats 0x1 -> 0x2 have no 2D-engine path", "standin"),
    ("[dk] color clear of x skipped: its format cannot render", "standin"),
    ("[dk] GX2CopySurface with format conversion is not supported (0x1 -> 0x2)", "standin"),
    ("[dk] unsupported CPU GX2CopySurface format layout (0x1 -> 0x2)", "standin"),
    ("[dk] unsupported GX2 surface format 0x35: its surfaces are not drawn", "standin"),
    ("[dk] draw skipped: vector too long", "standin"),
    ("[dk] surface copy skipped: bad", "standin"),
    ("[dk] wait skipped: bad", "standin"),
    ("[dk] deko3d error in dkQueueSubmit: result 4: bad (frame 9)", "fatal"),
    ("fatal: unimplemented instruction 7C0004AC at 02001234 (lr=02000000)", "fatal"),
    ("[gx2] display list at 10000000 (4096 bytes) is full; its further commands are dropped", "dropped"),
    ("[gx2] display list overflow at 10000000 (4096 bytes): 64 bytes of commands dropped", "dropped"),
    ("[gx2] corrupt display list command C0001234", "dropped"),
    ("[yexp-gx2] GX2CopyDisplayList 10000000: corrupt command C0001234 at word 3", "dropped"),
    ("[yexp-gx2] GX2PatchDisplayList: unknown patch type 7", "dropped"),
    ("[dk] vertex buffer 17 is past deko3d's 16: not fetched", "standin"),
    ("[dk] vertex format 99 not fetched", "standin"),
    ("[dk] vertex attribute offset 20000 past deko3d's 14 bits: not fetched", "standin"),
    ("[dk] rescale of x: format 0x35 has no 2D-engine path, contents not kept", "standin"),
    ("[dk] mip chain of x not used: the draw renders into its level 2 (y)", "standin"),
    ("[dk] x 256x256 is not written back to guest memory for the CPU (its format or shape)", "standin"),
    ("[dk-want] ps 0011223344556677 failed", "failed"),
    ("[unimpl-table] 1 unimplemented imports hit (yexp_unimpl_counts; order of first hit)", "unimpl"),
]
for line, cls in ONE:
    (state, words), _ = run(window() + [line])
    expect(f"line -> {cls}: {line[:40]}", (state, words), ("FAIL", [f"{cls}=1(boot)"]))
(state, words), rep = run(window() + ["[dk] draws with the unsupported primitive type 17 skipped"] * 2)
expect("line repeats add", words, ["prim=2(boot)"])
expect("prim detail", rep.gaps["prim"]["boot"][2], {"17"})
(state, words), _ = run(window() + ["[dk] surfaces self-check: image layouts of every supported GX2 format (a deko3d error "
                                     "right after this line: gfx/deko/formats.cpp gives a format a flag deko3d does not allow)"])
expect("the surfaces self-check line is not fatal", (state, words), ("PASS", []))
# scoped waivers
pl = window() + ["[dk] draws with the unsupported primitive type 17 skipped", "[dk] draws with the unsupported primitive type 10 skipped"]
expect("detail waiver keeps other details", run(pl, {"prim:17"})[0][0], "FAIL")
expect("detail waiver alone", run(window() + pl[2:3], {"prim:17"})[0], ("PASS", ["~prim=1(boot)"]))
expect("detail waiver on a detail-less row does nothing", run(window(gx2_skip_unsup=1.0), {"gx2_skip_unsup:x"})[0][0], "FAIL")
sl = mark("title") + window(gx2_skip_unsup=1.0) + mark("level") + window(gx2_skip_unsup=1.0)
expect("scene waiver keeps other scenes", run(sl, {"gx2_skip_unsup@title"})[0][0], "FAIL")
expect("scene waiver covers all", run(sl, {"gx2_skip_unsup@title", "gx2_skip_unsup@lev"})[0][0], "PASS")
expect("waiver of another class", run(sl, {"prim"})[0][0], "FAIL")
expect("scene waiver is a prefix", run(sl, {"gx2_skip_unsup@title", "gx2_skip_unsup@evel"})[0][0], "FAIL")
expect("detail waiver of another class", run(window() + ["[dk-want] vs 0011223344556677 queued"], {"pack:vs 0"})[0][0],
       "FAIL")
expect("scene waiver is per class", run(sl, {"prim@title", "prim@level"})[0][0], "FAIL")
(state, words), _ = run(window() + ["[dk] draws with the failed geometry shader 1 (GLSL 2): uam: y; its draws are skipped"])
expect("a line counts under its first class only", words, ["failed=1(boot)"])
(state, words), _ = run(window() + ["[unimpl-table] 2 unimplemented imports hit (yexp_unimpl_counts; order of first hit)"])
expect("unimpl count", words, ["unimpl=2(boot)"])

# 6. allow / NODATA / gaps_line
lines = mark("level") + window(gx2_skip_unsup=4.0) + ["[dk] draws with the unsupported primitive type 17 skipped"]
(state, words), _ = run(lines, allowed={"gx2_skip_unsup", "prim"})
expect("waived classes pass", (state, words), ("PASS", ["~gx2_skip_unsup=1200(level)", "~prim=1(level)"]))
(state, words), _ = run(lines, allowed={"prim"})
expect("one waived, one not", state, "FAIL")
expect("gaps_line FAIL", c.gaps_line("\n".join(lines), ["prim"]), "GAPS FAIL 1: gx2_skip_unsup=1200(level) ~prim=1(level)")
expect("gaps_line PASS", c.gaps_line("\n".join(CLEAN)), "GAPS PASS")
expect("gaps_line waived PASS", c.gaps_line("\n".join(lines), ["prim", "gx2_skip_unsup"]),
       "GAPS PASS ~gx2_skip_unsup=1200(level) ~prim=1(level)")
expect("a gap without windows FAILs", c.gaps_line("[dk] draws with the unsupported primitive type 17 skipped"),
       "GAPS FAIL 1: prim=1(boot)")
expect("a waived gap without windows is NODATA",
       c.gaps_line("[dk] draws with the unsupported primitive type 17 skipped", ["prim"]), "GAPS NODATA ~prim=1(boot)")
expect("NODATA without windows", run(["[dk-want] vs 0011223344556677 loaded-pack"])[0][0], "NODATA")

# gx2vis: raw gap counts, stub table, partial windows
def swaps(n):
    return [f"[yexp] frame swaps=1..{n + 1} n={n} wall_ms=1.0"]


def raw(**k):
    return ["[yexp] gaps (window) " + " ".join(f"{a}={b}" for a, b in k.items())]


def stubs(**k):
    names = dict(compute="GX2SetComputeShader", tess="GX2SetTessellation*", ring="GX2SetGeometryShader*RingBuffer",
                 aa="GX2SetAAMode", msaa="GX2SetAAMode(MSAA)", debug="GX2SetDebugMode")
    return [f"[gx2-stub-table] {len(k)} GX2 stubs called (answered without their work)"] + [
        f"[gx2-stub-table] {names[a]:<40} {b:>12}" for a, b in k.items()]


(state, words), rep = run(mark("level") + swaps(300) + raw(gx2_skip_other=1) + window(frames=250))
expect("raw count a rate hides", (state, words), ("FAIL", ["gx2_skip_other=1(level)"]))
expect("raw peak uses the swaps", rep.gaps["gx2_skip_other"]["level"][1], 1 / 300)
(state, words), rep = run(swaps(100) + raw(gx2_skip_other=3) + window(frames=300, gx2_skip_other=0.03, gx2_skip_gs=0.5))
expect("raw wins over the rate, others by n", words, ["gx2_skip_gs=50(boot)", "gx2_skip_other=3(boot)"])
(state, words), rep = run(swaps(4) + window(gx2_skip_gs=0.5) + window(frames=300, gx2_skip_gs=0.5))
expect("swaps count one window only", words, ["gx2_skip_gs=152(boot)"])
(state, words), rep = run(raw(gx2_skip_so=2) + window() + window())
expect("raw counted once", words, ["gx2_skip_so=2(boot)"])
(state, words), rep = run(window() + mark("level") + raw(so_cpu_vdiff=4))
expect("raw with its work line cut off", (state, words), ("FAIL", ["so_cpu_vdiff=4(level)"]))
(state, words), rep = run(window() + raw(gx2_draws=4, gx2_skip_benign=4))
expect("raw keeps gap counters only", (state, words), ("PASS", []))
_, rep = run(raw(gx2_skip_benign=4) + window(gx2_skip_benign=2.0))
expect("a raw line does not hide an info counter", rep.info.get("gx2_skip_benign"), {"boot": 2.0})
(state, words), rep = run(window(gx2_pm4_empty=0.76, gx2_skip_benign=2.0))
expect("empty packets and benign skips are info", (state, rep.info["gx2_pm4_empty"], rep.info["gx2_skip_benign"]),
       ("PASS", {"boot": 0.76}, {"boot": 2.0}))
(state, words), rep = run(window() + mark("level") + stubs(compute=7, debug=2))
expect("compute stub fails", (state, words), ("FAIL", ["stub=7(level)"]))
expect("compute stub detail", rep.gaps["stub"]["level"][2], {"GX2SetComputeShader"})
expect("other stubs are info", rep.info.get("stub:GX2SetDebugMode"), {"level": 2})
(state, words), _ = run(window() + stubs(msaa=2))
expect("MSAA stub fails", (state, words), ("FAIL", ["stub=2(boot)"]))
(state, words), rep = run(window() + stubs(aa=5, tess=9, ring=2))
expect("1X, tessellation and ring buffers are info", (state, words, sorted(rep.info.get(k, {}).get("boot") for k in (
    "stub:GX2SetAAMode", "stub:GX2SetTessellation*", "stub:GX2SetGeometryShader*RingBuffer"))), ("PASS", [], [2, 5, 9]))
t = c.table(run(window(gx2_stub_calls=55.0) + stubs(debug=7))[1])
expect("table: a stub row says calls", sorted(ln.split()[-1] for ln in t if "stub" in ln), ["calls=7", "max_f=55.00"])
expect("a zero stub row is nothing", run(window() + stubs(compute=0))[0], ("PASS", []))
expect("stub waiver", run(window() + stubs(compute=1), ["stub:ComputeShader"])[0][0], "PASS")
def final(n, **k):
    return [f"[yexp] gaps (final) swaps={n}" + "".join(f" {a}={b}" for a, b in k.items())]


(state, words), rep = run(window() + mark("level") + final(40, gx2_skip_shader=2, gx2_skip_benign=3))
expect("final line's gaps", (state, words), ("FAIL", ["gx2_skip_shader=2(level)"]))
expect("final line keeps gap counters only", set(rep.gaps), {"gx2_skip_shader"})
expect("final line's rate", rep.gaps["gx2_skip_shader"]["level"][1], 0.05)
(state, _), rep = run(final(12))
expect("a clean final line alone is data", (state, rep.windows), ("PASS", 1))
expect("final line with no swap", run(final(0, gx2_skip_so=1))[1].gaps["gx2_skip_so"]["boot"][1], 1.0)
expect("stub table seen", (run(window() + stubs())[1].stub_table, run(window())[1].stub_table), (True, False))



# 7. CLI
d = tempfile.mkdtemp()
try:
    good, bad, empty, allow = (os.path.join(d, n) for n in ("good.log", "bad.log", "empty.log", "allow.txt"))
    open(good, "w").write("\n".join(CLEAN) + "\n")
    open(bad, "w").write("\n".join(lines) + "\n")
    open(empty, "w").write("[yexp] nothing\n")
    open(allow, "w").write("# waived until job 118\ngx2_skip_unsup   rects\n\nprim # same\n")
    tool = os.path.join(HERE, "check_gaps.py")

    def cli(*args):
        r = subprocess.run([sys.executable, "-I", tool, *args], capture_output=True, text=True)
        return r.returncode, r.stdout

    rc, out = cli(good)
    expect("cli PASS rc", rc, 0)
    expect("cli PASS line", out.strip(), f"GAPS PASS {good} [stubs not checked: no [gx2-stub-table]]")
    rc, out = cli(bad)
    expect("cli FAIL rc", rc, 1)
    expect("cli FAIL line", out.strip(), f"GAPS FAIL {bad}: gx2_skip_unsup=1200(level) prim=1(level) [stubs not checked: no [gx2-stub-table]]")
    tabled = os.path.join(d, "tabled.log")
    with open(tabled, "w") as f:
        f.write("\n".join(window() + ["[gx2-stub-table] 0 GX2 stubs called (answered without their work)"]))
    expect("cli with a stub table", cli(tabled)[1].strip(), f"GAPS PASS {tabled}")
    rc, _ = cli(empty)
    expect("cli NODATA rc", rc, 2)
    rc, _ = cli(good, empty, bad)
    expect("cli FAIL beats NODATA", rc, 1)
    rc, _ = cli(bad, good)
    expect("cli FAIL kept after a PASS", rc, 1)
    rc, _ = cli(good, empty)
    expect("cli NODATA beats PASS", rc, 2)
    rc, out = cli("--allow-file", allow, bad)
    expect("cli allow-file", (rc, out.split(":")[0]), (0, f"GAPS PASS {bad}"))
    rc, _ = cli("--allow", "gx2_skip_unsup,prim", bad)
    expect("cli allow list", rc, 0)
    rc, _ = cli("--allow", "gx2_skip_unsup", "--allow", "prim", bad)
    expect("cli allow repeated", rc, 0)
    rc, _ = cli("--allow", "nonsense", bad)
    expect("cli unknown class refused", rc, 3)
    rc, _ = cli("--allow", "nonsense:17", bad)
    expect("cli unknown scoped class refused", rc, 3)
    rc, _ = cli("--allow", "gx2_skip_unsup@level,prim:17", bad)
    expect("cli scoped waivers", rc, 0)
    rc, out = cli("--table", bad)
    expect("cli table rows", [ln.split()[0] for ln in out.splitlines()[1:]], ["gx2_skip_unsup", "prim", "(info)"])
finally:
    for n in os.listdir(d):
        os.remove(os.path.join(d, n))
    os.rmdir(d)

print("%d failed" % FAILS)
sys.exit(1 if FAILS else 0)
