#!/usr/bin/env python3
"""shader_cemu_convert_test: synthetic .nwce parse + the depth-bound rule (no game data)."""
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import shader_cemu_convert as C  # noqa: E402
import shader_template_convert as S  # noqa: E402

fails = 0


def expect(ok, msg):
    global fails
    if not ok:
        fails += 1
        print('FAIL: ' + msg)


def entry(kind, base, aux, mask, refs, regs, progs):
    out = bytes([kind]) + struct.pack('<QQ', base, aux) + bytes([mask])
    for r in refs:
        out += struct.pack('<QQ', *r)
    out += struct.pack('<I', len(regs)) + b''.join(struct.pack('<II', a, v) for a, v in sorted(regs.items()))
    out += struct.pack('<I', len(progs)) + b''.join(bytes([role]) + struct.pack('<I', len(b)) + b for role, b in progs)
    return out + bytes([0]) + struct.pack('<H', 0)


nz = (0, 0)
blob = b'NWCE0001' + struct.pack('<I', 3)
blob += entry(0, 1, 2, 0, [nz, nz, nz], {0xA205: 1}, [(C.ROLE_FETCH, b'\xaa' * 16), (C.ROLE_VS, b'\xbb' * 32)])
blob += entry(2, 3, 4, 0, [nz, nz, nz], {}, [(C.ROLE_PS, b'\xcc' * 24)])
blob += entry(3, 9, 9, 5, [(1, 2), nz, (3, 4)], {0xA200: 0x36, 0xA004: 0x20006}, [])
with tempfile.NamedTemporaryFile(suffix='.nwce', delete=False) as f:
    f.write(blob)
shaders, pipes = C.read_nwce(f.name)
os.unlink(f.name)
expect(len(shaders) == 2 and len(pipes) == 1, 'entry counts')
expect(shaders[(0, 1, 2)]['programs'][C.ROLE_VS] == b'\xbb' * 32 and shaders[(0, 1, 2)]['programs'][C.ROLE_FETCH] == b'\xaa' * 16, 'vertex programs')
expect(shaders[(2, 3, 4)]['programs'][C.ROLE_PS] == b'\xcc' * 24, 'pixel program')
expect(pipes[0]['vs'] == (1, 2) and pipes[0]['ps'] == (3, 4) and pipes[0]['regs'][0xA200] == 0x36, 'pipeline refs + regs')
# depth bound: Cemu stores no base addresses; DB_DEPTH_INFO.FORMAT != 0 means a depth buffer is bound
regs = {S.R_DB_DEPTH_CONTROL: 0x36, S.R_PA_SU_SC_MODE: 0x2, S.R_DB_STENCILREFMASK: 0xFFFF00}
with_depth = {**regs, S.R_DB_DEPTH_BASE: 1}
expect(S.raster_word(with_depth, 0xF, True) != S.raster_word(regs, 0xF, False), 'depth bound changes the raster word')
if fails:
    sys.exit(1)
print('shader_cemu_convert_test: ok')
