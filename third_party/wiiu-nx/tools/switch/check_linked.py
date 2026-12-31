"""Whether a game's code made by --fast (port/translator/object.cpp) came out of the linker as it should: every jump, address and table
entry goes where the object says, and every other word is the same.

  python tools/switch/check_linked.py <work>/<game>/fast/game.o <work>/<game>/<game>.elf
"""
import struct
import sys

import numpy as np

RELA = np.dtype([('o', '<u8'), ('i', '<u8'), ('a', '<i8')])


def elf(path):
    d = open(path, 'rb').read()
    h = struct.unpack_from('<16sHHIQQQIHHHHHH', d)
    s = [struct.unpack_from('<IIQQQQIIQQ', d, h[6] + 64 * k) for k in range(h[12])]
    table = next(x for x in s if x[1] == 2)
    names = s[table[6]]
    syms = np.frombuffer(d[table[4]:table[4] + table[5]], np.dtype([('n', '<u4'), ('i', 'u1'), ('o', 'u1'), ('s', '<u2'), ('v', '<u8'), ('z', '<u8')]))
    names = d[names[4]:names[4] + names[5]]
    return d, s, syms, lambda x: names[int(x['n']):names.index(b'\0', int(x['n']))].decode()


def sx(v, bits):
    return (v ^ (1 << bits - 1)) - (1 << bits - 1)


def main():
    od, sections, osyms, oname = elf(sys.argv[1])
    ed, placed, esyms, ename = elf(sys.argv[2])
    where = {}
    for x in esyms:
        if x['n'] and x['s']:
            where.setdefault(ename(x), int(x['v']))
    loaded = [s for s in placed if s[2] & 2 and s[1] != 8]

    def at(v, n):
        for s in loaded:
            if s[3] <= v < s[3] + s[5]:
                return ed[s[4] + v - s[3]:s[4] + v - s[3] + n]
        sys.exit('nothing at %x' % v)

    def word(v):
        return struct.unpack('<I', at(v, 4))[0]

    def page(x, v):
        return (v & ~0xFFF) + (sx((x >> 5 & 0x7FFFF) << 2 | x >> 29 & 3, 21) << 12)

    def far(v):
        """where the linker's jump to far code at v goes"""
        a, b, c = word(v), word(v + 4), word(v + 8)
        if a & 0x9F00001F == 0x90000010 and b & 0xFFC003FF == 0x91000210 and c == 0xD61F0200:
            return page(a, v) + (b >> 10 & 0xFFF)
        return None
    base = {}  # where each section of code is: by its first function
    for x in osyms:
        if x['i'] == 2 and x['s'] not in base:
            base[int(x['s'])] = where[oname(x)] - int(x['v'])
    code = dict(base)
    entries = next(x for x in osyms if x['n'] and oname(x) == 'guest_entries')
    base[int(entries['s'])] = where['guest_entries'] - int(entries['v'])
    count = next(x for x in osyms if x['n'] and oname(x) == 'guest_entry_count')
    base[int(count['s'])] = where['guest_entry_count'] - int(count['v'])
    joined = through = words = wrong = 0
    moved = {k: [] for k in code}

    def check(ok, what, v):
        nonlocal wrong
        wrong += not ok
        if not ok and wrong < 10:
            print('wrong', what, 'at', hex(v))
    for s in sections:
        if s[1] != 4:
            continue
        sec = s[7]
        r = np.frombuffer(od[s[4]:s[4] + s[5]], RELA)
        if sec in code:
            moved[sec].append(r['o'] // 4)
        for o, i, add in r.tolist():
            joined += 1
            y, kind, v = osyms[i >> 32], i & 0xFFFFFFFF, base[sec] + o
            want = (base[int(y['s'])] if y['s'] else where[oname(y)]) + add
            if kind == 257:  # an address in a table: the linker leaves it to the loader, as a place from the program's start
                got = TABLE.get(v) if TABLE else struct.unpack('<Q', at(v, 8))[0]
                check(got == want, 'address', v)
                continue
            x = word(v)
            if kind in (282, 283):
                got = v + 4 * sx(x & 0x3FFFFFF, 26)
                if got != want:
                    through += 1
                    got = far(got)
                check(got == want and x >> 31 == (kind == 283), 'jump', v)
            elif kind == 275:
                check(page(x, v) == want & ~0xFFF, 'page', v)
            else:
                check(x >> 22 == 0x244 and x >> 10 & 0xFFF == want & 0xFFF, 'low half', v)
    for k, b in code.items():
        s = sections[k]
        same = np.frombuffer(od[s[4]:s[4] + s[5]], '<u4') == np.frombuffer(at(b, s[5]), '<u4')
        for m in moved[k]:
            same = same.copy()
            same[m] = True
        words += len(same)
        check(bool(same.all()), 'words', b)
    print(f'{joined} places joined, {through} of them through jumps to far code; {words} words; {wrong} wrong')
    return wrong > 0


TABLE = {}


def addresses(path):
    """{place: address} of the program's relative relocations"""
    d, s, _, _ = elf(path)
    for x in s:
        if x[1] == 4 and x[2] & 2:
            r = np.frombuffer(d[x[4]:x[4] + x[5]], RELA)
            r = r[r['i'] == 1027]
            TABLE.update(zip(r['o'].tolist(), r['a'].tolist()))


if __name__ == '__main__':
    addresses(sys.argv[2])
    sys.exit(main())
