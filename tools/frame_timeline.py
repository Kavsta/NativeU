"""Summarise an isolated NWIIU_FRAME_TIMELINE capture without synchronising the GPU."""
import argparse
import collections
import csv
import math
import statistics


def union(intervals):
    total = end = 0
    for start, stop in sorted(intervals):
        total += max(0, stop - max(start, end))
        end = max(end, stop)
    return total


def load(source):
    rows = collections.defaultdict(lambda: collections.defaultdict(list))
    recorded = 0
    reader = csv.reader(source)
    if next(reader, []) != "kind,frame,ticket,ns,x,y,z".split(","):
        raise ValueError("unexpected timeline header")
    for kind, *fields in reader:
        frame, ticket, ns, x, y, z = map(int, fields)
        if kind == "end":
            if recorded != x or y or next(reader, None) is not None:
                raise ValueError(f"incomplete capture ({recorded} records, {x} written, {y} dropped)")
            return rows
        rows[frame][kind].append((ns, ticket, x, y, z))
        recorded += 1
    raise ValueError("missing footer")


def single(rows, kind):
    if len(rows[kind]) != 1:
        raise ValueError(f"expected one {kind} event")
    return rows[kind][0]


def per_frame(rows, first, last, single_host=False):
    """Swaps are one-based. CPU times are comparable only on the same host thread."""
    if first <= 1 or first > last:
        raise ValueError("include a preceding flip and select a nonempty window")
    for frame in range(first, last + 1):
        prev, cur = rows[frame - 1], rows[frame]
        stamp, _, flip, _, cpu = single(cur, "flip")
        before, _, previous, target, old_cpu = single(prev, "flip")
        if stamp <= before or flip < previous:
            raise ValueError(f"nonmonotonic frame {frame}")
        out = dict(frame=frame, periods=flip - previous, wall_ms=(stamp - before) / 1e6,
                   waits=len(cur["wait"]), retries=len(cur["retry"]))
        if single_host and cpu >= old_cpu > 0:
            out["guest_cpu_ms"] = (cpu - old_cpu) / 1e6
        if cur["issue"] and cur["retired"]:
            issue, retirement = cur["issue"][-1], cur["retired"][-1]
            if issue[1] == retirement[1] and issue[0] <= retirement[0]:
                out["last_fence_ms"] = (retirement[0] - issue[0]) / 1e6
        if cur["wait"]:
            out["first_wait_after_deadline_ms"] = (cur["wait"][0][3] - target) / 1e6
        # Several waits can occur during one swap. Join owner and absolute deadline.
        pending = collections.Counter((w[2], w[4]) for kind in ("wait", "retry") for w in cur[kind])
        delays = []
        for dispatch, _, owner, deadline, _ in cur["dispatch"]:
            if pending[owner, deadline]:
                pending[owner, deadline] -= 1
                delays.append(dispatch - deadline)
        out["missing_dispatch"] = sum(pending.values())
        if delays:
            out["max_dispatch_delay_ms"] = max(delays) / 1e6
        pub = {t: ns for ns, t, *_ in cur["produce"]}
        queued = [ns - pub[t] for ns, t, *_ in cur["consume"] if t in pub and ns >= pub[t]]
        if queued:
            out["sample_queue_ms"] = statistics.median(queued) / 1e6
        gpu = {(t, i): (s, e) for _, t, i, s, e in cur["gpu"] if e > s > 0}
        commands = cur["commit"]
        valid = [(t, i) for _, t, i, _, _ in commands if (t, i) in gpu]
        out["commits"] = len(commands)
        out["missing_gpu"] = len(commands) - len(valid)
        if valid and not out["missing_gpu"] and len(set(valid)) == len(valid) == len(cur["gpu"]):
            out["gpu_busy_ms"] = union(gpu.values()) / 1e6
            lags = [gpu[t, i][0] - raw for _, t, i, raw, _ in commands]
            out["gpu_start_lag_ms"] = statistics.median(lags) / 1e6
        out["drawables"] = len(cur["drawable"])
        # Do not bridge dropped presentations or interleave two different drawables.
        if all(len(group[k]) == 1 for group in (prev, cur) for k in ("display", "drawable")):
            if all(group["display"][0][1:3] == group["drawable"][0][1:3] for group in (prev, cur)):
                t0, t1 = prev["display"][0][3], cur["display"][0][3]
                if t1 > t0 > 0:
                    out["present_ms"] = (t1 - t0) / 1e6
        yield out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=argparse.FileType("r"))
    parser.add_argument("first", type=int)
    parser.add_argument("last", type=int)
    parser.add_argument("--single-host", action="store_true", help="only with NWIIU_HOST_THREADS=0")
    args = parser.parse_args()
    rows = load(args.capture)
    frames = list(per_frame(rows, args.first, args.last, args.single_host))
    print(f"{len(frames)} frames, {len(rows[0]['commit'])} unassigned commits in capture")
    print("metric samples mean p50 p95 p99")
    for key in sorted(set().union(*frames) - {"frame"}):
        vals = sorted(f[key] for f in frames if key in f)
        print(key, len(vals), *(f"{n:.4f}" for n in
              (statistics.mean(vals), statistics.median(vals),
               vals[math.ceil(.95 * len(vals)) - 1], vals[math.ceil(.99 * len(vals)) - 1])))


if __name__ == "__main__":
    main()
