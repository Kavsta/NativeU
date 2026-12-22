#!/usr/bin/env python3
"""drive.py WORLD...: BFS over world-map tap words; every candidate is a full harvest run; killed early when it loads an
already-harvested map. State file cov.json {map: {...}}. Results appended to results3.txt."""
import json, os, subprocess, sys, time, re, signal, uuid
H = os.path.expanduser("~/fast/yoshi"); W16 = H + "/wp16"; W10 = H + "/wp10"
GATE = {1: ("seed1", "UP:40,RIGHT:15,DOWN:10"), 2: ("seed_w2", "UP:25"), 3: ("seed_w3", "UP:25"),
        4: ("seed_w4", "UP:25"), 5: ("seed_w5", "UP:25"), 6: ("seed_s6", "UP:40,RIGHT:15")}
COV = W16 + "/cov.json"
cov = json.load(open(COV)) if os.path.exists(COV) else {}
def save(): json.dump(cov, open(COV, "w"), indent=1)
def maps(path):
    try:
        with open(path, errors="replace") as log:
            for line in log:
                match = re.search(r"mapdata/map(\d+)\.gfa", line)
                if match:
                    return [match[1]]
    except FileNotFoundError:
        pass
    return []

def stop_run(proc):
    # The wrapper and its own child game belong to a private session.
    if proc.poll() is None:
        try:
            os.killpg(proc.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass

def run(world, word, tag, end=11500, cap=300):
    while True:  # b1 GUI busy (another lane's game, yrun10 gave up after 20 min): not a route failure, wait and retry
        r = run1(world, word, tag, end, cap)
        if r != "busy": return r
        time.sleep(120)
def run1(world, word, tag, end=11500, cap=300):
    seed, gate = GATE[world]
    tag += "_" + uuid.uuid4().hex[:12]
    spec = ",".join([gate] + [w + ":25" for w in word])
    subprocess.run(["python3", W16 + "/gen.py", W16 + "/pad_%s.txt" % tag, spec, str(end)])
    O = H + "/runs/" + tag
    if os.path.lexists(O): raise FileExistsError(O)
    env = dict(os.environ, SEED_SAVE=W10 + "/" + seed, PAD=W16 + "/pad_%s.txt" % tag, EXIT_SWAP=str(end), GAP="8", CARRY="1", YAPP=os.path.expanduser("~/fast/yoshi/wp12/Yoshi5.app"))
    p = subprocess.Popen([W10 + "/yrun10.sh", tag, str(cap), "NWIIU_FS_TRACE=1", "NWIIU_FRAME_DUMP_FROM=99999999"], cwd=W10, env=env, start_new_session=True,
                         stdout=open(W16 + "/%s.out" % tag, "w"), stderr=subprocess.STDOUT)
    log = O + "/home/latest.log"; m = None; killed = False; t0 = time.time()
    while p.poll() is None:
        time.sleep(3)
        if m is None and os.path.exists(log):
            mm = maps(log)
            if mm:
                m = mm[0]
                if cov.get(m, {}).get("harvested"):
                    stop_run(p)
                    killed = True
        if m is None and time.time() - t0 > 170:
            stop_run(p)
        if time.time() - t0 > cap + 60:
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            killed = True
            break
    p.wait()
    out = open(W16 + "/%s.out" % tag).read()
    if "busy 20 min" in out: return "busy"
    gain = re.findall(r"list (\d+) -> (\d+) records", out)
    if m is None:
        mm = maps(O + "/latest.log")
        m = mm[0] if mm else None
    status = "repeat-killed" if killed else ("harvested" if m else "no-map")
    if m and not killed and p.returncode == 0:
        c = cov.setdefault(m, {}); c["harvested"] = True; c["world"] = world; c["word"] = word; c["gain"] = gain[-1] if gain else None
    save()
    open(W16 + "/results3.txt", "a").write("%s w%d word=%s map=%s %s gain=%s %s\n" % (time.strftime("%H:%M"), world, "".join(x[0] for x in word) or "-", m, status, gain[-1] if gain else None, tag))
    return m, killed
for world in map(int, sys.argv[1:]):
    seen = {}  # map -> word that reaches it
    queue = [[]]; tried = 0
    while queue and tried < 40:
        word = queue.pop(0)
        tag = "w16_d%d_%s" % (world, "".join(x[0] for x in word) or "0")
        m, killed = run(world, word, tag)
        if m is None and word:  # route failure (menu stall): one retry, logged as route-fail in results3
            m, killed = run(world, word, tag + "r")
        tried += 1
        if m is None and word: continue
        if m in seen: continue
        seen[m] = word
        if len(word) < 3:
            OPP = {"UP": "DOWN", "DOWN": "UP", "LEFT": "RIGHT", "RIGHT": "LEFT"}
            for d in ("UP", "RIGHT", "DOWN", "LEFT"):
                if word and OPP[word[-1]] == d: continue
                queue.append(word + [d])
