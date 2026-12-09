#!/usr/bin/env python3
# Unit test for tools/shader_list_confirm.py on synthetic lists and logs only.
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import shader_list_confirm as slc  # noqa: E402
import shader_template_convert as stc  # noqa: E402

fails = 0


def expect(c, what):
    global fails
    if not c:
        fails += 1
        print("FAIL:", what)


def rec(h, blend=1):
    return {'key': (h, 0), 'pipeline_hash': h, 'blend': blend, 'streams': [(0, 1, 16)], 'format_pack': 0x11,
            'raster_key': 1 << 63, 'mrt_masks': 3, 'mrt_blend': [1, 2, 3, 4, 5, 6, 7]}


def line(r):
    return ("PIPELINE-USED hash=%016x blend=%08x fmt=%016x raster=%016x mrt=%08x b=%s" % (
        r['pipeline_hash'], r['blend'], r['format_pack'], r['raster_key'], r['mrt_masks'],
        ''.join('%08x' % x for x in r['mrt_blend'])))


with tempfile.TemporaryDirectory() as d:
    head = (1, 2, 3, 3)
    base = [rec(10), rec(11)]
    full = base + [rec(20), rec(21), rec(22)]
    bp, fp, out = [os.path.join(d, n) for n in ('base.nwpl', 'full.nwpl', 'out.nwpl')]
    slc.write_list(bp, head, [stc.record_payload(r) for r in base])
    slc.write_list(fp, head, [stc.record_payload(r) for r in full])
    log = os.path.join(d, 'run.log')
    open(log, 'w').write("noise\n" + line(rec(20)) + "\n" + line(rec(10)) + "\n" + line(rec(99)) + "\n" + line(rec(20)) + "\n")
    expect(len(slc.used_keys(log)) == 3, "three distinct used keys, duplicates and noise ignored")
    h, rs = slc.read_list(fp)
    expect(h == head and len(rs) == 5, "list round trip")
    expect(slc.rec_key(rs[2][1]) in slc.used_keys(log), "record 20 key matches its log line")
    expect(slc.main(['filter', '--list', fp, '--base', bp, '--out', out, log]) == 0, "filter runs")
    h2, rs2 = slc.read_list(out)
    got = sorted(r['pipeline_hash'] for _, r in rs2)
    expect(got == [10, 11, 20], "base + the used list-only record, unused 21 22 dropped, unlisted 99 not invented: %s" % got)
    expect(h2 == head, "header kept")
    open(os.path.join(d, 'bad.nwpl'), 'wb').write(open(fp, 'rb').read()[:-3])
    try:
        slc.read_list(os.path.join(d, 'bad.nwpl'))
        expect(False, "truncated list refused")
    except ValueError:
        pass
sys.exit(1 if fails else 0)
