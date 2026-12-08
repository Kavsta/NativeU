#!/usr/bin/env python3
"""Read a Cemu transferable shader cache (<title>_shaders.bin) and Vulkan pipeline cache (<title>_vkpipeline.bin).

  cemu_cache.py info    --cemu-src DIR SHADERS.bin [PIPELINES.bin]
  cemu_cache.py export  --cemu-src DIR SHADERS.bin [PIPELINES.bin] --out ENTRIES.nwce

Both files are Cemu "FileCache" containers (magic 0x8371b696, a file table of {name1, name2, offset, size, flags}
records, zlib-compressed entries when flag bit 0 is set). Shader entries (name1 = shader base hash with the type in
bits 61-63, name2 = aux hash) hold the type, the hashes, the GPU register state of the draw that built the shader
and the programs (vertex: fetch + vertex program; geometry: copy + geometry program; pixel: pixel program). Pipeline
entries hold the vertex / geometry / pixel shader hashes and the full register state of the draw that built the
pipeline. Register states are a fixed list of register ranges (Cemu's g_gpuRegSerializerMapping_v1, 1854 words),
zero-run compressed, then zstd-compressed with a dictionary; programs are zstd-compressed with a second dictionary.

The two dictionaries and the register range list are Cemu data (MPL-2.0). They are not copied into this repository:
--cemu-src names a Cemu source checkout, and the tool reads them from
src/Cafe/HW/Latte/Common/{RegisterSerializer,ShaderSerializer}.cpp at run time. Decompression needs Python 3.14+
(compression.zstd).

The export file (.nwce, read by nwiiu_pipeline_merge cemu-*) holds the programs (game-derived) and is LOCAL data:
never commit or share it. Layout, little endian: "NWCE0001", u32 entry count; per entry: u8 kind (0 vertex,
1 geometry, 2 pixel, 3 pipeline), u64 base, u64 aux, u8 present mask (pipeline: 1 vs, 2 gs, 4 ps) + 3 x (u64 base,
u64 aux), u32 register count + (u32 address, u32 value) pairs (every register Cemu stores, zeros included, ascending), u32 program
count + per program (u8 role: 0 fetch, 1 vertex, 2 geometry copy, 3 geometry, 4 pixel; u32 size; bytes), u8 flag
(vertex / pixel: uses a geometry shader; geometry: 0), u16 vs ring parameter count (geometry only, else 0).
"""
import argparse
import os
import re
import struct
import sys
import zlib

FILECACHE_MAGIC_V2 = 0x8371B695
FILECACHE_MAGIC_V3 = 0x8371B696
FILETABLE_NAME1 = 0xEFEFEFEFEFEFEFEF
FILETABLE_NAME2 = 0xFEFEFEFEFEFEFEFE
KIND_VS, KIND_GS, KIND_PS, KIND_PIPELINE = 0, 1, 2, 3
ROLE_FETCH, ROLE_VS, ROLE_GS_COPY, ROLE_GS, ROLE_PS = 0, 1, 2, 3, 4
KIND_NAMES = {KIND_VS: "vertex", KIND_GS: "geometry", KIND_PS: "pixel", KIND_PIPELINE: "pipeline"}
MAX_PROGRAM = 128 * 1024 * 1024


class CacheError(ValueError):
    pass


# ---------------------------------------------------------------- Cemu data from a source checkout
def _c_byte_array(text, name):
    """The bytes of `const uint8 <name>[...] = { 0x.., ... };` in a C++ source text."""
    m = re.search(r"\b%s\s*\[[^\]]*\]\s*=[^{]*\{" % re.escape(name), text)
    if not m:
        raise CacheError("array %s not found" % name)
    end = text.index("}", m.end())
    return bytes(int(v, 16) for v in re.findall(r"0x([0-9A-Fa-f]{1,2})\b", text[m.end():end]))


def _c_reg_mapping(text):
    m = re.search(r"g_gpuRegSerializerMapping_v1\s*\[\s*\]\s*=\s*\{", text)
    if not m:
        raise CacheError("g_gpuRegSerializerMapping_v1 not found")
    end = text.index("};", m.end())
    body = re.sub(r"//[^\n]*", "", text[m.end():end])
    ranges = [(int(a, 16), int(n, 16)) for a, n in re.findall(r"\{\s*0x([0-9A-Fa-f]+)\s*,\s*0x([0-9A-Fa-f]+)\s*\}", body)]
    if not ranges:
        raise CacheError("empty register mapping")
    return ranges


