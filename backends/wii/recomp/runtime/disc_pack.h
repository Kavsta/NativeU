// A read-only disc pack: an extracted disc's folder (sys/, files/, disc/, ticket.bin,
// tmd.bin) as one small index plus one or two big part files, so a memory card holds a
// handful of files instead of thousands. The format is the Wii U ports' content pack
// (NXCPAK01, written by the repository's tools/nx_cpak.py; recomp/tools/pack_disc.py
// packs a Wii or GameCube disc with it). Nothing in it is encrypted.
//
//   <name>.cpak         the index (little-endian):
//     header 64 B   "NXCPAK01", u32 version (1 raw, 2 chunked zstd), u32 files, u32 dirs,
//                   u32 parts, u32 align, u32 name bytes, u64 total file bytes,
//                   u64 FNV-1a 64 of every index byte after the header;
//                   version 2: +48 u32 chunk bytes, u32 chunks, u32 dictionary bytes
//     parts         16 B each: u64 part size, u64 0
//     files         56 B each (72 in version 2): u32 name at, u16 name length, u16 part,
//                   u64 offset in the part, u64 size, sha-256 of the bytes;
//                   version 2: + u64 stored size, u32 first chunk, u32 method (0 raw, 1 chunked)
//                   sorted by name, bytewise; names are '/'-separated, relative to the disc folder
//     dirs          8 B each: u32 name at, u16 name length, u16 0
//     names
//     version 2:    chunks, 4 B each (stored bytes, bit 31 = stored raw), then the dictionary
//   <name>.cpak.000, .001 ...   the parts, each under 4 GiB (FAT32)
//
// The pack never reads into the caller's memory directly: every part read goes into the
// pack's own buffer and is copied out. On the Switch a file read is IPC, and while it runs
// the kernel unmaps the pages of the buffer it reads into; guest memory read into directly
// would vanish under the game's other threads for that time (a translation fault).
// Like drive.c, a pack is used from one thread at a time.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct DiscPack DiscPack;

// Whether these first bytes of a file are a pack's index.
int disc_pack_is_index(const uint8_t *start, size_t bytes);

// Opens an index and its parts. Returns 0, with the reason in `error`, if the index is
// short, damaged (its checksum), of a version this build can't read, or a part is missing
// or not the size the index gives (an interrupted copy).
DiscPack *disc_pack_open(const char *index, char *error, size_t error_bytes);
void disc_pack_close(DiscPack *pack);

uint32_t disc_pack_file_count(const DiscPack *pack);
uint32_t disc_pack_part_count(const DiscPack *pack);
uint32_t disc_pack_version(const DiscPack *pack);

// The file with this name, relative to the disc folder ("sys/boot.bin", "files/a/b.arc"),
// or -1. An exact match first, then one ignoring ASCII case, then the name's Latin-1 bytes
// read as UTF-8 (disc tables keep names as bytes; extraction writes them as UTF-8).
int disc_pack_find(const DiscPack *pack, const char *name);
const char *disc_pack_name(const DiscPack *pack, int file);
uint64_t disc_pack_size(const DiscPack *pack, int file);
// Whether `name` is a folder in the pack ("" is the disc folder itself).
int disc_pack_is_folder(const DiscPack *pack, const char *name);
// Calls `each` for every file and folder directly in folder `name`, in name order, and
// returns how many there were, or -1 if it isn't a folder.
int disc_pack_list(const DiscPack *pack, const char *name,
                   void (*each)(void *context, const char *leaf, int is_folder, uint64_t size), void *context);

// Bytes [offset, offset + bytes) of a file, cut at its end. Returns the count read: short
// only at the end of the file, or on a failed read or a damaged chunk.
size_t disc_pack_read(DiscPack *pack, int file, uint64_t offset, void *out, size_t bytes);

// Tests: the reader every part read goes through (it is only ever given the pack's own
// buffer), replaceable to watch what it is given or to make it fail; 0 puts back fread.
typedef size_t (*DiscPackReader)(void *file, uint64_t at, void *into, size_t bytes);
void disc_pack_set_reader(DiscPackReader reader);
const void *disc_pack_bounce(const DiscPack *pack, size_t *bytes);
