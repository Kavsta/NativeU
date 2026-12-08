#!/usr/bin/env python3
# Unit test for tools/cemu_cache.py on a synthetic Cemu cache + a synthetic "Cemu source" (own register ranges and
# dictionaries, no Cemu data, no game data). The zstd parts need Python 3.14+ (compression.zstd); older Pythons run
# the container / zero-run parts only.
import os, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import cemu_cache as cc  # noqa: E402

fails = 0


def expect(cond, what):
    global fails
    if not cond:
        fails += 1
        print("FAIL:", what)


# ---- zero-run coding (Cemu _CompressZeros / _UncompressZeros), no zstd needed
words = [0] * 300 + [1, 2, 3] + [0] * 5 + list(range(1, 200)) + [0]
expect(cc.uncompress_zeros(cc.compress_zeros(words), len(words)) == words, "zero runs round-trip (127-word splits)")
for bad, why in ((b"\x00", "zero count"), (b"\x02\x00\x00\x00\x01", "truncated words"), (b"\x83\x83", "overlong")):
    try:
        cc.uncompress_zeros(bad, 4)
        expect(False, "bad run accepted: " + why)
    except cc.CacheError:
        pass


def filecache(entries, compress_second=False):
    """A FileCache V3: 128-byte header area, entries, then the file table (entry 0 = the table itself)."""
    data_offset = 128
    body = bytearray()
    table = []
    for i, (n1, n2, payload) in enumerate(entries):
        flags = 0
        if compress_second and i == 1:
            payload = struct.pack(">I", len(payload)) + zlib.compress(payload)
            flags = 1
        table.append((n1, n2, len(body), len(payload), flags))
        body += payload
    table_offset = len(body)
    rows = [(cc.FILETABLE_NAME1, cc.FILETABLE_NAME2, table_offset, 32 * (len(table) + 2), 0)] + table + [(0, 0, 0, 0, 0)]
    tbl = b"".join(struct.pack("<QQQIB3x", *r) for r in rows)
    head = struct.pack("<IIQQI", cc.FILECACHE_MAGIC_V3, 0x1234, data_offset, table_offset, len(tbl))
    return head + b"\0" * (data_offset - len(head)) + bytes(body) + tbl


files, _ = cc.read_filecache(filecache([(1, 2, b"abc"), (3, 4, b"hello world" * 3)], compress_second=True))
expect([(f[0], f[1], f[2]) for f in files] == [(1, 2, b"abc"), (3, 4, b"hello world" * 3)],
       "file table entries read in order, zlib entry inflated, table + free entries skipped")
try:
    cc.read_filecache(b"\0" * 64)
    expect(False, "a non-FileCache was accepted")
except cc.CacheError:
    pass

try:
    from compression import zstd
except ImportError:
    zstd = None
    print("cemu_cache_test: no compression.zstd (Python < 3.14): zstd parts skipped")

