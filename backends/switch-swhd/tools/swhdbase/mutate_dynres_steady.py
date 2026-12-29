#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/steady) licence TBD by USER. Mutation check of the YEXP_DYNRES_STEADY tests: each mutation breaks one rule
# of runtime/src/gfx/deko/dynres_steady.h in a temporary copy (the source tree is never touched);
# tools/swhdbase/test_dynres_steady.cpp must fail for every one. Usage: tools/swhdbase/mutate_dynres_steady.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/gfx/deko/dynres_steady.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_dynres_steady.cpp")
MUTATIONS = [
    ("interval ignored", "const double budget = c_.frameMs * double(n);", "const double budget = c_.frameMs;"),
    ("interval not clamped", "std::clamp<uint32_t>(interval, 1, 4);", "std::max<uint32_t>(interval, 1);"),
    ("nan accepted", "if (!(busyMs > 0.0) || !std::isfinite(busyMs)) {", "if (!(busyMs > 0.0)) {"),
    ("zero accepted", "if (!(busyMs > 0.0) || !std::isfinite(busyMs)) {", "if (!std::isfinite(busyMs)) {"),
    ("no restart on interval", "|| n != interval_ ||", "||"),
    ("no restart on outside scale", "|| std::fabs(current - last_) > 1e-4f", ""),
    ("restart without settle", "            settle_ = c_.settle;\n            sinceUp_", "            settle_ = 0;\n            sinceUp_"),
    ("no spike clamp", "std::min(busyMs, avg_ * c_.spikeClamp)", "busyMs"),
    ("no smoothing", "avg_ += c_.alpha * (std::min(busyMs, avg_ * c_.spikeClamp) - avg_);", "avg_ = busyMs;"),
    ("no settle", "        if (settle_ > 0) {", "        if (false) {"),
    ("down on avg only", "over_ = busyMs > downLine && avg_ > downLine", "over_ = avg_ > downLine"),
    ("down on raw only", "over_ = busyMs > downLine && avg_ > downLine", "over_ = busyMs > downLine"),
    ("down after 1", "if (over_ >= c_.downNeed) {", "if (over_ >= 1) {"),
    ("no floor stop", "            if (current <= c_.lo + 1e-4f) {\n                d.why = Why::AtFloor;", "            if (false) {\n                d.why = Why::AtFloor;"),
    ("no max down", "s = std::max(s, current - c_.maxDown);", ""),
    ("no min down", "s = std::min(s, current - c_.grid);", ""),
    ("no grid down", "s = std::floor(s / c_.grid + 1e-3f) * c_.grid;", ""),
    ("below lo", "            s = std::max(s, c_.lo);\n            if (sinceUp_", "            if (sinceUp_"),
    ("land ignores pixel share", "const double f = (want - (1.0 - c_.pixelShare)) / c_.pixelShare;", "const double f = want;"),
    # (dropping the min(s, upFrom_) of a flip is an equivalent mutant while upStep == grid: a step down is always at
    # least one grid step, so the model's s is never above upFrom_. Kept in the source for other configs; not listed)
    ("flip no hold doubling", "upHold_ = std::min(upHold_ * 2, c_.upHoldMax);", ""),
    ("flip no ceiling", "                ceiling_ = current;\n", ""),
    ("ceiling ignored", "&& sinceDown_ >= upHold_ && !capped) {", "&& sinceDown_ >= upHold_) {"),
    ("hold ignored", "&& sinceDown_ >= upHold_ && !capped) {", "&& !capped) {"),
    ("no calm reset", "if (sinceDown_ >= c_.calmReset) upHold_ = c_.upHoldMin;", ""),
    ("up without room check", "room_ = predicted < budget * c_.upFrac && busyMs <= downLine ? room_ + 1 : 0;", "room_ = room_ + 1;"),
    ("up on current not predicted", "const double predicted = predict(avg_, current, next, c_.pixelShare);", "const double predicted = avg_;"),
    ("up needs 1", "if (room_ >= c_.upNeed &&", "if (room_ >= 1 &&"),
    ("up above hi", "const float next = std::min(c_.hi, on_grid(current + c_.upStep, c_.grid));", "const float next = on_grid(current + c_.upStep, c_.grid);"),
    ("up 2 steps", "on_grid(current + c_.upStep, c_.grid)", "on_grid(current + 2 * c_.upStep, c_.grid)"),
    ("no top stop", "        if (current >= c_.hi - 1e-4f) {\n            room_ = 0;", "        if (false) {\n            room_ = 0;"),
    ("avg not carried", "        avg_ = predict(avg_, last_, s, c_.pixelShare);\n", ""),
    ("change no settle", "        settle_ = c_.settle;\n        over_ = room_ = 0;\n        since = 0;", "        over_ = room_ = 0;\n        since = 0;"),
    ("predict linear", "pixelShare * r * r", "pixelShare * r"),
    ("set_range lo unclamped", "c_.lo = std::min(lo, hi);", "c_.lo = lo;"),
    ("word any 1x", "return e && e[0] == '1' && e[1] == 0;", "return e && e[0] == '1';"),
    ("period low clamp", "constexpr uint32_t kSampleDefault = 11, kSampleMin = 5,", "constexpr uint32_t kSampleDefault = 11, kSampleMin = 2,"),
    ("period even default", "constexpr uint32_t kSampleDefault = 11,", "constexpr uint32_t kSampleDefault = 10,"),
    ("period trailing junk", "if (end == e || *end) return kSampleDefault;", "if (end == e) return kSampleDefault;"),
    ("measured scale ignored", "            busyMs = predict(busyMs, measuredAt, current, c_.pixelShare);\n", ""),
    ("flip ignores model", "s = std::max(std::min(s, upFrom_), c_.lo);", "s = std::max(upFrom_, c_.lo);"),
    ("reset no-op", "void reset() { started_ = false; }", "void reset() {}"),
    ("frame ms clamp", "return std::clamp(v, 0.5, 40.0);", "return v;"),
    ("frame ms nan", "if (end == e || *end || !std::isfinite(v)) return def;", "if (end == e || *end) return def;"),
]

def run(header):
    d = tempfile.mkdtemp(prefix="dynres_mut_")
    try:
        with open(os.path.join(d, "dynres_steady.h"), "w") as f: f.write(header)
        exe = os.path.join(d, "t")
        c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-ffp-contract=off", "-w", "-I", d,
                            TEST, "-o", exe], capture_output=True, text=True)
        if c.returncode: return "build failed"
        r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
        return "pass" if r.returncode == 0 else "fail"
    finally:
        shutil.rmtree(d)

base = open(SRC).read()
if run(base) != "pass": sys.exit("the unmutated source does not pass its tests")
survived = 0
for name, old, new in MUTATIONS:
    if base.count(old) != 1:
        print(f"STALE   {name}: pattern found {base.count(old)} times"); survived += 1; continue
    res = run(base.replace(old, new))
    ok = res == "fail"
    survived += not ok
    print(f"{'killed ' if ok else 'SURVIVED'} {name} ({res})")
print(f"{len(MUTATIONS) - survived} of {len(MUTATIONS)} mutations killed")
sys.exit(1 if survived else 0)
