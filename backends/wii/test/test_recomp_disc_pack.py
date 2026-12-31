"""Disc packs: pack_disc.py on made-up extracted discs, and the runtime reading them (disc_pack.c, drive.c)."""
import ctypes.util
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
THIRD_PARTY = HERE.parent / "third_party"
sys.path.insert(0, str(HERE.parent / "recomp/tools"))

import pack_disc  # noqa: E402  (puts the repository's tools/ on the path, for nx_cpak)
import nx_cpak  # noqa: E402

PROGRAM_AT, TABLE_AT = 0x3000, 0x8000


def zstd_prefix():
    """Where libzstd's header and library are, for a build with compressed packs, or None."""
    for prefix in (os.environ.get("ZSTD_PREFIX"), "/opt/homebrew", "/usr/local", "/usr"):
        if prefix and (Path(prefix) / "include/zstd.h").exists() and list((Path(prefix) / "lib").glob("libzstd.*")):
            return Path(prefix)
    return None


def library(name, variable):
    """Where the packer's libzstd / liblz4 is (it loads them with ctypes), or None."""
    for found in (os.environ.get(variable), ctypes.util.find_library(name)):
        if found:
            return found
    for prefix in ("/opt/homebrew", "/usr/local"):
        for path in sorted((Path(prefix) / "lib").glob(f"lib{name}.*dylib")):
            return str(path)
    return None


def write_disc(root, files, game_id=b"TEST01", extras=True):
    """An extracted Wii disc: sys/ with a file table listing `files` (name -> bytes; '/' makes
    folders, nested), files/ holding them, and disc/, ticket.bin, tmd.bin. Returns the disc's
    size (the end of its last file)."""
    system, folder = root / "sys", root / "files"
    system.mkdir(parents=True)
    folder.mkdir(parents=True)
    tree = {}
    for name in files:
        node = tree
        parts = name.split("/")
        for part in parts[:-1]:
            node = node.setdefault(part, {})
        node[parts[-1]] = name
    entries, names = [], bytearray()
    at = [0x20000]
    placed = {}

    def add(node, parent):
        for key in sorted(node, key=lambda k: k.encode("latin-1").lower()):
            name_at = len(names)
            names.extend(key.encode("latin-1") + b"\0")
            if isinstance(node[key], dict):
                me = len(entries)
                entries.append([1, name_at, parent, 0])
                add(node[key], me + 1)
                entries[me][3] = len(entries) + 1  # +1: the root entry before them.
            else:
                data = files[node[key]]
                placed[node[key]] = at[0]
                entries.append([0, name_at, at[0] >> 2, len(data)])
                at[0] = (at[0] + len(data) + 0x7fff) // 0x8000 * 0x8000 + 0x40
    add(tree, 0)
    table = struct.pack(">BBHII", 1, 0, 0, 0, len(entries) + 1)
    for kind, name_at, word, size in entries:
        table += struct.pack(">BBHII", kind, name_at >> 16, name_at & 0xffff, word, size)
    table += bytes(names)
    boot = bytearray(0x440)
    boot[:6] = game_id
    struct.pack_into(">I", boot, 0x18, 0x5d1c9ea3)
    struct.pack_into(">III", boot, 0x420, PROGRAM_AT >> 2, TABLE_AT >> 2, len(table) >> 2)
    (system / "boot.bin").write_bytes(boot)
    (system / "bi2.bin").write_bytes(bytes(range(256)) * 32)
    (system / "apploader.img").write_bytes(b"\x11" * 0x100)
    program = bytearray(0x120)
    struct.pack_into(">I", program, 0x90, 0x20)
    (system / "main.dol").write_bytes(program)
    (system / "fst.bin").write_bytes(table)
    for name, data in files.items():
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    if extras:
        (root / "disc").mkdir()
        header = bytearray(boot[:0x100])
        header[0x60:0x64] = b"HDR!"  # Unlike boot.bin there, so the drive must take it from here.
        (root / "disc/header.bin").write_bytes(header)
        (root / "disc/region.bin").write_bytes(bytes(range(0x20)))
        (root / "ticket.bin").write_bytes(bytes(range(0x10)) + bytes(0x294))
        (root / "tmd.bin").write_bytes(b"\x7d" + bytes(0x207))
    write_disc.placed = placed
    return max(placed[n] + len(files[n]) for n in files)


