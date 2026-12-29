#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""Reads a split check record (runtime/split_check.c) and says what stands between two parts of a picture and two cores.

A part is every slice under one mark, in time order. Of its memory, what matters is:
- exposed: bytes it read before writing them itself, so their value came from outside the part;
- written: bytes it wrote.

For an earlier part A and a later part B, each byte falls in one class:
- flow: A wrote it, B read A's value, and the word isn't what it was before A. B can't start before A has written it.
- restored: the same, but B found the value that was there before A (a counter put back, a flag set to what it was). B
  would be right with a copy taken before A.
- output: both wrote it, and B never read A's. Each needs its own copy, and B's is the one to keep.
- anti: A read it from outside and B wrote it. A needs a copy from before B, or B's writes kept aside.

Those classes take A as wholly before B. Parts often take turns instead, so the report also follows time: "a->b" and
"b->a" are the words one side read with a value only the other could have given it.

Not in here: what a native function did to memory (its call is an event), parts of different pictures, and an interrupt
handler against a part (its slices are in the record, marked). After a guest longjmp, marks stay open until the frame that
set it returns.

Usage: split_report.py <record> --a func:<hex> --b func:<hex> [--map <ranges file>] [--top N]
       split_report.py <record> --tree
A ranges file has lines "<start hex> <end hex> <name>", the first match naming an address.
"""
import argparse
import struct
import sys
from collections import Counter, defaultdict

SLICE, WORDS, FUNCTIONS, PIPE, EVENTS, MEMORY, END = range(1, 8)
KINDS = {1: "func", 2: "call", 3: "interrupt"}
EVENT_NAMES = {1: "register read", 2: "register write", 3: "native", 4: "system call", 5: "interrupts off", 6: "interrupts on",
               7: "special register write", 8: "fpscr write", 9: "clock read"}
WORD = struct.Struct("<IBBBxIIII")


class Slice:
    __slots__ = ("number", "picture", "instructions", "stack", "lowest_stack", "is_interrupt", "marks", "words", "functions", "pipe", "events")

    def under(self, kind, at):
        return any(mark[0] == kind and mark[1] == at for mark in self.marks)


def read_record(path, memory=None):
    """Every slice, in time order. memory, if given, gets {(start, picture): bytes}."""
    slices, ended = [], False
    with open(path, "rb") as record:
        while True:
            header = record.read(12)
            if len(header) < 12:
                break
            kind, number, count = struct.unpack("<3I", header)
            if kind == SLICE:
                one = Slice()
                one.number = number
                one.picture, one.instructions, one.stack, one.lowest_stack, one.is_interrupt = struct.unpack("<5I", record.read(20))
                one.marks = [(KINDS[m[0]], *m[1:]) for m in struct.iter_unpack("<5I", record.read(20 * count))]
                slices.append(one)
            elif kind == WORDS:
                one.words = list(WORD.iter_unpack(record.read(WORD.size * count)))
            elif kind == FUNCTIONS:
                one.functions = list(struct.iter_unpack("<3I", record.read(12 * count)))
            elif kind == PIPE:
                one.pipe = record.read(count)
            elif kind == EVENTS:
                one.events = list(struct.iter_unpack("<4I", record.read(16 * count)))
            elif kind == MEMORY:
                start, picture = struct.unpack("<2I", record.read(8))
                data = record.read(count)
                if memory is not None:
                    memory[(start, picture)] = data
            elif kind == END:
                ended = True
                break
            else:
                sys.exit(f"stop: {path} has a record of kind {kind}")
    if not ended:
        sys.exit(f"stop: {path} has no end, so its last picture is short")
    return slices


class Part:
    """What a run of slices, taken as one piece, read from outside itself and wrote."""

    def __init__(self, slices):
        self.words = {}  # address: [exposed, read, written, before, after, reader, writer]
        self.instructions = 0
        self.stack = max((one.stack for one in slices), default=0)
        self.lowest_stack = min((one.lowest_stack for one in slices), default=0)
        self.pipe = b"".join(one.pipe for one in slices)
        self.events = Counter()
        self.functions = defaultdict(lambda: [0, 0])
        for one in slices:
            self.instructions += one.instructions
            for address, exposed, read, written, before, after, reader, writer in one.words:
                have = self.words.get(address)
                if have is None:
                    self.words[address] = [exposed, read, written, before, after, reader, writer]
                    continue
                fresh = exposed & ~have[2]
                if fresh and not have[0]:
                    have[5] = reader
                have[0] |= fresh
                have[1] |= read
                have[2] |= written
                have[4] = after
                if written:
                    have[6] = writer
            for kind, pc, address, value in one.events:
                self.events[(kind, pc, address)] += 1
            for function, calls, instructions in one.functions:
                row = self.functions[function]
                row[0] += calls
                row[1] += instructions


def differing_bytes(one, other):
    mask = 0
    for lane in range(4):
        if (one ^ other) >> (24 - 8 * lane) & 0xff:
            mask |= 1 << lane
    return mask


def conflicts(a, b):
    """[(class, address, byte mask, writer's address, other's address)] for part a before part b."""
    found = []
    smaller, larger = (a.words, b.words) if len(a.words) < len(b.words) else (b.words, a.words)
    for address in smaller:
        if address not in larger:
            continue
        a_exposed, _, a_written, a_before, _, a_reader, a_writer = a.words[address]
        b_exposed, _, b_written, b_before, _, b_reader, b_writer = b.words[address]
        seen = a_written & b_exposed
        flow = seen if seen & differing_bytes(a_before, b_before) else 0  # A word is one value: all of it or none.
        for name, mask, first, second in (("flow", flow, a_writer, b_reader), ("restored", seen & ~flow, a_writer, b_reader),
                                          ("output", a_written & b_written & ~b_exposed, a_writer, b_writer),
                                          ("anti", a_exposed & b_written, a_reader, b_writer)):
            if mask:
                found.append((name, address, mask, first, second))
    return found


def flows_in_time(slices, side):
    """[(from side, address, byte mask, writer's address, reader's address)] for parts that take turns.

    side(slice) is 0, 1 or None. Each side is taken to see memory as it was before both, plus its own writes and what
    already flowed to it.
    """
    first, views, writers, found = {}, ({}, {}), {}, []
    for one in slices:
        here = side(one)
        if here is None:
            continue
        view = views[here]
        for address, exposed, _, written, before, after, reader, writer in one.words:
            first.setdefault(address, before)
            wrong = exposed & differing_bytes(view.get(address, first[address]), before)
            if wrong:
                found.append((1 - here, address, wrong, writers.get((address, 1 - here), 0), reader))
            seen = view.get(address, first[address])
            for lane in range(4):
                bits = 0xff << (24 - 8 * lane)
                if written >> lane & 1:
                    seen = seen & ~bits | after & bits
                elif exposed >> lane & 1:
                    seen = seen & ~bits | before & bits
            view[address] = seen
            if written:
                writers[(address, here)] = writer
    return found


def read_ranges(path):
    ranges = []
    for line in open(path):
        fields = line.split("#")[0].split(None, 2)
        if len(fields) == 3:
            ranges.append((int(fields[0], 16) & 0x3fffffff, int(fields[1], 16) & 0x3fffffff, fields[2].strip()))
    return ranges


def class_of(address, ranges, a, b):
    """The name of an address. A part's frames, and the caller's word its return address is saved in, are its own."""
    for part in (a, b):
        if part.lowest_stack & 0x3fffffff <= address < (part.stack & 0x3fffffff) + 8:
            return "own stack"
    for start, end, name in ranges:
        if start <= address < end:
            return name
    return "MEM1" if address < 0x10000000 else "MEM2" if address < 0x20000000 else "locked cache"


def mark_argument(text):
    kind, at = text.split(":")
    return kind, int(at, 16)


def print_tree(slices):
    """Marks as they nest, with calls and instructions a picture."""
    pictures = len({one.picture for one in slices}) or 1
    totals, instances = Counter(), defaultdict(set)
    for one in slices:
        path = ()
        for mark in one.marks:
            path += (f"{mark[0]} {mark[1]:08x} -> {mark[2]:08x}",)
            totals[path] += one.instructions
            instances[path].add(mark[4])
        if not one.marks:
            totals[("(outside every mark)",)] += one.instructions
    for path in sorted(totals):
        print(f"{'  ' * (len(path) - 1)}{path[-1]}: {len(instances[path]) / pictures:.1f} times, {totals[path] / pictures:.0f} instructions a picture")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("record")
    parser.add_argument("--a", type=mark_argument)
    parser.add_argument("--b", type=mark_argument)
    parser.add_argument("--map")
    parser.add_argument("--top", type=int, default=12)
    parser.add_argument("--tree", action="store_true")
    arguments = parser.parse_args()
    slices = read_record(arguments.record)
    if arguments.tree:
        print_tree(slices)
        return
    if not arguments.a or not arguments.b:
        parser.error("needs --a and --b, or --tree")
    ranges = read_ranges(arguments.map) if arguments.map else []
    for picture in sorted({one.picture for one in slices}):
        here = [one for one in slices if one.picture == picture and not one.is_interrupt]
        a, b = (Part([one for one in here if one.under(*mark)]) for mark in (arguments.a, arguments.b))
        print(f"picture {picture}: a {a.instructions} instructions, {len(a.pipe)} pipe bytes; b {b.instructions}, {len(b.pipe)}")
        table, sites = Counter(), defaultdict(Counter)
        for name, address, mask, first, second in conflicts(a, b):
            key = (name, class_of(address, ranges, a, b))
            table[key] += bin(mask).count("1")
            sites[key][(first, second)] += 1
        for key, count in sorted(table.items()):
            print(f"  {key[0]:9} {key[1]:24} {count} bytes")
            for (first, second), words in sites[key].most_common(arguments.top):
                print(f"            {words:6} words, {first:08x} then {second:08x}")
        both = sum(one.under(*arguments.a) and one.under(*arguments.b) for one in here)
        if both:
            print(f"  {both} slices are under both marks, and count as a's below")
        turns = Counter()
        for source, address, _, writer, reader in flows_in_time(
                here, lambda one: 0 if one.under(*arguments.a) else 1 if one.under(*arguments.b) else None):
            turns[("a->b" if source == 0 else "b->a", class_of(address, ranges, a, b), writer, reader)] += 1
        for (way, name, writer, reader), words in turns.most_common(arguments.top):
            print(f"  in time   {way} {name:19} {words} words, {writer:08x} then {reader:08x}")
        for label, part in (("a", a), ("b", b)):
            for (kind, pc, address), count in part.events.most_common(arguments.top):
                print(f"  {label}: {EVENT_NAMES[kind]} at {pc:08x}, {address:08x}: {count}")


if __name__ == "__main__":
    main()