if zstd is not None:
    reg_dict_raw = bytes(range(256)) * 8
    shader_dict_raw = b"latte microcode dictionary " * 64

    def c_array(name, data):
        rows = ", ".join("0x%02X" % b for b in data)
        return "const uint8 %s[0x%X] = // test\n{\n\t%s\n};\n" % (name, len(data), rows)

    reg_src = ("GPURegSerializerMapping g_gpuRegSerializerMapping_v1[] =\n{\n\t// test ranges\n"
               "\t{0xA000, 0x4},\n\t{0xA010, 0x2}, // comment\n};\n" + c_array("s_regDataDict", zstd.compress(reg_dict_raw)))
    shader_src = c_array("s_shaderDict", zstd.compress(shader_dict_raw))

    def regstate(values):
        blob = zstd.compress(cc.compress_zeros(values), zstd_dict=zstd.ZstdDict(reg_dict_raw, is_raw=True))
        return struct.pack(">BH", 1, len(blob)) + blob

    def program(data):
        blob = zstd.compress(data, zstd_dict=zstd.ZstdDict(shader_dict_raw, is_raw=True))
        return struct.pack(">BII", 1, len(data), len(blob)) + blob

    fetch, vsprog, psprog = b"\x02\0\0\0" * 8, bytes(range(64)), bytes(range(64, 160))
    vs = struct.pack(">BQQB", 0x01, 0x1111, 0x2222, 0) + regstate([5, 0, 0, 7, 0, 9]) + program(fetch) + program(vsprog)
    ps = struct.pack(">BQQB", 0x21, 0x3333, 0x4444, 1) + regstate([0, 0, 0, 0, 0, 1]) + program(psprog)
    pl = struct.pack(">BB", 1, 5) + struct.pack(">QQ", 0x1111, 0x2222) + struct.pack(">QQ", 0x3333, 0x4444) + \
        regstate([1, 2, 3, 4, 5, 6])
    with tempfile.TemporaryDirectory() as d:
        common = os.path.join(d, "cemu", "src", "Cafe", "HW", "Latte", "Common")
        os.makedirs(common)
        open(os.path.join(common, "RegisterSerializer.cpp"), "w").write(reg_src)
        open(os.path.join(common, "ShaderSerializer.cpp"), "w").write(shader_src)
        shaders = os.path.join(d, "t_shaders.bin")
        pipes = os.path.join(d, "t_vkpipeline.bin")
        open(shaders, "wb").write(filecache([(0x1111, 0x2222, vs), (0x3333 | (2 << 61), 0x4444, ps),
                                             (9, 9, b"\x05garbage")]))
        open(pipes, "wb").write(filecache([(7, 8, pl)]))
        cemu = cc.CemuData.from_source(os.path.join(d, "cemu"))
        expect(cemu.reg_ranges == [(0xA000, 4), (0xA010, 2)] and cemu.reg_count == 6, "register ranges parsed")
        expect(cemu.reg_dict == reg_dict_raw and cemu.shader_dict == shader_dict_raw, "dictionaries decompressed")
        entries, damaged = cc.read_caches(cemu, shaders, pipes)
        expect(damaged == 1 and len(entries) == 3, "two shaders + one pipeline read, the damaged entry counted")
        v = [e for e in entries if e.kind == cc.KIND_VS][0]
        expect(v.base == 0x1111 and v.aux == 0x2222 and v.flag == 0, "vertex hashes + flag")
        expect(v.regs == {0xA000: 5, 0xA001: 0, 0xA002: 0, 0xA003: 7, 0xA010: 0, 0xA011: 9},
               "registers mapped onto the ranges, zeros kept")
        expect(v.program(cc.ROLE_FETCH) == fetch and v.program(cc.ROLE_VS) == vsprog, "fetch + vertex programs")
        p = [e for e in entries if e.kind == cc.KIND_PS][0]
        expect(p.flag == 1 and p.program(cc.ROLE_PS) == psprog, "pixel entry")
        pipe = [e for e in entries if e.kind == cc.KIND_PIPELINE][0]
        expect(pipe.links == [(0x1111, 0x2222), None, (0x3333, 0x4444)] and pipe.regs[0xA011] == 6, "pipeline links + regs")
        expect("pipelines 1 (all shaders present: 1) damaged 1" in cc.summary(entries, damaged), "summary counts links")
        # export round trip through the CLI
        out = os.path.join(d, "t.nwce")
        r = subprocess.run([sys.executable, "-I", os.path.join(os.path.dirname(HERE), "cemu_cache.py"), "export",
                            "--cemu-src", os.path.join(d, "cemu"), shaders, pipes, "--out", out],
                           capture_output=True, text=True)
        expect(r.returncode == 0 and os.path.exists(out), "export CLI: " + r.stderr)
        back = cc.read_entries(open(out, "rb").read())
        expect([(e.kind, e.base, e.aux, e.regs, e.programs, e.links, e.flag) for e in back] ==
               [(e.kind, e.base, e.aux, e.regs, e.programs, [tuple(l) if l else None for l in e.links], e.flag)
                for e in entries], "NWCE round trip")
        bad = subprocess.run([sys.executable, "-I", os.path.join(os.path.dirname(HERE), "cemu_cache.py"), "info",
                              "--cemu-src", d, shaders], capture_output=True, text=True)
        expect(bad.returncode == 2, "a directory without Cemu sources is refused")

print("cemu_cache_test: %s" % ("FAIL (%d)" % fails if fails else "ok"))
sys.exit(1 if fails else 0)
