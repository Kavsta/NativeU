"""Protect the last stereo PCM slot in the matching EU generated unit."""
import hashlib
import os
from pathlib import Path
import sys
import tempfile

OUTPUT = "194c7ea221cb15d4ec249bbd832a4d5f8ee9322f77f6a43b0dc737f5ec3552ee"
BASE='c34da4bacf1b77b1d0cd7497966dd9f7c70ec1a2fead8bfaebf70f9c31f6ef11'
# Both generators emit the same final flush function. Pin each entire unit.
OUTPUTS = {
    BASE: OUTPUT,
    "73537eab09b4dc1be3093f1d525e918707b04b6339cc25e3f79048485da4cbd9":
        "85a1d76cebbd82bbf29959dd1ed69aaaa2ea0916f817a6925632317fde667ef6",
}

def patch(s):
    expected = OUTPUTS.get(hashlib.sha256(s.encode()).hexdigest())
    if expected is None: raise ValueError('wrong generated input')
    a=s.index('void f_02434E40(')
    b=s.index('\n}',a)
    body=s[a:b]
    point='    r5 = ld32(r30 + 0x000000B0u); /* 0243501C: 80BE00B0 */'
    assert body.count(point)==1 and body.index('02435018:')<body.index(point)<body.index('f_0267D304(c)')
    # The final flush takes the same guest wait path as an occupied regular
    # packet. Keep the register synchronization of the final call site, which
    # is also reachable with a zero-sized batch (before r1 is spilled).
    call,=[line.split(' /*')[0] for line in body.splitlines() if 'f_0267D304(c);' in line]
    call=call.replace('0x0243505Cu','0x0243501Cu').replace('f_0267D304(c);','f_02434C2C(c);')
    assert 'c->r[1] = r1;' in call and 'r30' in call
    guard="""    // Final stereo flush can follow a full last batch. Never write
    // unconsumed PCM or publish a new timestamp to an occupied slot.
    for (;;) {
        if (ld8(r30 + 0xb5u)) goto L_024351B8;
        const uint32_t audio_ring = ld32(r30 + 0xb0u);
        const uint32_t audio_slot = ld16(audio_ring + 0x54u);
        if (!ld8(audio_ring + 0x5cu + 8u*audio_slot)) break;
        r3 = r30;
        r4 = 1u;
    """+call+"""
        PPC_LOOP();
    }
"""
    output = s.replace(point, guard + point).encode()
    if hashlib.sha256(output).hexdigest() != expected:
        raise ValueError('unexpected patched unit')
    return output


def apply(path):
    if path.is_symlink() or not path.is_file():
        raise ValueError("Expected a regular generated file")
    original = path.read_bytes()
    if hashlib.sha256(original).hexdigest() in OUTPUTS.values():
        return
    result = patch(original.decode())
    with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
        new = Path(tmp) / path.name
        new.write_bytes(result)
        new.chmod(path.stat().st_mode & 0o777)
        if path.is_symlink() or path.read_bytes() != original:
            raise ValueError("Generated input changed")
        os.replace(new, path)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Pass the path of generated code_036.c")
    apply(Path(sys.argv[1]))
