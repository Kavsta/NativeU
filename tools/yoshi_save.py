#!/usr/bin/env python3
"""Yoshi's Woolly World (Wii U) savedata.dat reader/editor.

Format (mapped from the game's own load/save code, EU v16 pj023.rpx; see WP8 in the Yoshi research doc):

  file = 0x6000 bytes, big-endian
  0x0000 u32 version   (0x16)
  0x0004 u32 body size (0x4b28)        <- the ONLY validation on load: no checksum, no CRC
  0x0008 common block (0x308 bytes; options, copied whole)
  0x0310 + n*0x1808  slot n (n = 0..2, the three save files)
  0x4b28 .. 0x6000   zero padding

  slot (0x1808 bytes)
  +0x000 u64  OSTime of the last save
  +0x008 progress block (0xa0): +0x00..+0x18 seven u32 bools, +0x1c beads (cap 999999),
         +0x20 resume state (0 world map of +0x44, 1 in course +0x48, 2-5 Craft Island areas, 6 world map),
         +0x44 world, +0x48 course id, +0x4c stage label (StageList.bson stageLabelId), +0x50.. play-time counters
  +0x0a8 course table: u32 count (55 when initialised) + 60 records of 0x20 bytes
         rec +0x00 u32 course id (0..54, -1 unused)
             +0x04 u32 flags   bit0 cleared, bit1/bit2 cleared (other clear kinds), bit3 derived
             +0x08 u32 stamps  20-bit mask
             +0x0c u32 5-bit collectible mask (wonder wool / smiley flower)
             +0x10 u32 5-bit collectible mask (the other of the two)
             +0x14 u32 best hearts at the goal (20 = full)
             +0x18 u32 best value compared on clear (the game's debug clear-all writes 9999)
             +0x1c u32 clear count
         A course counts as "perfect" when stamps == 20 bits, both 5-bit masks full and hearts >= 20.
  +0x82c Yoshi patterns (100 x {u32 id, u32 value} + 3 x 0x24 specials)
  +0xc80 info-window events {u32 count, 32 x {u32 id, u8 flags, 3 pad}}
  +0xd84 flag block: +0x64 u8[55] per-course map-node flags (bit0 open, bit1 reveal seen, bit2 newly opened),
         +0x00 u8[100] pattern flags, +0x9b u8[100], +0xff u8[32]
  +0x11c8, +0x15d0 course list, +0x1764, +0x1770, +0x1800 (not edited here)

Course ids: (world-1)*9 + (course-1) for worlds 1-6, courses 1-9 (9 = the secret course), 54 = W0 special.
"""
import argparse, json, struct, sys

FILE_SIZE = 0x6000
VERSION = 0x16
BODY_SIZE = 0x4B28
SLOT_BASE = 0x310
SLOT_SIZE = 0x1808
NSLOTS = 3
PROG = 0x8
COURSES = 0xA8
REC_SIZE = 0x20
REC_MAX = 60
NCOURSES = 55
EVENTS = 0xC80
EVENT_MAX = 32
FLAGS = 0xD84            # flag block: +0x00 u8[100] pattern flags, +0x64 u8[55] course flags, +0x9b u8[100], +0xff u8[32]
COURSE_FLAGS = FLAGS + 0x64
COURSE_OPEN = 0x1        # map node open (the game's own "open" test reads bit0)
COURSE_SEEN = 0x2        # node reveal shown (a played course carries 0x3; bit2 marks a freshly opened node)
STAMPS_FULL = (1 << 20) - 1
FIVE_FULL = 0x1F
HEARTS_FULL = 20
BEADS_CAP = 999999
DEBUG_BEST = 9999

