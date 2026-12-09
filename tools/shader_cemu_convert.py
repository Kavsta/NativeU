#!/usr/bin/env python3
"""shader_cemu_convert: a Cemu transferable cache export (.nwce, see cemu_cache.py) -> our pipeline records.

  shader_cemu_convert.py measure --nwce X.nwce --corpus CORPUS.raw --cache OURS_CACHE...   recall / precision vs our journals
  shader_cemu_convert.py convert --nwce X.nwce --corpus CORPUS.raw --out-cache NEWDIR      src blobs + journal (like the template converter)

A Cemu pipeline entry names a vertex and a pixel shader (programs + fetch shader bytes in the shader entries) and carries
the full register state of the draw that built it. The record fields come from those registers exactly like the template
converter's draw_fields; the shader struct words (our translator input) come from the NW7R corpus of the game dump by the
program hash. Re-uses the field mirrors of shader_template_convert (imported). Game-derived output: LOCAL only.
"""
import argparse
import collections
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shader_template_convert as S  # noqa: E402

ROLE_FETCH, ROLE_VS, ROLE_PS = 0, 1, 4
R_DB_DEPTH_INFO = 0xA004


def read_nwce(path):
    """-> (shaders {(kind, base, aux): {'regs', 'programs': {role: bytes}}}, pipelines [{'vs','ps','regs'}])"""
    d = open(path, 'rb').read()
    if d[:8] != b'NWCE0001':
        raise ValueError('%s: not an NWCE0001 export' % path)
    n = struct.unpack_from('<I', d, 8)[0]
    pos = 12
    shaders, pipes = {}, []
    for _ in range(n):
        kind = d[pos]
        base, aux = struct.unpack_from('<QQ', d, pos + 1)
        pos += 17
        mask = d[pos]
        pos += 1
        refs = []
        for _i in range(3):
            refs.append(struct.unpack_from('<QQ', d, pos))
            pos += 16
        nreg = struct.unpack_from('<I', d, pos)[0]
        pos += 4
        regs = {}
        for _i in range(nreg):
            a, v = struct.unpack_from('<II', d, pos)
            regs[a] = v
            pos += 8
        nprog = struct.unpack_from('<I', d, pos)[0]
        pos += 4
        progs = {}
        for _i in range(nprog):
            role = d[pos]
            size = struct.unpack_from('<I', d, pos + 1)[0]
            progs[role] = d[pos + 5:pos + 5 + size]
            pos += 5 + size
        pos += 1 + 2  # flag, vs ring parameter count
        if kind == 3:
            pipes.append({'vs': refs[0] if mask & 1 else None, 'ps': refs[2] if mask & 4 else None, 'regs': regs})
        else:
            shaders[(kind, base, aux)] = {'regs': regs, 'programs': progs}
    return shaders, pipes


