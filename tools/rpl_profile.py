"""Plan extra straight-line RPL entries from local interpreter observations.

Input words use hex addresses and hex words. Lines beginning with 'rel' or
'imp' mark host-routed sites. The trace contains STEP window hex_pc hits.
Output contains only relative offsets and instruction counts. The native
generator still decodes the user's own linked image and verifies live bytes.
"""

import argparse
from collections import Counter
from pathlib import Path


def branch(word):
    opcode = word >> 26
    return opcode in (16, 18) or (opcode == 19 and (word >> 1) & 1023 in (16, 528))


def plan(words, hits, existing, minimum, limit):
    """All addresses are byte offsets within one module's executable segment."""
    covered = {pc + 4 * i for pc, count in existing.items() for i in range(count)}
    missing = {pc for pc in hits if pc in words and pc not in covered}
    candidates = []
    continuation = set()
    for start in sorted(missing):
        prev = start - 4
        # Keep a separate entry at a frequently taken join.
        if (start not in continuation and prev in missing and not branch(words[prev])
                and hits[prev] >= hits[start]):
            continue
        count = score = 0
        pc = start
        # End at an existing block boundary. The generator has the actual
        # linked bytes and can decide if the entire next block fits.
        while count < 64 and pc in missing:
            score += min(hits[start], hits[pc])
            count += 1
            if branch(words[pc]):
                break
            pc += 4
            if pc in missing and hits[pc] > hits[pc - 4]:
                break
        if count == 64 and pc == start + 256:
            continuation.add(pc)
        if score >= minimum:
            candidates.append((-score, start, count))
    return {pc: count for _, pc, count in sorted(candidates)[:limit]}


def relative_words(lines, base, size):
    words, excluded = {}, set()
    for line in lines:
        row = line.split()
        if not row:
            continue
        if row[0] in ('rel', 'imp'):
            excluded.add(int(row[1], 16) - base)
            continue
        addr, word = (int(v, 16) for v in row)
        offset = addr - base
        if 0 <= offset <= size - 4 and offset % 4 == 0:
            words[offset] = word
    for pc in excluded:
        words.pop(pc, None)
    return words


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--base', type=lambda s: int(s, 0), required=True)
    parser.add_argument('--size', type=lambda s: int(s, 0), required=True)
    parser.add_argument('--words', type=Path, required=True)
    parser.add_argument('--trace', type=Path, required=True)
    parser.add_argument('--existing', type=Path, action='append', default=[])
    parser.add_argument('--minimum', type=int, default=500)
    parser.add_argument('--limit', type=int, default=512)
    args = parser.parse_args()
    if args.minimum <= 0 or args.limit <= 0 or args.base % 4 or args.base < 0 or not (
            4 <= args.size <= 2**32 - args.base):
        parser.error('invalid module range or sampling thresholds')
    with args.words.open() as stream:
        words = relative_words(stream, args.base, args.size)
    hits = Counter()
    with args.trace.open(errors='replace') as stream:
        for line in stream:
            if line.startswith('STEP '):
                _, _, pc, n = line.split()
                hits[int(pc, 16) - args.base] += int(n)
    existing = {}
    for path in args.existing:
        for i, line in enumerate(path.read_text().splitlines()):
            if i == 0 and len(line.strip()) == 64:
                int(line, 16)  # the base profile's module digest
                continue
            addr, n = line.split()
            pc, count = int(addr, 16), int(n)
            if pc < 0 or pc % 4 or not 1 <= count <= 64 or pc + 4 * count > args.size:
                parser.error(f'invalid block at {path} line {i + 1}')
            existing[pc] = count
    additions = plan(words, hits, existing, args.minimum, args.limit)
    for pc, count in sorted(additions.items()):
        print(f'{pc:06x} {count}')


if __name__ == '__main__':
    main()
