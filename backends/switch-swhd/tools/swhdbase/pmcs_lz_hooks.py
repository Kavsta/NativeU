"""Opt-in fast loops for verified EU generator outputs. Keep its PPC fallback intact."""
import argparse
import hashlib
from pathlib import Path

UNIT = 'e0ea0a07a03ca4303ed147fcdb3286821637281fcb09a227a0853178b65dc067'

# The fused generator changes other functions in this unit only.
FUSED_UNIT = "6955c25db8c6f4ec9fc7132c035752b1a806b51d682733359efd1a23005be2c8"

def patch(src):
    if hashlib.sha256(src).hexdigest() not in (UNIT, FUSED_UNIT):
        raise ValueError('Unknown EU code_028.c. Regenerate or review the loader ABI.')
    text = src.decode()
    def append(orig, extra):
        nonlocal text
        if text.count(orig) != 1:
            raise ValueError('EU loop marker changed')
        text = text.replace(orig, orig + '\n' + extra)
    append('#include "funcs.h"', 'extern int pmcs_unpack(uint32_t, uint32_t, uint32_t, uint32_t, unsigned);')
    append('    r7 = r3 + r8; /* 0233B7DC: 7CE34214 */',
           '    if (pmcs_unpack(r7, ld32(r28 + 0x228u) - 8u, r3, r31, 1)) goto L_0233B7A0;')
    append('L_0233C76C: ;',
           '    if (pmcs_unpack(r4, r7, r29, r31, 0)) { r29 += r31; r31 = 0; goto L_0233CB44; }')
    return text.encode()

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('unit', type=Path)
    args = parser.parse_args()
    args.unit.write_bytes(patch(args.unit.read_bytes()))
