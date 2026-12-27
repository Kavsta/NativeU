#!/usr/bin/env python3
"""yoshi_route.py: generic per-course pad route for the Yoshi shader harvest (wp10).

Pairs with `yoshi_save.py edit ... --at W<w>-<c>`: the file resumes on the world map with the cursor on that
course node, so the route is: A-spam through boot to the map, A (course card), A (Solo Start), then walk
right, jumping, for the rest of the run.

  yoshi_route.py OUT [--map-swap 3260] [--card-swap 3450] [--walk-from 3700] [--end 9000]
Lines are NWIIU_PAD_SCRIPT format `<swap> <buttons> <frames>`.
"""
import argparse


def route(map_swap=3260, card_swap=3450, walk_from=3700, end=9000, boot_step=60, jump_every=50, hold=100, steps=None,
          style="plain", door_every=0):
    out = []
    wander = style == "wander"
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
    if wander:
        return sorted(out + wander_lines(walk_from, end), key=lambda l: int(l.split()[0]))
    while t < end:
        out.append("%d RIGHT %d" % (t, hold))
        t += hold
    t = walk_from
    if style == "rightrun" and door_every:
        # nucps1: W1-7 parks Yoshi at a door (enter = UP alone). Every door_every swaps the RIGHT hold stops 25 swaps
        # early and UP is tapped alone in the gap, so doors on the way right get entered.
        out = [l for l in out if not (l.split()[1] == "RIGHT" and int(l.split()[0]) >= walk_from)]
        t = walk_from
        while t < end:
            if (t - walk_from) % door_every == door_every - hold:
                out.append("%d RIGHT %d" % (t, hold - 25))
                out.append("%d UP 10" % (t + hold - 20))
            else:
                out.append("%d RIGHT %d" % (t, hold))
            t += hold
        t = walk_from
    if style == "rightrun":
        # yoshiperf: deterministic profile route. RIGHT held all the time, a jump (A held 14 frames) every 90 swaps
        # (~1.5 s at 60 fps), a dash/yarn tap (Y) every 360 swaps.
        while t < end:
            out.append("%d A 14" % t)
            t += 90
        t = walk_from + 45
        while t < end:
            out.append("%d Y 6" % t)
            t += 360
        return sorted(out, key=lambda l: int(l.split()[0]))
    if style == "flutter":
        # wp13: Yoshi stuck on the first obstacle with plain 8-frame hops. Short hops every 60 swaps, every 3rd one
        # a held flutter jump (A held 40 frames), a yarn throw (Y) every 130 swaps, a down+A ground pound every 400.
        n = 0
        while t < end:
            out.append("%d A %d" % (t, 40 if n % 3 == 2 else 12))
            n += 1
            t += 60
        t = walk_from + 30
        while t < end:
            out.append("%d Y 6" % t)
            t += 130
        t = walk_from + 200
        while t < end:
            out.append("%d DOWN+A 10" % t)
            t += 400
        return sorted(out, key=lambda l: int(l.split()[0]))
    while t < end:
        out.append("%d A 8" % t)
        t += jump_every
    return sorted(out, key=lambda l: int(l.split()[0]))


def wander_lines(t0, end, seed=7):
    """wp13 'wander' in-level walk: cycles of run RIGHT (150 swaps) with jumps of varied length (short hop, flutter,
    long flutter), then a 30-swap back-off LEFT and a fresh run-up with a late long flutter, so a ledge that one jump
    height cannot clear gets many run-ups. Deterministic (LCG)."""
    out, t, x = [], t0, seed
    while t < end:
        out.append("%d RIGHT 150" % t)
        j = t + 20
        while j < t + 140:
            x = (x * 1103515245 + 12345) & 0x7fffffff
            out.append("%d A %d" % (j, (10, 25, 45, 60)[(x >> 8) % 4]))
            j += 55
        out.append("%d Y 6" % (t + 60))
        t += 150
        out.append("%d LEFT 30" % t)
        t += 30
        out.append("%d RIGHT 40" % t)
        out.append("%d A 70" % (t + 38))
        t += 110
    return out


def tap_route(spec, end=4900, g0=3300, style="wander", boot_step=60):
    """wp16: clean map-walk route. spec = "UP:25,RIGHT:25" (gate walk + one tap per node hop, 100 swaps apart from g0),
    then 3 x A (course card, Solo Start) and the in-level walk. No stray card taps (map_steps adds RIGHT/UP taps that
    move the cursor when the first A presses do not enter). The loaded course is read from NWIIU_FS_TRACE
    `mapdata/mapNNN.gfa`, not guessed."""
    out, t = [], 200
    while t <= g0 - 40:
        out.append("%d A 4" % t)
        t += boot_step
    t = g0
    for tok in [x for x in spec.split(",") if x and x != "-"]:
        d, n = (tok.split(":") + ["25"])[:2]
        out.append("%d %s %s" % (t, d, n))
        t += 100
    t += 300  # the walk to the node takes longer in some worlds (W3: ~400 swaps); an early A is lost
    for i in range(10):  # repeated A: how long the walk to the node takes depends on wall time (frame dumps, load)
        out.append("%d A 4" % (t + 120 * i))
    if style == "wander":
        out += wander_lines(t + 1200 + 300, end)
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
    ap.add_argument("--taps", help="wp16 clean tap route, e.g. UP:25,RIGHT:25 (gate walk + node hops); ignores --gate/--hops")
    ap.add_argument("--style", default="plain", choices=["plain", "flutter", "wander", "rightrun"])
    ap.add_argument("--door-every", type=int, default=0, help="rightrun: tap UP alone every N swaps (enter doors)")
    ap.add_argument("--hop-gap", type=int, default=100,
                    help="swaps between node hops; nucps1: 100 drops the 2nd UP of LEFT,UP,UP (lands on 1-4, not 1-7)")
    ap.add_argument("--steps-at", type=int, default=3300,
                    help="swap of the first gate move (map_steps t0); nucps1: 1400 when the map is up by ~1200")
    ap.add_argument("--steps", help="file with the map-walk + enter lines (replaces the plain A presses)")
    a = ap.parse_args()
    if a.taps is not None:
        with open(a.out, "w") as f:
            f.write("\n".join(tap_route(a.taps, a.end, style=a.style)) + "\n")
        return
    steps = open(a.steps).read().splitlines() if a.steps else None
    if a.gate is not None:
        gate = [(x.split(":")[0], int(x.split(":")[1])) for x in a.gate.split(",") if x]
        steps, a.walk_from = map_steps(gate, [h for h in (a.hops or "").split(",") if h], t0=a.steps_at, hop_gap=a.hop_gap)
    with open(a.out, "w") as f:
        f.write("\n".join(route(a.map_swap, a.card_swap, a.walk_from, a.end, steps=steps, style=a.style, door_every=a.door_every)) + "\n")


if __name__ == "__main__":
    main()