def sample_files(latin1=True):
    rng = random.Random(11)
    noise = bytes(rng.getrandbits(8) for _ in range(300_000))
    files = {
        "Common/Big.arc": noise,                                       # incompressible
        "Common/text.msbt": b"Yarn and buttons. " * 30_000,           # compressible, over a chunk
        "Common/Sub/Deep/deeper/tiny.bin": b"x",
        "Empty.bin": b"",
        "Map/With Space.dat": bytes(range(256)) * 300,
        "Map/caf\u00e9.bin": b"latin-1 name",                           # a byte above 0x7f in the disc's name
        "Sound/stream.brstm": noise[:70_000] + b"\0" * 200_000,
        "zz.bin": b"last",
    }
    if not latin1:  # The folder reader opens the disc's name bytes as they are: Latin-1 isn't a Mac name.
        del files["Map/caf\u00e9.bin"]
    return files


def build(program, decoders=False):
    """decoders: with the vendored zstd and LZ4 decoders, as the Switch and Mac consoles are built."""
    sources = [HERE / "c/test_disc_pack.c", RUNTIME / "disc_pack.c", RUNTIME / "drive.c", RUNTIME / "memory_watch.c",
               RUNTIME / "title.c", RUNTIME / "pack_bench.c", RUNTIME / "worker.c"]
    flags = ["-w", "-O1", "-g", f"-I{RUNTIME}", f"-I{HERE}", "-lpthread"]
    if decoders:
        sources += [THIRD_PARTY / "zstd/zstddeclib.c", THIRD_PARTY / "lz4/lz4.c"]
        flags += ["-DWII_DISC_PACK_ZSTD", "-DWII_DISC_PACK_LZ4", f"-I{THIRD_PARTY}/zstd", f"-I{THIRD_PARTY}/lz4"]
    sanitize = ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"] if os.environ.get("DISC_PACK_ASAN") else []
    subprocess.run(["clang", *map(str, sources), *flags, *sanitize, "-o", str(program)], check=True, capture_output=True, text=True)
    return program


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class DiscPack(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory()
        cls.folder = Path(cls.temporary.name)
        cls.zstd, cls.lz4 = library("zstd", "NX_CPAK_ZSTD"), library("lz4", "NX_CPAK_LZ4")
        if cls.zstd:
            os.environ.setdefault("NX_CPAK_ZSTD", cls.zstd)
        if cls.lz4:
            os.environ.setdefault("NX_CPAK_LZ4", cls.lz4)
        cls.program = build(cls.folder / "test_disc_pack")
        cls.program_zstd = build(cls.folder / "test_disc_pack_decoders", decoders=True)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.folder))
        self.use(sample_files())

    def use(self, files, extras=False):
        """extras: disc/, ticket.bin and tmd.bin too (the card's folder has none of them)."""
        self.files = files
        self.uses = getattr(self, "uses", 0) + 1
        self.extracted = self.work / f"extracted{self.uses}{'x' if extras else ''}"  # A new folder for each disc a test makes.
        self.disc_bytes = write_disc(self.extracted, self.files, extras=extras)
        self.placed = write_disc.placed

    def run_c(self, *arguments, program=None, env=None, binary=False):
        result = subprocess.run([str(program or self.program), *map(str, arguments)], capture_output=True, timeout=60,
                                env={**os.environ, **(env or {})})
        self.assertIn(result.returncode, (0, 1), result.stderr)
        return result.stdout if binary else result.stdout.decode()

    def pack(self, out="out", **options):
        options.setdefault("threads", 2)
        return pack_disc.pack(self.extracted, self.work / out, **options)

    # ---- the tool ----
    def test_two_files_and_what_is_in_them(self):
        self.use(sample_files(), extras=True)
        index = self.pack()
        self.assertEqual(sorted(p.name for p in index.parent.iterdir()), ["disc.cpak", "disc.cpak.000"])
        info = nx_cpak.read_index(str(index))
        names = [f[0] for f in info["files"]]
        self.assertEqual(names, sorted(names, key=str.encode))
        self.assertIn("files/Map/caf\u00e9.bin", names)
        self.assertIn("files/Empty.bin", names)
        self.assertIn("sys/fst.bin", names)
        self.assertFalse(any(n.startswith("disc/") or n in ("ticket.bin", "tmd.bin", "cert.bin") for n in names))
        self.assertIn("files/Common/Sub/Deep/deeper", info["dir_names"])
        for name, part, offset, size, *_ in info["files"]:
            self.assertEqual(offset % 4096, 0, name)

    def test_extras_never_the_ticket(self):
        self.use(sample_files(), extras=True)
        names = [f[0] for f in nx_cpak.read_index(str(self.pack(extras=True)))["files"]]
        self.assertIn("tmd.bin", names)
        self.assertIn("disc/header.bin", names)
        self.assertNotIn("ticket.bin", names)

    def test_same_bytes_every_time(self):
        first = self.pack("a", name="kirby")
        second = self.pack("b", name="kirby")
        for suffix in ("", ".000"):
            self.assertEqual(Path(str(first) + suffix).read_bytes(), Path(str(second) + suffix).read_bytes())

    def test_split_past_the_part_cap(self):
        self.use(sample_files(latin1=False))
        index = self.pack(part_cap=600_000)
        info = nx_cpak.read_index(str(index))
        self.assertGreaterEqual(len(info["parts"]), 2)
        self.assertTrue(all(size <= 600_000 for size in info["parts"]))
        self.assertEqual(self.run_c("open", index).split()[0], "ok")
        self.assertEqual(self.run_c("bounce", index).strip(), "ok")
        self.assertEqual(self.run_c("drive", self.extracted / "sys", index, hex(self.disc_bytes)).strip(), "ok")

    def test_half_copied_folder_refused(self):
        (self.extracted / "files/zz.bin").write_bytes(b"la")
        with self.assertRaises(SystemExit):
            self.pack()
        (self.extracted / "files/zz.bin").unlink()
        with self.assertRaises(SystemExit):
            self.pack()
        self.assertFalse((self.work / "out/disc.cpak").exists())

    def test_linked_folder_refused(self):
        moved = self.work / "elsewhere"
        (self.extracted / "files/Map").rename(moved)
        (self.extracted / "files/Map").symlink_to(moved)
        with self.assertRaises(SystemExit):
            self.pack()

    def test_listed_file_the_walk_skips_refused(self):
        self.use({**sample_files(), "._listed.bin": b"a name the folder walk leaves out"})
        with self.assertRaises(SystemExit):
            self.pack()

    def test_not_a_disc_refused(self):
        (self.extracted / "sys/main.dol").unlink()
        with self.assertRaises(SystemExit):
            self.pack()

    def test_part_cap_over_fat32_refused(self):
        with self.assertRaises(SystemExit):
            self.pack(part_cap=4 * 1024 ** 3)

    def test_repack_drops_old_parts(self):
        out = self.work / "out"
        self.pack(part_cap=600_000)
        self.assertTrue((out / "disc.cpak.001").exists())
        self.pack()
        self.assertEqual(sorted(p.name for p in out.iterdir()), ["disc.cpak", "disc.cpak.000"])

    def test_verify_finds_a_changed_byte(self):
        index = self.pack()
        pack_disc.check(index, self.extracted)
        part = Path(str(index) + ".000")
        data = bytearray(part.read_bytes())
        data[len(data) // 2] ^= 1
        part.write_bytes(data)
        with self.assertRaises(SystemExit):
            pack_disc.check(index)

    def test_verify_against_a_changed_folder(self):
        index = self.pack()
        (self.extracted / "files/Map/With Space.dat").write_bytes(b"\0" * (256 * 300))
        with self.assertRaises(SystemExit):
            pack_disc.check(index, self.extracted)

    # ---- the reader ----
    def test_reads_like_the_folder(self):
        index = self.pack()
        for name, data in self.files.items():
            self.assertEqual(self.run_c("cat", index, f"files/{name}", 0, len(data) + 10, binary=True), data, name)
        self.assertEqual(self.run_c("cat", index, "files/Common/Big.arc", 4095, 3, binary=True), self.files["Common/Big.arc"][4095:4098])
        self.assertEqual(self.run_c("bounce", index).strip(), "ok")
        small = {"WII_DISC_PACK_BOUNCE_KB": "64"}  # Files bigger than the buffer: reads in several steps.
        self.assertEqual(self.run_c("bounce", index, env=small).strip(), "ok")
        for name, data in self.files.items():
            self.assertEqual(self.run_c("cat", index, f"files/{name}", 0, len(data), env=small, binary=True), data, name)
            self.assertEqual(self.run_c("cat", index, f"files/{name}", 70_001, 200_003, env=small, binary=True), data[70_001:270_004], name)
        for name, data in self.files.items():  # The drive finds the Latin-1 name the folder reader can't open.
            self.assertEqual(self.run_c("dread", index, self.placed[name], len(data), binary=True), data, name)
        self.use(sample_files(latin1=False))
        index = self.pack("plain")
        self.assertEqual(self.run_c("drive", self.extracted / "sys", index, hex(self.disc_bytes)).strip(), "ok")

    def test_drive_with_extras(self):
        self.use(sample_files(latin1=False), extras=True)
        index = self.pack(extras=True)
        os.remove(self.extracted / "ticket.bin")  # Neither has one: both answer 0.
        self.assertEqual(self.run_c("drive", self.extracted / "sys", index, hex(self.disc_bytes)).strip(), "ok")

    def test_tree_reads_through_the_buffer(self):
        self.use(sample_files(latin1=False), extras=True)
        index = self.pack(extras=True)
        os.remove(self.extracted / "ticket.bin")
        out = self.run_c("drive", self.extracted / "sys", index, hex(self.disc_bytes), env={"WII_DRIVE_BOUNCE_KB": "64"})
        self.assertEqual(out.strip(), "ok")

    def test_lookups(self):
        index = self.pack()
        self.assertEqual(self.run_c("find", index, "files/Common/Big.arc").strip(), "files/Common/Big.arc")
        self.assertEqual(self.run_c("find", index, "FILES/common/big.ARC").strip(), "files/Common/Big.arc")
        self.assertEqual(self.run_c("find", index, "files/Map/With Space.dat").strip(), "files/Map/With Space.dat")
        latin1 = subprocess.run([str(self.program), "find", str(index), b"files/Map/caf\xe9.bin"], capture_output=True)
        self.assertEqual(latin1.stdout.decode().strip(), "files/Map/caf\u00e9.bin")
        self.assertEqual(self.run_c("find", index, "files/Common").strip(), "none")
        self.assertEqual(self.run_c("find", index, "files/nothing.bin").strip(), "none")
        self.assertEqual(self.run_c("find", index, "").strip(), "none")

    def test_listing(self):
        index = self.pack()
        self.assertEqual(self.run_c("ls", index, "").split("\n")[:-1], ["d files", "d sys"])
        self.assertEqual(self.run_c("ls", index, "files/common").split("\n")[:-1],
                         ["f Big.arc 300000", "d Sub", "f text.msbt 540000"])
        self.assertEqual(self.run_c("ls", index, "files/Common/Sub/Deep").split("\n")[:-1], ["d deeper"])
        self.assertEqual(self.run_c("ls", index, "files/Empty.bin").strip(), "not a folder")
        self.assertEqual(self.run_c("ls", index, "nowhere").strip(), "not a folder")

    def test_damaged_packs_refused(self):
        index = self.pack()
        part = Path(str(index) + ".000")
        good_index, good_part = index.read_bytes(), part.read_bytes()

        def refused(why):
            out = self.run_c("open", index)
            self.assertFalse(out.startswith("ok"), why)
            index.write_bytes(good_index)
            part.write_bytes(good_part)

        damaged = bytearray(good_index)
        parts = struct.unpack_from("<I", good_index, 20)[0]
        damaged[64 + parts * 16 + 24] ^= 0x40  # A sha-256 byte: only the checksum notices.
        index.write_bytes(damaged)
        refused("checksum")
        longer = bytearray(good_index + b"\0")
        struct.pack_into("<Q", longer, 40, nx_cpak.fnv1a64(bytes(longer[64:])))  # Its checksum fits: the size check stops it.
        index.write_bytes(longer)
        refused("too long")
        index.write_bytes(good_index[:-1])
        refused("cut short")
        part.write_bytes(good_part[:-1])
        refused("part cut short")
        part.write_bytes(good_part + b"\0")
        refused("part too long")
        part.unlink()
        refused("no part")
        index.write_bytes(good_index[:8] + struct.pack("<I", 3) + good_index[12:])
        refused("version")
        index.write_bytes(b"NXCPAK0")
        refused("too short")
        self.assertEqual(self.run_c("open", index).split()[0], "ok")

    def test_file_outside_its_part_refused(self):
        index = self.pack()
        data = bytearray(index.read_bytes())
        parts = struct.unpack_from("<I", data, 20)[0]
        first = 64 + parts * 16
        struct.pack_into("<Q", data, first + 16, 1 << 40)  # The first file's size.
        struct.pack_into("<Q", data, 40, nx_cpak.fnv1a64(bytes(data[64:])))  # A matching checksum: the range check stops it.
        index.write_bytes(data)
        self.assertFalse(self.run_c("open", index).startswith("ok"))

    def test_interrupted_pack_leaves_no_index(self):
        original = nx_cpak.verify
        nx_cpak.verify = lambda *a, **k: (_ for _ in ()).throw(SystemExit("stopped"))
        try:
            with self.assertRaises(SystemExit):
                self.pack()
        finally:
            nx_cpak.verify = original
        self.assertFalse((self.work / "out/disc.cpak").exists())

    # ---- compressed ----
    def test_compressed(self):
        self.use(sample_files(latin1=False))
        if not self.zstd:
            self.skipTest("the packer needs libzstd")
        index = self.pack(zstd=True, chunk_kb=64, level=3)
        info = nx_cpak.read_index(str(index))
        self.assertEqual(info["version"], 2)
        chunked = {f[0] for f in info["files"] if f[7]}
        self.assertIn("files/Common/text.msbt", chunked)
        self.assertNotIn("files/Common/Big.arc", chunked)
        self.assertLess(info["stored"], info["total"])
        self.assertIn("zstd", self.run_c("open", index))  # A build without zstd says why it can't.
        self.assertEqual(self.run_c("open", index, program=self.program_zstd).split()[0], "ok")
        for name, data in self.files.items():
            self.assertEqual(self.run_c("cat", index, f"files/{name}", 0, len(data), program=self.program_zstd, binary=True), data, name)
        self.assertEqual(self.run_c("bounce", index, program=self.program_zstd).strip(), "ok")
        self.assertEqual(self.run_c("drive", self.extracted / "sys", index, hex(self.disc_bytes), program=self.program_zstd).strip(), "ok")
        small = {"WII_DISC_PACK_BOUNCE_KB": "64"}
        self.assertEqual(self.run_c("bounce", index, program=self.program_zstd, env=small).strip(), "ok")
        again = pack_disc.pack(self.extracted, self.work / "again", zstd=True, chunk_kb=64, level=3, threads=3)
        self.assertEqual(index.read_bytes(), again.read_bytes())
        # Hostile indexes, with matching checksums: a chunked file of size 2^64-1 (its chunk count must not wrap
        # to 0), and two files sharing chunks.
        data = index.read_bytes()
        parts = struct.unpack_from("<I", data, 20)[0]
        files_at = 64 + parts * 16
        order = [f[0] for f in info["files"]]
        at = files_at + 72 * order.index("files/Common/text.msbt")

        def refused(changed):
            struct.pack_into("<Q", changed, 40, nx_cpak.fnv1a64(bytes(changed[64:])))
            index.write_bytes(changed)
            out = self.run_c("open", index, program=self.program_zstd)
            index.write_bytes(data)
            return not out.startswith("ok")
        huge = bytearray(data)
        struct.pack_into("<Q", huge, at + 16, (1 << 64) - 1)
        struct.pack_into("<Q", huge, at + 56, 0)  # Stored 0: with a wrapped chunk count, every sum would agree.
        self.assertTrue(refused(huge))
        other = next(i for i, f in enumerate(info["files"]) if f[7] and f[0] != "files/Common/text.msbt")
        shared = bytearray(data)
        o = files_at + 72 * other
        shared[o + 6:o + 72] = data[at + 6:at + 72]  # The same part, offset, size and chunks as text.msbt: sums agree.
        self.assertTrue(refused(shared))

    def test_compressed_damaged_chunk_fails_the_read(self):
        if not self.zstd:
            self.skipTest("the packer needs libzstd")
        index = self.pack(zstd=True, chunk_kb=64, level=3)
        info = nx_cpak.read_index(str(index))
        entry = next(f for f in info["files"] if f[0] == "files/Common/text.msbt")
        part = Path(str(index) + f".{entry[1]:03d}")
        data = bytearray(part.read_bytes())
        data[entry[2] + 20] ^= 0xff
        part.write_bytes(data)
        got = self.run_c("cat", index, "files/Common/text.msbt", 0, entry[3], program=self.program_zstd, binary=True)
        self.assertLess(len(got), entry[3])

    def codec(self, kind):
        if kind == "zstd" and not self.zstd or kind == "lz4" and not self.lz4:
            self.skipTest(f"the packer needs lib{kind}")
        return {"zstd": True} if kind == "zstd" else {"lz4": True}

    def mixed_files(self):
        """text.msbt compressible; mixed.bin: 64 KiB chunks alternately noise (stored raw) and text."""
        rng = random.Random(5)
        noise = lambda n: bytes(rng.getrandbits(8) for _ in range(n))
        mixed = b"".join(noise(65536) if i % 2 else (b"button " * 9400)[:65536] for i in range(6)) + b"tail" * 3000
        files = dict(sample_files(latin1=False))
        files["Common/mixed.bin"] = mixed
        return files

    def test_lz4_round_trip(self):
        self.use(self.mixed_files())
        index = self.pack(chunk_kb=64, level=9, **self.codec("lz4"))
        info = nx_cpak.read_index(str(index))
        methods = {f[0]: f[7] for f in info["files"]}
        self.assertEqual(methods["files/Common/text.msbt"], nx_cpak.METHOD_LZ4)
        self.assertEqual(methods["files/Common/Big.arc"], nx_cpak.METHOD_RAW)
        self.assertIn("LZ4", self.run_c("open", index))  # A build without the decoder says why it can't.
        for name, data in self.files.items():
            self.assertEqual(self.run_c("cat", index, f"files/{name}", 0, len(data), program=self.program_zstd, binary=True), data, name)
        self.assertEqual(self.run_c("bounce", index, program=self.program_zstd).strip(), "ok")
        self.assertEqual(self.run_c("drive", self.extracted / "sys", index, hex(self.disc_bytes), program=self.program_zstd).strip(), "ok")
        again = pack_disc.pack(self.extracted, self.work / "again", lz4=True, chunk_kb=64, level=9, threads=3)
        self.assertEqual(index.read_bytes(), again.read_bytes())

    def check_chunk_edges(self, kind):
        self.use(self.mixed_files())
        index = self.pack(chunk_kb=64, level=3, **self.codec(kind))
        c = 65536
        for name in ("Common/text.msbt", "Common/mixed.bin"):
            data = self.files[name]
            ranges = [(0, len(data)), (c - 1, 2), (c, c), (100, 3 * c), (c - 5, c + 10), (2 * c + 7, 1),
                      (len(data) - 3, 10), (len(data) // c * c, c), (len(data) + 5, 4), (3 * c, 2 * c), (3 * c + 1, 2 * c - 2)]
            got = self.run_c("reads", index, f"files/{name}", *[f"{a}:{b}" for a, b in ranges], program=self.program_zstd, binary=True)
            self.assertEqual(got, b"".join(data[a:a + b] for a, b in ranges), f"{kind} {name}")
            rng = random.Random(len(data))
            ranges = [(rng.randrange(len(data)), rng.randrange(1, 3 * c)) for _ in range(60)]
            got = self.run_c("reads", index, f"files/{name}", *[f"{a}:{b}" for a, b in ranges], program=self.program_zstd, binary=True)
            self.assertEqual(got, b"".join(data[a:a + b] for a, b in ranges), f"{kind} {name} random")
        return index

    def test_chunk_edges_zstd(self):
        self.check_chunk_edges("zstd")

    def test_chunk_edges_lz4(self):
        self.check_chunk_edges("lz4")

    def test_counters(self):
        for kind, bit in (("zstd", 2), ("lz4", 4)):
            index = self.check_chunk_edges(kind)
            data = self.files["Common/mixed.bin"]
            full = len(data) // 65536  # 6 whole chunks and the tail's: all decoded straight into the reader's memory.
            line = self.run_c("stats", index, "files/Common/mixed.bin", f"0:{len(data)}", program=self.program_zstd).split()
            st = dict(zip(line[::2], map(int, line[1::2])))
            self.assertEqual(st["out"], len(data), kind)
            self.assertEqual(st["direct"], full + 1, kind)
            self.assertEqual(st["raw"], 3, kind)  # The noise chunks are copied, not decoded.
            self.assertEqual(st["chunks"] + st["raw"], full + 1, kind)
            self.assertEqual(st["histogram"], st["chunks"], kind)
            self.assertLess(st["stored"], st["out"], kind)
            self.assertEqual(st["methods"] & bit, bit, kind)
            # A piece of a chunk goes through the cache: the second read of the same chunk is a hit.
            line = self.run_c("stats", index, "files/Common/mixed.bin", "10:100", "200:100", program=self.program_zstd).split()
            st = dict(zip(line[::2], map(int, line[1::2])))
            self.assertEqual((st["chunks"], st["hits"], st["direct"], st["out"]), (1, 1, 0, 200), kind)
            # A whole chunk the cache already holds is copied from it, not decoded again.
            line = self.run_c("stats", index, "files/Common/mixed.bin", "10:100", "0:65536", program=self.program_zstd).split()
            st = dict(zip(line[::2], map(int, line[1::2])))
            self.assertEqual((st["chunks"], st["hits"], st["direct"]), (1, 1, 0), kind)
            # A raw (version 1) pack counts its bytes too, with no chunks.
            plain = self.pack("plain")
            line = self.run_c("stats", plain, "files/Common/mixed.bin", f"0:{len(data)}", program=self.program_zstd).split()
            st = dict(zip(line[::2], map(int, line[1::2])))
            self.assertEqual((st["chunks"], st["stored"], st["out"], st["methods"]), (0, len(data), len(data), 1), kind)

    def hostile(self, index, change):
        """The index changed by change(bytearray, file entry offset of text.msbt), with a matching checksum: whether
        it opens, and what a whole read of text.msbt then gives."""
        data = index.read_bytes()
        info = nx_cpak.read_index(str(index))
        parts = struct.unpack_from("<I", data, 20)[0]
        at = 64 + parts * 16 + 72 * [f[0] for f in info["files"]].index("files/Common/text.msbt")
        changed = bytearray(data)
        change(changed, at)
        struct.pack_into("<Q", changed, 40, nx_cpak.fnv1a64(bytes(changed[64:])))
        index.write_bytes(changed)
        try:
            opened = self.run_c("open", index, program=self.program_zstd).startswith("ok")
            got = self.run_c("cat", index, "files/Common/text.msbt", 0, 1 << 20, program=self.program_zstd, binary=True) if opened else None
        finally:
            index.write_bytes(data)
        return opened, got

    def test_hostile_methods_and_sizes(self):
        for kind in ("zstd", "lz4"):
            self.use(self.mixed_files())
            index = self.pack(f"h{kind}", chunk_kb=64, level=3, **self.codec(kind))
            text = self.files["Common/text.msbt"]
            self.assertEqual(self.hostile(index, lambda d, at: None), (True, text), kind)
            # A method this build doesn't know: refused when the pack opens, not at the first read.
            self.assertEqual(self.hostile(index, lambda d, at: struct.pack_into("<I", d, at + 68, 3))[0], False, kind)
            # The size grown inside the last chunk (same chunk count and stored sums): the chunk decodes to fewer bytes
            # than the index wants, so the read stops short there instead of giving bytes that aren't the file's.
            opened, got = self.hostile(index, lambda d, at: struct.pack_into("<Q", d, at + 16, len(text) + 10))
            self.assertTrue(opened, kind)
            self.assertEqual(got, text[:len(text) // 65536 * 65536], kind)
        # A dictionary beside LZ4 files is refused (LZ4 blocks take none).
        def with_dictionary(d, at):
            struct.pack_into("<I", d, 56, 4)
            d.extend(b"dict")
        self.assertEqual(self.hostile(index, with_dictionary)[0], False)

    def test_bench_line(self):
        self.use(self.mixed_files())
        for kind in ("zstd", "lz4"):
            index = self.pack(f"b{kind}", chunk_kb=64, level=3, **self.codec(kind))
            line = self.run_c("bench", index, program=self.program_zstd).strip()
            self.assertTrue(line.startswith(f"cpakbench: {index} {kind}: out "), line)
            out_mb = float(line.split(": out ")[1].split()[0])
            self.assertAlmostEqual(out_mb, sum(map(len, self.files.values())) / 1e6, places=1)
            self.assertNotIn("FAILED", line)
            self.assertRegex(line, r" [1-9]\d* chunks decoded")
        line = self.run_c("bench", self.pack("braw"), program=self.program_zstd).strip()
        self.assertIn(" raw: out ", line)
        self.assertIn(" 0 chunks decoded", line)

    def test_lz4_damaged_block_fails_the_read(self):
        self.use(self.mixed_files())
        index = self.pack(chunk_kb=64, level=9, **self.codec("lz4"))
        info = nx_cpak.read_index(str(index))
        entry = next(f for f in info["files"] if f[0] == "files/Common/text.msbt")
        part = Path(str(index) + f".{entry[1]:03d}")
        data = bytearray(part.read_bytes())
        data[entry[2]] ^= 0xF0  # The first block's first token: its literal count no longer fits.
        part.write_bytes(data)
        got = self.run_c("cat", index, "files/Common/text.msbt", 0, entry[3], program=self.program_zstd, binary=True)
        self.assertLess(len(got), 65536)
        got = self.run_c("cat", index, "files/Common/text.msbt", 65536, 65536, program=self.program_zstd, binary=True)
        self.assertEqual(got, self.files["Common/text.msbt"][65536:131072])  # The other chunks still read.


@unittest.skipUnless(os.environ.get("WII_DISC_PACK_REAL"), "WII_DISC_PACK_REAL=<extracted disc folder>: the owner's own disc, local only")
class RealDisc(unittest.TestCase):
    """Round trip on a real extracted disc: every byte the drive reads from the pack is the folder's."""
    def test_round_trip(self):
        folder = Path(os.environ["WII_DISC_PACK_REAL"])
        out = Path(os.environ.get("WII_DISC_PACK_OUT") or tempfile.mkdtemp())
        index = out / "disc.cpak"
        if not index.exists():
            pack_disc.pack(folder, out)
        pack_disc.check(index, folder)
        build_folder = tempfile.TemporaryDirectory()  # Not beside the pack: that folder goes to the card as it is.
        self.addCleanup(build_folder.cleanup)
        program = build(Path(build_folder.name) / "test_disc_pack_real")
        boot = (folder / "sys/boot.bin").read_bytes()
        table = (folder / "sys/fst.bin").read_bytes()
        listed, _ = pack_disc.table_files(folder)
        end = (struct.unpack_from(">I", boot, 0x424)[0] << 2) + len(table)
        total = struct.unpack_from(">I", table, 8)[0]
        for i in range(1, total):
            kind, offset, size = table[i * 12], *struct.unpack_from(">II", table, i * 12 + 4)
            if not kind:
                end = max(end, (offset << 2) + size)
        result = subprocess.run([str(program), "stream", str(folder / "sys"), str(index), hex(end)],
                                capture_output=True, text=True, timeout=3600)
        self.assertTrue(result.stdout.endswith("ok\n"), result.stdout[-2000:] + result.stderr[-2000:])
        print(f"real disc: {len(listed)} listed files, {end} disc bytes: {result.stdout.split()[0]} windows identical")


if __name__ == "__main__":
    unittest.main()
