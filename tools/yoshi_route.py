#!/usr/bin/env python3
"""yoshi_route.py: generic per-course pad route for the Yoshi shader harvest (wp10).

Pairs with `yoshi_save.py edit ... --at W<w>-<c>`: the file resumes on the world map with the cursor on that
course node, so the route is: A-spam through boot to the map, A (course card), A (Solo Start), then walk
right, jumping, for the rest of the run.

  yoshi_route.py OUT [--map-swap 3260] [--card-swap 3450] [--walk-from 3700] [--end 9000]
Lines are NWIIU_PAD_SCRIPT format `<swap> <buttons> <frames>`.
"""
import argparse


def route(map_swap=3260, card_swap=3450, walk_from=3700, end=9000, boot_step=60, jump_every=50, hold=100, steps=None):
    out = []
    t = 200
    while t <= map_swap:
        out.append("%d A 4" % t)
        t += boot_step
    if steps:  # map walk to the node + card/Solo Start presses, lines `<swap> <buttons> <frames>`
        out.extend(l.strip() for l in steps if l.strip())
    else:
        for t in (card_swap, card_swap + 120, card_swap + 240):
            out.append("%d A 4" % t)
    t = walk_from
    while t < end:
        out.append("%d RIGHT %d" % (t, hold))
        t += hold
    t = walk_from
    while t < end:
        out.append("%d A 8" % t)
        t += jump_every
    return sorted(out, key=lambda l: int(l.split()[0]))


def map_steps(gate, hops, t0=3300, hop_gap=100, tap=25):
    """gate: [(dir, frames)] free walk from the world gate to the first node; hops: [dir] one tap per node hop
    (a tap walks Yoshi to the neighbouring node and stops there). Then the card presses (A, A, Solo Start)."""
    out, t = [], t0
    for d, n in gate:
        out.append("%d %s %d" % (t, d, n))
        t += 100
    t += 100
    for d in hops:
        out.append("%d %s %d" % (t, d, tap))
        t += hop_gap
    t += 50
    for i in range(3):
        out.append("%d A 4" % (t + 120 * i))
    t += 360
    out.append("%d RIGHT 20" % t)
    for i in range(1, 4):
        out.append("%d A 4" % (t + 120 * i))
    t += 480
    out.append("%d UP 20" % t)
    for i in range(1, 4):
        out.append("%d A 4" % (t + 120 * i))
    return out, t + 360 + 200


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--map-swap", type=int, default=3260)
    ap.add_argument("--card-swap", type=int, default=3450)
    ap.add_argument("--walk-from", type=int, default=3700)
    ap.add_argument("--end", type=int, default=9000)
    ap.add_argument("--gate", help="gate walk, e.g. UP:40,RIGHT:15,DOWN:10 (World 1 -> 1-1)")
    ap.add_argument("--hops", help="node hops after the gate walk, e.g. LEFT,UP (1-1 -> 1-2 -> 1-4)")
    ap.add_argument("--steps", help="file with the map-walk + enter lines (replaces the plain A presses)")
    a = ap.parse_args()
    steps = open(a.steps).read().splitlines() if a.steps else None
    if a.gate is not None:
        gate = [(x.split(":")[0], int(x.split(":")[1])) for x in a.gate.split(",") if x]
        steps, a.walk_from = map_steps(gate, [h for h in (a.hops or "").split(",") if h])
    with open(a.out, "w") as f:
        f.write("\n".join(route(a.map_swap, a.card_swap, a.walk_from, a.end, steps=steps)) + "\n")


if __name__ == "__main__":
    main()
