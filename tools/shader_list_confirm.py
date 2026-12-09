#!/usr/bin/env python3
"""Confirmed-subset tool for pipeline lists (generic, no game content).

A converted / merged pipeline list may carry records our runtime never drew. Runs with
NWIIU_PIPELINE_USE_LOG=1 print one `PIPELINE-USED hash= blend= fmt= raster= mrt= b=` line per distinct
pipeline play asked for (the PipelineKey of a list record). This tool

  used   LOG...                       distinct used keys of the logs (count per log + union)
  report --list L [--base B] LOG...   per log: used keys, in base list, in L only (= confirmed extra records), in neither
  filter --list L --base B --out O LOG...
                                      O = every record of B + the records of L whose key some log used

List files: NWPL header (44 bytes: magic, list/key/format version, gate bits, count, body size, fnv64 of body)
followed by [u32 len][record payload]... (pipeline_list.cpp serialize_list).
"""
import argparse
import re
import struct
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shader_template_convert as stc  # noqa: E402

LIST_MAGIC = 0x4C50574E
HDR = struct.Struct('<5IQQQ')
USED_RE = re.compile(r'PIPELINE-USED hash=([0-9a-f]{16}) blend=([0-9a-f]{8}) fmt=([0-9a-f]{16}) '
                     r'raster=([0-9a-f]{16}) mrt=([0-9a-f]{8}) b=([0-9a-f]{56})')


def read_list(path):
    b = open(path, 'rb').read()
    magic, lv, kv, fv, gates, count, body_size, csum = HDR.unpack_from(b, 0)
    if magic != LIST_MAGIC:
        raise ValueError('%s: not a pipeline list' % path)
    body = b[HDR.size:]
    if len(body) != body_size or stc.fnv64(body) != csum:
        raise ValueError('%s: truncated or checksum mismatch' % path)
    recs, pos = [], 0
    while pos < len(body):
        (n,) = struct.unpack_from('<I', body, pos)
        payload = body[pos + 4:pos + 4 + n]
        recs.append((payload, stc.parse_record_payload(payload)))
        pos += 4 + n
    if len(recs) != count:
        raise ValueError('%s: record count mismatch' % path)
    return (lv, kv, fv, gates), recs


def write_list(path, head, payloads):
    body = b''.join(struct.pack('<I', len(p)) + p for p in payloads)
    lv, kv, fv, gates = head
    open(path, 'wb').write(HDR.pack(LIST_MAGIC, lv, kv, fv, gates, len(payloads), len(body), stc.fnv64(body)) + body)


def rec_key(r):
    """the PipelineKey fields of a record, as the PIPELINE-USED line prints them"""
    return (r['pipeline_hash'], r['blend'], r['format_pack'], r['raster_key'], r['mrt_masks'], tuple(r['mrt_blend']))


def used_keys(path):
    out = set()
    with open(path, errors='replace') as f:
        for line in f:
            m = USED_RE.search(line)
            if m:
                b = m.group(6)
                out.add((int(m.group(1), 16), int(m.group(2), 16), int(m.group(3), 16), int(m.group(4), 16),
                         int(m.group(5), 16), tuple(int(b[i:i + 8], 16) for i in range(0, 56, 8))))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('cmd', choices=['used', 'report', 'filter'])
    ap.add_argument('--list')
    ap.add_argument('--base')
    ap.add_argument('--out')
    ap.add_argument('logs', nargs='+')
    a = ap.parse_args(argv)
    per = {l: used_keys(l) for l in a.logs}
    union = set().union(*per.values())
    if a.cmd == 'used':
        for l, k in per.items():
            print('%s used=%d' % (l, len(k)))
        print('union used=%d' % len(union))
        return 0
    head, recs = read_list(a.list)
    base_keys = set()
    if a.base:
        _, brecs = read_list(a.base)
        base_keys = {rec_key(r) for _, r in brecs}
    list_keys = {rec_key(r) for _, r in recs}
    if a.cmd == 'report':
        for l, k in per.items():
            print('%s used=%d in_base=%d list_only=%d in_neither=%d' % (
                l, len(k), len(k & base_keys), len((k & list_keys) - base_keys), len(k - list_keys - base_keys)))
        print('union used=%d in_base=%d list_only=%d in_neither=%d' % (
            len(union), len(union & base_keys), len((union & list_keys) - base_keys), len(union - list_keys - base_keys)))
        return 0
    if not (a.out and a.base):
        ap.error('filter needs --base and --out')
    bhead, brecs = read_list(a.base)
    keep = {rec_key(r): p for p, r in brecs}
    added = 0
    for p, r in recs:
        k = rec_key(r)
        if k in union and k not in keep:
            keep[k] = p
            added += 1
    write_list(a.out, bhead, list(keep.values()))
    print('wrote %s: %d records (%d base + %d confirmed from %s)' % (a.out, len(keep), len(brecs), added, a.list))
    return 0


if __name__ == '__main__':
    sys.exit(main())