# label/world map name -> id; stage folder names come from the game's worlddata.txt
STAGES = {
    1: ["map008", "map017", "map012", "map022", "map016", "map020", "map018", "map023", "map059"],
    2: ["map024", "map035", "map040", "map030", "map065", "map028", "map025", "map031", "map060"],
    3: ["map032", "map009", "map013", "map036", "map034", "map019", "map014", "map037", "map061"],
    4: ["map015", "map078", "map044", "map042", "map010", "map003", "map077", "map079", "map062"],
    5: ["map075", "map033", "map029", "map050", "map039", "map011", "map021", "map043", "map047"],
    6: ["map045", "map006", "map046", "map057", "map076", "map038", "map002", "map058", "map080"],
}


# StageList.bson stageLabelId per course id (worlds 1-5 are 197 + id; W6-1/W6-2 were re-labelled 775/776)
LABELS = [197 + i for i in range(45)] + [775, 776, 244, 245, 246, 247, 248, 249, 250, 251]


def course_id(world, course):
    if world == 0:
        return 54
    if not (1 <= world <= 6 and 1 <= course <= 9):
        raise ValueError("world 1-6, course 1-9 (or world 0)")
    return (world - 1) * 9 + (course - 1)


def course_name(cid):
    if cid == 54:
        return "W0-S"
    w, c = divmod(cid, 9)
    return "W%d-%s" % (w + 1, "S" if c == 8 else str(c + 1))


def warp_list():
    out = []
    for w in range(1, 7):
        for c in range(1, 10):
            out.append({"id": course_id(w, c), "name": course_name(course_id(w, c)), "world": w, "course": c,
                        "stage": "W%d_%d_%s" % (w, c, STAGES[w][c - 1].upper()), "label": LABELS[course_id(w, c)],
                        "secret": c == 9})
    out.append({"id": 54, "name": "W0-S", "world": 0, "course": 1, "stage": "W0_S_MAP064", "label": LABELS[54],
                "secret": True})
    return out


class SaveError(Exception):
    pass


def u32(b, o):
    return struct.unpack_from(">I", b, o)[0]


def put(b, o, v):
    struct.pack_into(">I", b, o, v & 0xFFFFFFFF)


def check(buf):
    if len(buf) != FILE_SIZE:
        raise SaveError("size %d, expected %d" % (len(buf), FILE_SIZE))
    if u32(buf, 0) != VERSION or u32(buf, 4) != BODY_SIZE:
        raise SaveError("header %#x/%#x, expected %#x/%#x (the game would reject this file)"
                        % (u32(buf, 0), u32(buf, 4), VERSION, BODY_SIZE))


def slot_off(n):
    if not 0 <= n < NSLOTS:
        raise SaveError("slot %d out of range" % n)
    return SLOT_BASE + n * SLOT_SIZE


def rec_off(n, i):
    return slot_off(n) + COURSES + 4 + i * REC_SIZE


def blank_slot(buf, n):
    """Default slot contents as the game's slot init leaves the parts this tool reads (course table + events)."""
    s = slot_off(n)
    put(buf, s + COURSES, 0)
    for i in range(REC_MAX):
        r = rec_off(n, i)
        put(buf, r, 0xFFFFFFFF)
        for k in range(1, 8):
            put(buf, r + 4 * k, 0)
    put(buf, s + EVENTS, 0)
    for i in range(EVENT_MAX):
        e = s + EVENTS + 4 + 8 * i
        put(buf, e, 0xFFFFFFFF)
        put(buf, e + 4, 0)


def new_file():
    """Synthetic file with the right header and three default slots (for tests; the game writes its own)."""
    buf = bytearray(FILE_SIZE)
    put(buf, 0, VERSION)
    put(buf, 4, BODY_SIZE)
    for n in range(NSLOTS):
        blank_slot(buf, n)
    return buf


def read_course(buf, n, i):
    r = rec_off(n, i)
    f = struct.unpack_from(">8I", buf, r)
    return {"index": i, "id": f[0] if f[0] != 0xFFFFFFFF else -1, "flags": f[1], "stamps": f[2], "set_a": f[3],
            "set_b": f[4], "hearts": f[5], "best": f[6], "clears": f[7]}