class CemuData:
    """Register ranges + the decompressed register / shader dictionaries (raw bytes)."""

    def __init__(self, reg_ranges, reg_dict, shader_dict):
        self.reg_ranges = list(reg_ranges)
        self.reg_count = sum(n for _, n in self.reg_ranges)
        self.reg_dict = reg_dict
        self.shader_dict = shader_dict

    @classmethod
    def from_source(cls, cemu_src):
        base = os.path.join(cemu_src, "src", "Cafe", "HW", "Latte", "Common")
        if not os.path.isdir(base):
            base = os.path.join(cemu_src, "Cafe", "HW", "Latte", "Common")  # the src/ dir itself
        with open(os.path.join(base, "RegisterSerializer.cpp"), encoding="utf-8", errors="replace") as f:
            reg_text = f.read()
        with open(os.path.join(base, "ShaderSerializer.cpp"), encoding="utf-8", errors="replace") as f:
            shader_text = f.read()
        zstd = _zstd()
        return cls(_c_reg_mapping(reg_text), zstd.decompress(_c_byte_array(reg_text, "s_regDataDict")),
                   zstd.decompress(_c_byte_array(shader_text, "s_shaderDict")))


def _zstd():
    try:
        from compression import zstd  # Python 3.14+
    except ImportError as error:
        raise CacheError("zstd decompression needs Python 3.14+ (compression.zstd)") from error
    return zstd


