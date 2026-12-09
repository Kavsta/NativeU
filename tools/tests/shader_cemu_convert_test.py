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
# canonical_fetch: a game-built fetch shader (size field 0, no bit 19 in word 2) -> our GX2InitFetchShaderEx encoder output
att = [{'location': 0, 'buffer': 0, 'offset': 0, 'format': 0x12, 'type': 0, 'divisor': 0, 'mask': 0x00010203, 'endian': 2},
       {'location': 1, 'buffer': 1, 'offset': 4, 'format': 0x01, 'type': 1, 'divisor': 1, 'mask': 0x00010203, 'endian': 2}]
ours = S.fetch_program(att)
words = list(struct.unpack('<%dI' % (len(ours) // 4), ours))
game = list(words)
for i in (4, 8):  # the two attribute records after the clause words
    game[i] &= 0x03FFFFFF  # fetch size field 0
    game[i + 2] &= ~(1 << 19)  # no bit 19
gb = struct.pack('<%dI' % len(game), *game)
expect(gb != ours, 'synthetic game fetch differs from the encoder output')
expect(C.canonical_fetch(gb) == ours, 'canonical_fetch re-encodes a game-built fetch shader to the encoder layout')
expect(C.canonical_fetch(ours) == ours, 'canonical_fetch is idempotent on encoder output')
expect(C.canonical_fetch(b'\x01' * 16) is None, 'canonical_fetch refuses a non-fetch clause')
# legacy pipeline hash (SHADER_MEMO off): FNV over cube, then each stage's struct words + size + big-endian program words
h = C.legacy_pipeline_hash(([1], b'\0\0\0\2'), ([], b''), b'', 0)
ref = 1469598103934665603
for v in (0, 1, 4, 2, 0, 0):
    ref = ((ref ^ v) * 1099511628211) & S.M64
expect(h == ref, 'legacy pipeline hash order')
expect(C.legacy_pipeline_hash(([1], b'\0\0\0\2'), ([], b''), b'', 1) != h, 'cube mask enters the legacy hash')
# poly offset units: mode 2 = the constant in depth-buffer units (24-bit / float depth x1, D16 x256)
pr = {S.R_PA_SU_SC_MODE: 0x800, S.R_POLY_FRONT_OFFSET: S._bits(2.0), S.R_POLY_FRONT_SCALE: S._bits(16.0), S.R_POLY_CLAMP: 0}
S.POLY_UNITS_MODE = 2
expect(S.poly_offset_words({**pr, 0xA004: 3}, 1)[0] == S._bits(2.0), 'mode 2 + 8_24 depth -> x1')
expect(S.poly_offset_words({**pr, 0xA004: 1}, 1)[0] == S._bits(512.0), 'mode 2 + 16-bit depth -> x256')
S.POLY_UNITS_MODE = 1
expect(S.poly_offset_words({**pr, 0xA004: 3}, 1)[0] == S._bits(512.0), 'mode 1 keeps x256')
if fails:
    sys.exit(1)
print('shader_cemu_convert_test: ok')