def course_summary(c):
    return {"name": course_name(c["id"]) if 0 <= c["id"] < NCOURSES else None, "cleared": bool(c["flags"] & 7),
            "stamps": bin(c["stamps"] & STAMPS_FULL).count("1"), "set_a": bin(c["set_a"] & FIVE_FULL).count("1"),
            "set_b": bin(c["set_b"] & FIVE_FULL).count("1"),
            "perfect": (c["stamps"] & STAMPS_FULL) == STAMPS_FULL and (c["set_a"] & FIVE_FULL) == FIVE_FULL
            and (c["set_b"] & FIVE_FULL) == FIVE_FULL and c["hearts"] >= HEARTS_FULL}


def dump(buf):
    check(buf)
    out = {"version": u32(buf, 0), "body_size": u32(buf, 4), "checksum": None, "slots": []}
    for n in range(NSLOTS):
        s = slot_off(n)
        cnt = u32(buf, s + COURSES)
        courses = []
        for i in range(min(cnt, REC_MAX)):
            c = read_course(buf, n, i)
            c.update(course_summary(c))
            if 0 <= c["id"] < NCOURSES:
                c["node_flags"] = buf[s + COURSE_FLAGS + c["id"]]
            courses.append(c)
        ev = []
        for i in range(min(u32(buf, s + EVENTS), EVENT_MAX)):
            e = s + EVENTS + 4 + 8 * i
            ev.append({"id": u32(buf, e), "flags": buf[e + 4]})
        out["slots"].append({
            "slot": n, "used": cnt > 0, "save_time": struct.unpack_from(">Q", buf, s)[0],
            "beads": u32(buf, s + PROG + 0x1C), "stage_label": u32(buf, s + PROG + 0x4C),
            "course_count": cnt, "open": sum(1 for i in range(NCOURSES) if buf[s + COURSE_FLAGS + i] & COURSE_OPEN),
            "cleared": sum(1 for c in courses if c["cleared"]),
            "perfect": sum(1 for c in courses if c["perfect"]), "courses": courses, "events": ev})
    return out


def ensure_courses(buf, n):
    s = slot_off(n)
    cnt = u32(buf, s + COURSES)
    if cnt > REC_MAX:
        raise SaveError("slot %d course count %d > %d" % (n, cnt, REC_MAX))
    if cnt < NCOURSES:
        for i in range(cnt, NCOURSES):
            r = rec_off(n, i)
            put(buf, r, i)
            for k in range(1, 8):
                put(buf, r + 4 * k, 0)
        put(buf, s + COURSES, NCOURSES)
    for i in range(NCOURSES):
        if u32(buf, rec_off(n, i)) != i:
            raise SaveError("slot %d record %d has id %d (expected %d)" % (n, i, u32(buf, rec_off(n, i)), i))