def canonical_fetch(fetch):
    """The fetch microcode as OUR GX2InitFetchShaderEx encoder lays it out for the attribute streams of a game-built
    fetch shader (Cemu keeps the game's own bytes: fetch-size field 0 and no bit 19 in word 2 on titles that build
    the shader themselves, while our identity hashes the encoder output). Same layout parse as vertex_inputs;
    None = not a plain VTX_TC fetch (caller keeps the original bytes)."""
    import struct as st
    if len(fetch) < 16 or len(fetch) % 4:
        return None
    w = st.unpack('<%dI' % (len(fetch) // 4), fetch)
    address, cf = w[0], w[1]
    if address == 0 and (cf >> 23) & 0x7F == 0x14:
        return fetch
    if (cf >> 23) & 0x7F != 3:
        return None
    attribs = []
    for i in range(((cf >> 10) & 7) + (((cf >> 19) & 1) << 3) + 1):
        o = address * 2 + i * 4
        if o + 2 >= len(w) or w[o] & 0x1F != 1:
            return None
        w0, w1, w2 = w[o], w[o + 1], w[o + 2]
        num = (w1 >> 28) & 3
        fmt = (0x800 if num == 2 else 0x100 if num == 1 else 0) | (0x200 if (w1 >> 30) & 1 else 0)
        inst = (w0 >> 5) & 1
        sel = (w0 >> 24) & 3
        mask = 0
        for sh, bit in ((24, 9), (16, 12), (8, 15), (0, 18)):
            mask |= ((w1 >> bit) & 7) << sh
        attribs.append({'location': w1 & 0x7F, 'buffer': ((w0 >> 8) & 0xFF) - 0xA0, 'offset': w2 & 0xFFFF,
                        'format': fmt, 'type': inst, 'divisor': {1: 2, 2: 3, 3: 1}.get(sel, 0) if inst else 0,
                        'mask': mask, 'endian': (w2 >> 16) & 3, 'data_format': (w1 >> 22) & 0x3F})
    for a in attribs:
        if a['data_format'] not in S.DATA_BITS:
            return None
    return S.fetch_program(attribs)


def legacy_pipeline_hash(vs, ps, fetch, cube):
    """wwhd_renderer shader_content_hash with NWIIU_SHADER_MEMO off (Twilight Princess HD profile): one FNV over the cube
    mask, then (struct words, size, program words) of vertex, pixel and fetch shader. vs / ps = (words, program)."""
    h = 1469598103934665603
    h = ((h ^ cube) * 1099511628211) & S.M64

    def mix(v):
        nonlocal h
        h = ((h ^ v) * 1099511628211) & S.M64
    for words, prog in (vs, ps, ([], fetch)):
        for v in words:
            mix(v)
        mix(len(prog))
        for (v,) in struct.iter_unpack('>I', prog[:min(len(prog), 0x10000) // 4 * 4]):
            mix(v)
    return h


class CemuConverter:
    def __init__(self, nwce, programs, hash_mode='memo'):
        self.shaders, self.pipes = read_nwce(nwce)
        self.programs = programs
        self.hash_mode = hash_mode
        self.stats = collections.Counter()

    def records(self):
        out = {}
        for p in self.pipes:
            if p['vs'] is None or p['ps'] is None:
                self.stats['no vs/ps'] += 1
                continue
            sv = self.shaders.get((0, p['vs'][0], p['vs'][1]))
            sp = self.shaders.get((2, p['ps'][0], p['ps'][1]))
            if sv is None or sp is None:
                self.stats['shader entry missing'] += 1
                continue
            vprog, fetch, pprog = sv['programs'].get(ROLE_VS), sv['programs'].get(ROLE_FETCH), sp['programs'].get(ROLE_PS)
            if vprog is None or fetch is None or pprog is None:
                self.stats['program missing'] += 1
                continue
            dv = self.programs.get('VS', S.their_program_hash(vprog))
            dq = self.programs.get('PS', S.their_program_hash(pprog))
            if dv is None or dq is None:
                self.stats['program not in corpus / ambiguous'] += 1
                continue
            ins = S.vertex_inputs(fetch, dv['words'])
            streams = S.streams_of(ins) if ins is not None else None
            if streams is None:
                self.stats['streams not derivable'] += 1
                continue
            regs = dict(p['regs'])
            # Cemu stores no buffer base addresses (DB_DEPTH_BASE reads 0): a depth buffer is bound when DB_DEPTH_INFO.FORMAT != 0
            regs[S.R_DB_DEPTH_BASE] = 1 if regs.get(R_DB_DEPTH_INFO, 0) & 7 else 0
            f = S.draw_fields(regs)
            if f is None:
                self.stats['both faces culled'] += 1
                continue
            fetch = canonical_fetch(fetch) or fetch
            fs_comp = S.component([], fetch)
            for cube in f['cubes']:
                ph = (legacy_pipeline_hash((dv['words'], dv['program']), (dq['words'], dq['program']), fetch, cube)
                      if self.hash_mode == 'legacy' else S.pipeline_hash(dv['comp'], dq['comp'], fs_comp, cube))
                r = {'pipeline_hash': ph, 'blend': f['blend'],
                     'streams': streams, 'format_pack': f['format_pack'], 'raster_key': f['raster_key'],
                     'mrt_masks': f['mrt_masks'], 'mrt_blend': f['mrt_blend'], 'cube': cube,
                     'src': {'vs_regs': dv['words'], 'ps_regs': dq['words'], 'vs_program': vprog, 'ps_program': pprog,
                             'fetch_program': fetch}}
                out.setdefault(S.identity(r), r)
        return out


def cmd_measure(args):
    progs = S.Programs.from_corpus(args.corpus)
    conv = CemuConverter(args.nwce, progs, args.hash)
    G = conv.records()
    units, _ = S.our_units(args.cache)
    ours = {S.identity(r): (S.their_program_hash(s['vs_program']), S.their_program_hash(s['ps_program'])) for r, s in units}
    print('cemu pipelines %d -> converted identities %d; skipped: %s' % (len(conv.pipes), len(G), dict(conv.stats)))
    pairs_ours = set(ours.values())
    gp = {k: (S.their_program_hash(r['src']['vs_program']), S.their_program_hash(r['src']['ps_program'])) for k, r in G.items()}
    hit = [k for k in ours if k in G]
    judged = [k for k, v in gp.items() if v in pairs_ours]
    good = [k for k in judged if k in ours]
    print('our identities %d: reproduced %d (%.1f %%)' % (len(ours), len(hit), 100.0 * len(hit) / max(1, len(ours))))
    print('converted identities for pairs we harvested %d: equal to ours %d (precision %.1f %%)' % (
        len(judged), len(good), 100.0 * len(good) / max(1, len(judged))))
    print('converted identities for pairs we never harvested: %d' % (len(G) - len(judged)))
    return 0


def cmd_convert(args):
    progs = S.Programs.from_corpus(args.corpus)
    conv = CemuConverter(args.nwce, progs, args.hash)
    G = conv.records()
    out_src = os.path.join(args.out_cache, 'src')
    journal = os.path.join(args.out_cache, 'pipelines2.nwj')
    if os.path.exists(journal):
        print('convert: %s exists; write to a new directory' % journal, file=sys.stderr)
        return 2
    os.makedirs(out_src, exist_ok=True)
    records = []
    for k in sorted(G, key=lambda k: (G[k]['pipeline_hash'], k)):
        r = G[k]
        payload = S.src_payload(r['src'])
        key = (S.fnv64(payload), S.fnv64(payload + struct.pack('<I', r['cube']), 0x84222325CBF29CE4))
        path = os.path.join(out_src, S.key_hex(key) + '.nwsrc')
        if not os.path.exists(path):
            open(path, 'wb').write(S._wrap(S.SRC_MAGIC, key, payload))
            open(path[:-6] + '.nwcm', 'wb').write(S._wrap(S.CUBE_MAGIC, key, struct.pack('<I', r['cube'])))
        records.append(dict({kk: vv for kk, vv in r.items() if kk != 'src'}, key=key))
    open(journal, 'wb').write(S.journal_bytes(records))
    with open(os.path.join(args.out_cache, 'provenance.txt'), 'w') as f:
        f.write('records converted from a Cemu transferable cache export (%s) with tools/shader_cemu_convert.py;\n'
                'the community cache is local data; programs and struct words from the local game dump. Records: %d.\n' % (
                    os.path.basename(args.nwce), len(records)))
    print('convert: %d records -> %s (skipped %s)' % (len(records), args.out_cache, dict(conv.stats)))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('measure')
    p.add_argument('--nwce', required=True)
    p.add_argument('--corpus', required=True)
    p.add_argument('--hash', choices=('memo', 'legacy'), default='memo', help='pipeline hash form: memo (WWHD) or legacy FNV (SHADER_MEMO off, TPHD)')
    p.add_argument('--poly-offset', type=int, choices=(1, 2), default=1, help='NWIIU_POLY_OFFSET mode of the profile')
    p.add_argument('--cache', action='append', required=True)
    p = sub.add_parser('convert')
    p.add_argument('--nwce', required=True)
    p.add_argument('--corpus', required=True)
    p.add_argument('--hash', choices=('memo', 'legacy'), default='memo', help='pipeline hash form: memo (WWHD) or legacy FNV (SHADER_MEMO off, TPHD)')
    p.add_argument('--poly-offset', type=int, choices=(1, 2), default=1, help='NWIIU_POLY_OFFSET mode of the profile')
    p.add_argument('--out-cache', required=True)
    args = ap.parse_args(argv)
    S.POLY_UNITS_MODE = args.poly_offset
    return {'measure': cmd_measure, 'convert': cmd_convert}[args.cmd](args)


if __name__ == '__main__':
    sys.exit(main())
