"""Exercise the host shader converter with synthetic inputs and an argv-only compiler fixture."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

exe = Path(sys.argv[1]).resolve()


def run(want, *args):
    result = subprocess.run([exe, *args], capture_output=True, text=True, timeout=20)
    if result.returncode != want:
        raise AssertionError((args, result.returncode, result.stderr, result.stdout))


def checksum(data):
    value = 14695981039346656037
    for b in data:
        value = ((value ^ b) * 1099511628211) & 0xffffffffffffffff
    return value


with tempfile.TemporaryDirectory(prefix="nx user's ") as folder:
    root = Path(folder)
    shader = root / 'sample.vert.glsl'
    spv, out = root / 'spv', root / 'dksh'
    compiler = root / 'mock compiler'
    compiler.write_text("#!/bin/sh\nset -eu\nprintf 'DKSH0123456789abcdef' > \"$4\"\n")
    compiler.chmod(0o700)
    run(2, '--hash', root)
    run(1, '--hash', root, out)
    shader.write_text('invalid shader')
    run(1, '--glsl', root, spv, out, compiler)
    shader.write_text('#version 450\nvoid main(){gl_Position=vec4(0,0,0,1);}')
    run(0, '--glsl', root, spv, out, compiler)
    words = (spv / 'sample.spv').read_bytes()
    data = struct.pack('<I', len(words) // 4) + words + bytes(12)
    raw = struct.pack('<IIQQQQ', 0x54535357, 1, 1, 0, len(data), checksum(data)) + data
    stage = root / 'st' / ('0' * 31 + '1.nwst')
    stage.parent.mkdir()
    stage.write_bytes(raw)
    run(0, '--hash', root, out, compiler)
    run(1, '--hash', root, out, '/usr/bin/false')
    if shutil.which('zstd'):
        packed = subprocess.run(['zstd', '-qc'], input=raw, capture_output=True, check=True).stdout
        stage.write_bytes(struct.pack('<4sIIIQ', b'NWZ1', 1, 0, 0, len(raw)) + packed)
        run(0, '--hash', root, out, compiler)
    stage.write_bytes(raw[:-1] + b'X')
    run(1, '--hash', root, out, compiler)