def edit(buf, slot=0, clear=False, collectibles=False, beads=None, events_seen=False, only=None, at=None,
         open_nodes=None):
    """Mark courses cleared (like the game's own debug clear-all) and optionally fill every collectible."""
    check(buf)
    slot_off(slot)  # range check
    if open_nodes is None:
        open_nodes = clear or collectibles
    if not (clear or collectibles or beads is not None or events_seen or at is not None or open_nodes):
        return buf
    ids = range(NCOURSES) if only is None else sorted(set(only))
    for i in ids:
        if not 0 <= i < NCOURSES:  # the record / node-flag tables are NCOURSES long; beyond them is other save data
            raise SaveError("course id %d out of range (0..%d)" % (i, NCOURSES - 1))
    ensure_courses(buf, slot)
    for i in ids:
        r = rec_off(slot, i)
        if open_nodes:
            f = slot_off(slot) + COURSE_FLAGS + i
            buf[f] = (buf[f] | COURSE_OPEN | COURSE_SEEN) & ~0x4 & 0xFF
        if clear or collectibles:
            put(buf, r + 4, u32(buf, r + 4) | 1)
            if u32(buf, r + 0x1C) == 0:
                put(buf, r + 0x1C, 1)
            if u32(buf, r + 0x18) == 0:
                put(buf, r + 0x18, DEBUG_BEST)
        if collectibles:
            put(buf, r + 0x08, u32(buf, r + 0x08) | STAMPS_FULL)
            put(buf, r + 0x0C, u32(buf, r + 0x0C) | FIVE_FULL)
            put(buf, r + 0x10, u32(buf, r + 0x10) | FIVE_FULL)
            put(buf, r + 0x14, max(u32(buf, r + 0x14), HEARTS_FULL))
    if at is not None:
        if not 0 <= at < NCOURSES:
            raise SaveError("course id %d out of range" % at)
        # resume state (read by the game's file-load scene pick): +0x20 = 1 "in a course",
        # +0x44 world, +0x48 course id, +0x4c stage label of that course
        put(buf, slot_off(slot) + PROG + 0x20, 1)
        put(buf, slot_off(slot) + PROG + 0x44, 0 if at == 54 else at // 9 + 1)
        put(buf, slot_off(slot) + PROG + 0x48, at)
        put(buf, slot_off(slot) + PROG + 0x4C, LABELS[at])
    if beads is not None:
        put(buf, slot_off(slot) + PROG + 0x1C, max(0, min(int(beads), BEADS_CAP)))
    if events_seen:
        s = slot_off(slot)
        for i in range(min(u32(buf, s + EVENTS), EVENT_MAX)):
            e = s + EVENTS + 4 + 8 * i
            buf[e + 4] |= 1
    return buf


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("dump", help="print the save as JSON")
    d.add_argument("save")
    d.add_argument("--brief", action="store_true", help="omit per-course records")
    w = sub.add_parser("warps", help="print the course id / stage list as JSON")
    e = sub.add_parser("edit", help="write an edited copy (input is never modified)")
    e.add_argument("save")
    e.add_argument("out")
    e.add_argument("--slot", type=int, default=0)
    e.add_argument("--clear-all", action="store_true", help="mark every course cleared and its map node open")
    e.add_argument("--collectibles", action="store_true", help="all stamps, wonder wools, flowers, full hearts")
    e.add_argument("--beads", type=int)
    e.add_argument("--events-seen", action="store_true", help="mark the saved info-window events as shown")
    e.add_argument("--only", help="comma list of course ids or names (W3-4, W1-S, W0-S)")
    e.add_argument("--at", help="course the file resumes at (sets the current-stage label), e.g. W6-3")
    a = ap.parse_args(argv)
    if a.cmd == "warps":
        json.dump(warp_list(), sys.stdout, indent=1)
        print()
        return 0
    buf = bytearray(open(a.save, "rb").read())
    if a.cmd == "dump":
        o = dump(buf)
        if a.brief:
            for s in o["slots"]:
                s.pop("courses")
        json.dump(o, sys.stdout, indent=1)
        print()
        return 0
    only = None
    if a.only:
        names = {x["name"]: x["id"] for x in warp_list()}
        try:
            only = [names[t] if t in names else int(t) for t in a.only.split(",")]
        except ValueError:
            raise SaveError("--only: unknown course in %r (use ids or names like W3-4, W1-S, W0-S)" % a.only)
    at = None
    if a.at:
        names = {x["name"]: x["id"] for x in warp_list()}
        try:
            at = names[a.at] if a.at in names else int(a.at)
        except ValueError:
            raise SaveError("--at: unknown course %r (use an id or a name like W6-3)" % a.at)
    if a.out == a.save:
        raise SaveError("refusing to overwrite the input; write a copy")
    edit(buf, a.slot, a.clear_all, a.collectibles, a.beads, a.events_seen, only, at)
    check(buf)
    open(a.out, "wb").write(buf)
    o = dump(buf)["slots"][a.slot]
    print("slot %d: %d courses, %d open, %d cleared, %d perfect, beads %d -> %s"
          % (a.slot, o["course_count"], o["open"], o["cleared"], o["perfect"], o["beads"], a.out))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except SaveError as ex:
        print("yoshi_save: %s" % ex, file=sys.stderr)
        sys.exit(2)