# ---------------------------------------------------------------- the FileCache container
def read_filecache(data):
    """[(name1, name2, payload bytes)] of a Cemu FileCache (V2 or V3), file table entry excluded, in file order."""
    if len(data) < 28:
        raise CacheError("truncated FileCache header")
    magic, extra = struct.unpack_from("<II", data, 0)
    if magic not in (FILECACHE_MAGIC_V2, FILECACHE_MAGIC_V3):
        raise CacheError("not a Cemu FileCache (magic %08x)" % magic)
    data_offset, table_offset, table_size = struct.unpack_from("<QQI", data, 8)
    if table_size % 32 or data_offset + table_offset + table_size > len(data):
        raise CacheError("bad file table")
    out = []
    at = data_offset + table_offset
    for i in range(table_size // 32):
        name1, name2, offset, size, flags = struct.unpack_from("<QQQIB", data, at + i * 32)
        if (name1, name2) == (FILETABLE_NAME1, FILETABLE_NAME2) or (name1 == 0 and name2 == 0):
            continue
        start = data_offset + offset
        if start + size > len(data):
            raise CacheError("entry %d outside the file" % i)
        payload = data[start:start + size]
        if flags & 1 and magic == FILECACHE_MAGIC_V3:
            if size < 4:
                raise CacheError("truncated compressed entry")
            want = struct.unpack_from(">I", payload, 0)[0]
            payload = zlib.decompress(payload[4:])
            if len(payload) != want:
                raise CacheError("compressed entry size mismatch")
        out.append((name1, name2, payload))
    return out, extra


class Reader:
    def __init__(self, data):
        self.data, self.at = data, 0

    def take(self, n):
        if self.at + n > len(self.data):
            raise CacheError("truncated entry")
        v = self.data[self.at:self.at + n]
        self.at += n
        return v

    def u8(self):
        return self.take(1)[0]

    def be(self, fmt):
        size = struct.calcsize(">" + fmt)
        return struct.unpack(">" + fmt, self.take(size))[0]

    def done(self):
        return self.at == len(self.data)


# ---------------------------------------------------------------- register state / programs
def uncompress_zeros(data, count):
    """Cemu _UncompressZeros: bytes 0x80|n = n zero words, n (1..127) = n big-endian words follow."""
    words, at = [], 0
    while len(words) < count:
        if at >= len(data):
            raise CacheError("truncated register run")
        pattern = data[at]
        at += 1
        n = pattern & 0x7F
        if n == 0 or len(words) + n > count:
            raise CacheError("bad register run")
        if pattern & 0x80:
            words.extend([0] * n)
        else:
            if at + 4 * n > len(data):
                raise CacheError("truncated register words")
            words.extend(struct.unpack_from(">%dI" % n, data, at))
            at += 4 * n
    if at != len(data):
        raise CacheError("trailing register data")
    return words


def compress_zeros(words):
    """Cemu _CompressZeros (the writer; used by the tests to build synthetic caches)."""
    out, i, zeros = bytearray(), 0, 0
    while i < len(words):
        if words[i] == 0:
            zeros += 1
            if zeros == 0x7F:
                out.append(0x80 | zeros)
                zeros = 0
            i += 1
            continue
        if zeros:
            out.append(0x80 | zeros)
            zeros = 0
        j = i + 1
        end = min(i + 0x7F, len(words))
        while j < end and words[j] != 0:
            j += 1
        out.append(j - i)
        out += struct.pack(">%dI" % (j - i), *words[i:j])
        i = j
    if zeros:
        out.append(0x80 | zeros)
    return bytes(out)


def _decompress(blob, dictionary, limit):
    zstd = _zstd()
    try:
        out = zstd.decompress(blob, zstd_dict=zstd.ZstdDict(dictionary, is_raw=not dictionary[:4] == b"\x37\xa4\x30\xec"))
    except zstd.ZstdError as error:
        raise CacheError("zstd: %s" % error) from error
    if len(out) > limit:
        raise CacheError("decompressed data too large")
    return out


def read_registers(r, cemu):
    """{address: value} of one serialized register state (every register in Cemu's ranges, zeros included)."""
    if r.u8() != 1:
        raise CacheError("unknown register state version")
    size = r.be("H")
    words = uncompress_zeros(_decompress(r.take(size), cemu.reg_dict, 8 * 1024), cemu.reg_count)
    regs, k = {}, 0
    for addr, n in cemu.reg_ranges:
        for i in range(n):
            regs[addr + i] = words[k]  # zeros too: "captured and zero" differs from "not captured"
            k += 1
    return regs


def read_program(r, cemu):
    if r.u8() != 1:
        raise CacheError("unknown program version")
    size, packed = r.be("I"), r.be("I")
    if not 0 < size < MAX_PROGRAM or not 0 < packed < MAX_PROGRAM:
        raise CacheError("bad program size")
    out = _decompress(r.take(packed), cemu.shader_dict, size)
    if len(out) != size:
        raise CacheError("program size mismatch")
    return out


class Entry:
    def __init__(self, kind, base, aux):
        self.kind, self.base, self.aux = kind, base, aux
        self.regs = {}
        self.programs = []  # (role, bytes)
        self.flag = 0
        self.ring = 0
        self.links = [None, None, None]  # pipeline: (base, aux) of vs / gs / ps

    def program(self, role):
        for r, data in self.programs:
            if r == role:
                return data
        return None


def parse_shader_entry(payload, cemu):
    r = Reader(payload)
    version_type = r.u8()
    version, kind = version_type & 0xF, version_type >> 4
    if version != 1 or kind not in (KIND_VS, KIND_GS, KIND_PS):
        raise CacheError("unknown shader entry %02x" % version_type)
    e = Entry(kind, r.be("Q"), r.be("Q"))
    if kind == KIND_GS:
        e.ring = r.be("H")
    else:
        e.flag = r.u8()
    e.regs = read_registers(r, cemu)
    if kind == KIND_VS:
        e.programs = [(ROLE_FETCH, read_program(r, cemu)), (ROLE_VS, read_program(r, cemu))]
    elif kind == KIND_GS:
        e.programs = [(ROLE_GS_COPY, read_program(r, cemu)), (ROLE_GS, read_program(r, cemu))]
    else:
        e.programs = [(ROLE_PS, read_program(r, cemu))]
    if not r.done():
        raise CacheError("trailing shader entry data")
    return e


def parse_pipeline_entry(payload, cemu):
    r = Reader(payload)
    if r.u8() != 1:
        raise CacheError("unknown pipeline entry version")
    mask = r.u8()
    e = Entry(KIND_PIPELINE, 0, 0)
    for bit in range(3):
        if mask & (1 << bit):
            e.links[bit] = (r.be("Q"), r.be("Q"))
    e.regs = read_registers(r, cemu)
    if not r.done():
        raise CacheError("trailing pipeline entry data")
    return e


def read_caches(cemu, shaders_file, pipelines_file=None):
    """(entries, damaged): every readable shader and pipeline entry; damaged = how many were skipped."""
    entries, damaged = [], 0
    for path, parse in ((shaders_file, parse_shader_entry), (pipelines_file, parse_pipeline_entry)):
        if not path:
            continue
        with open(path, "rb") as f:
            files, _ = read_filecache(f.read())
        for _, _, payload in files:
            try:
                entries.append(parse(payload, cemu))
            except CacheError:
                damaged += 1
    return entries, damaged


# ---------------------------------------------------------------- export
def write_entries(entries):
    out = bytearray(b"NWCE0001")
    out += struct.pack("<I", len(entries))
    for e in entries:
        out += struct.pack("<BQQ", e.kind, e.base, e.aux)
        mask = sum(1 << i for i, link in enumerate(e.links) if link)
        out += struct.pack("<B", mask)
        for link in e.links:
            out += struct.pack("<QQ", *(link or (0, 0)))
        regs = sorted(e.regs.items())
        out += struct.pack("<I", len(regs))
        for a, v in regs:
            out += struct.pack("<II", a, v)
        out += struct.pack("<I", len(e.programs))
        for role, data in e.programs:
            out += struct.pack("<BI", role, len(data)) + data
        out += struct.pack("<BH", e.flag, e.ring)
    return bytes(out)


def read_entries(data):
    if data[:8] != b"NWCE0001":
        raise CacheError("not an NWCE file")
    r = Reader(data)
    r.take(8)
    count = struct.unpack("<I", r.take(4))[0]
    entries = []
    for _ in range(count):
        kind, base, aux = struct.unpack("<BQQ", r.take(17))
        e = Entry(kind, base, aux)
        mask = r.take(1)[0]
        for i in range(3):
            link = struct.unpack("<QQ", r.take(16))
            e.links[i] = link if mask & (1 << i) else None
        n = struct.unpack("<I", r.take(4))[0]
        for _ in range(n):
            a, v = struct.unpack("<II", r.take(8))
            e.regs[a] = v
        n = struct.unpack("<I", r.take(4))[0]
        for _ in range(n):
            role, size = struct.unpack("<BI", r.take(5))
            e.programs.append((role, r.take(size)))
        e.flag, e.ring = struct.unpack("<BH", r.take(3))
        entries.append(e)
    if not r.done():
        raise CacheError("trailing NWCE data")
    return entries


def summary(entries, damaged):
    shaders = {k: [e for e in entries if e.kind == k] for k in KIND_NAMES}
    linked = 0
    known = {(e.kind, e.base, e.aux) for e in entries if e.kind != KIND_PIPELINE}
    for p in shaders[KIND_PIPELINE]:
        if all(link is None or (kind, link[0], link[1]) in known
               for kind, link in zip((KIND_VS, KIND_GS, KIND_PS), p.links)):
            linked += 1
    lines = ["entries: vertex %d geometry %d pixel %d pipelines %d (all shaders present: %d) damaged %d" % (
        len(shaders[KIND_VS]), len(shaders[KIND_GS]), len(shaders[KIND_PS]), len(shaders[KIND_PIPELINE]),
        linked, damaged)]
    programs = {KIND_VS: set(), KIND_PS: set(), KIND_GS: set()}
    for k in programs:
        for e in shaders[k]:
            programs[k].add(e.program(ROLE_VS if k == KIND_VS else ROLE_PS if k == KIND_PS else ROLE_GS))
    lines.append("distinct programs: vertex %d geometry %d pixel %d" % (
        len(programs[KIND_VS]), len(programs[KIND_GS]), len(programs[KIND_PS])))
    return "\n".join(lines)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("command", choices=("info", "export"))
    p.add_argument("--cemu-src", required=True, help="Cemu source checkout (dictionaries + register ranges)")
    p.add_argument("shaders")
    p.add_argument("pipelines", nargs="?")
    p.add_argument("--out")
    a = p.parse_args(argv)
    try:
        cemu = CemuData.from_source(a.cemu_src)
        entries, damaged = read_caches(cemu, a.shaders, a.pipelines)
    except (OSError, CacheError) as error:
        print("cemu_cache: %s" % error, file=sys.stderr)
        return 2
    print(summary(entries, damaged))
    if a.command == "export":
        if not a.out:
            print("cemu_cache: export needs --out", file=sys.stderr)
            return 2
        tmp = a.out + ".new"
        with open(tmp, "wb") as f:
            f.write(write_entries(entries))
        os.replace(tmp, a.out)
        print("wrote %s (%d entries)" % (a.out, len(entries)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
