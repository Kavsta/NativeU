// A read-only disc pack (disc_pack.h): the Wii U ports' content pack format, read in C.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "disc_pack.h"

#include <stdatomic.h>
#include <time.h>

#ifdef WII_DISC_PACK_ZSTD
#include <zstd.h>
#endif
#ifdef WII_DISC_PACK_LZ4
#include <lz4.h>
#endif

enum {
  HEADER_BYTES = 64, PART_BYTES = 16, FILE_BYTES = 56, FILE_BYTES_CHUNKED = 72, DIR_BYTES = 8,
  RAW_VERSION = 1, CHUNKED_VERSION = 2, MOST_PARTS = 1000,
  METHOD_RAW = 0, METHOD_ZSTD = 1, METHOD_LZ4 = 2,
  MIN_CHUNK = 4096, MAX_CHUNK = 4 << 20, CACHED_CHUNKS = 4,
  BOUNCE_KIB = 1024, LEAST_BOUNCE_KIB = 64, MOST_BOUNCE_KIB = 8192,
};
#define RAW_CHUNK 0x80000000u
static const char MAGIC[8] = {'N', 'X', 'C', 'P', 'A', 'K', '0', '1'};

typedef struct {
  char *name;
  uint16_t part;
  uint32_t method;  // METHOD_RAW: the file's bytes as they are; else 1 frame per chunk.
  uint64_t offset, size, stored;
  uint32_t chunk_first;
} Entry;

typedef struct {
  int file;  // -1: empty.
  uint32_t chunk;
  uint64_t used;  // For choosing which to drop.
  size_t bytes;
  uint8_t *data;
} Slot;

struct DiscPack {
  FILE **parts;
  uint64_t *part_bytes;
  uint32_t part_count, version, chunk_bytes;
  Entry *files;
  uint32_t file_count;
  int *by_name, *by_folded;  // Files in name order: bytewise, and ignoring ASCII case.
  char **folders;            // Every folder (with the ones the files imply), in name order.
  uint32_t folder_count;
  uint32_t *chunk_words;  // Stored bytes | RAW_CHUNK, per chunk.
  uint64_t *chunk_at;     // Each chunk's offset in its part.
  uint32_t chunk_count;
  uint8_t *dictionary;
  size_t dictionary_bytes;
  uint8_t *bounce;
  size_t bounce_bytes;
  Slot slots[CACHED_CHUNKS];
  uint64_t uses;
  // disc_pack_stats: written by the one thread that reads, read from any (relaxed: counters for a log line).
  _Atomic uint64_t stat_chunks, stat_decoded, stat_raw_chunks, stat_direct, stat_hits, stat_stored, stat_out, stat_card_ns, stat_decode_ns,
      stat_decode_max_ns, stat_histogram[DISC_PACK_HISTOGRAM];
#ifdef WII_DISC_PACK_ZSTD
  ZSTD_DCtx *context;
#endif
};

static size_t read_with_stdio(void *file, uint64_t at, void *into, size_t bytes) {
  if (fseeko((FILE *)file, (off_t)at, SEEK_SET)) return 0;
  return fread(into, 1, bytes, (FILE *)file);
}
static DiscPackReader reader = read_with_stdio;
void disc_pack_set_reader(DiscPackReader replacement) { reader = replacement ? replacement : read_with_stdio; }

static uint16_t little16(const uint8_t *at) { return (uint16_t)(at[0] | at[1] << 8); }
static uint32_t little32(const uint8_t *at) { return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24; }
static uint64_t little64(const uint8_t *at) { return (uint64_t)little32(at + 4) << 32 | little32(at); }

static uint64_t fnv1a64(const uint8_t *data, size_t bytes) {
  uint64_t hash = 0xcbf29ce484222325ull;
  for (size_t i = 0; i < bytes; i++) hash = (hash ^ data[i]) * 0x100000001b3ull;
  return hash;
}

int disc_pack_is_index(const uint8_t *start, size_t bytes) { return bytes >= 8 && !memcmp(start, MAGIC, 8); }

static void say(char *error, size_t error_bytes, const char *format, ...) {
  if (!error || !error_bytes) return;
  va_list list;
  va_start(list, format);
  vsnprintf(error, error_bytes, format, list);
  va_end(list);
}

static int ascii_lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int folded_compare(const char *a, const char *b) {
  for (;; a++, b++) {
    int x = ascii_lower((unsigned char)*a), y = ascii_lower((unsigned char)*b);
    if (x != y || !x) return x - y;
  }
}

static const DiscPack *sorting;  // qsort has no context argument everywhere.
static int by_name(const void *a, const void *b) { return strcmp(sorting->files[*(const int *)a].name, sorting->files[*(const int *)b].name); }
static int by_folded(const void *a, const void *b) {
  return folded_compare(sorting->files[*(const int *)a].name, sorting->files[*(const int *)b].name);
}
static int strings(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

void disc_pack_close(DiscPack *pack) {
  if (!pack) return;
  for (uint32_t i = 0; pack->parts && i < pack->part_count; i++)
    if (pack->parts[i]) fclose(pack->parts[i]);
  for (uint32_t i = 0; pack->files && i < pack->file_count; i++) free(pack->files[i].name);
  for (uint32_t i = 0; pack->folders && i < pack->folder_count; i++) free(pack->folders[i]);
  for (int i = 0; i < CACHED_CHUNKS; i++) free(pack->slots[i].data);
#ifdef WII_DISC_PACK_ZSTD
  if (pack->context) ZSTD_freeDCtx(pack->context);
#endif
  free(pack->parts), free(pack->part_bytes), free(pack->files), free(pack->by_name), free(pack->by_folded);
  free(pack->folders), free(pack->chunk_words), free(pack->chunk_at), free(pack->dictionary), free(pack->bounce);
  free(pack);
}

static uint8_t *load_index(const char *path, size_t *bytes) {
  FILE *file = fopen(path, "rb");
  if (!file) return 0;
  uint8_t *data = 0;
  struct stat info;
  if (!fstat(fileno(file), &info) && info.st_size >= HEADER_BYTES && (uint64_t)info.st_size < (1ull << 31)) {
    *bytes = (size_t)info.st_size;
    data = malloc(*bytes);
    if (data && fread(data, 1, *bytes, file) != *bytes) { free(data); data = 0; }
  }
  fclose(file);
  return data;
}

// Adds a folder and every folder above it, once each (sorted and deduplicated after).
static int add_folder(DiscPack *pack, uint32_t *room, const char *name, size_t length) {
  while (length) {
    if (pack->folder_count == *room) {
      *room = *room ? *room * 2 : 64;
      char **grown = realloc(pack->folders, *room * sizeof *grown);
      if (!grown) return 0;
      pack->folders = grown;
    }
    char *copy = malloc(length + 1);
    if (!copy) return 0;
    memcpy(copy, name, length);
    copy[length] = 0;
    pack->folders[pack->folder_count++] = copy;
    while (length && name[length - 1] != '/') length--;
    if (length) length--;  // The '/' before the leaf.
  }
  return 1;
}

static size_t parent_length(const char *name) {
  const char *slash = strrchr(name, '/');
  return slash ? (size_t)(slash - name) : 0;
}

DiscPack *disc_pack_open(const char *path, char *error, size_t error_bytes) {
  size_t bytes = 0;
  uint8_t *index = load_index(path, &bytes);
  if (!index) { say(error, error_bytes, "%s: can't read the index", path); return 0; }
  DiscPack *pack = calloc(1, sizeof *pack);
  uint8_t *owned = 0;
  const char *problem = 0;
  if (!pack) { problem = "out of memory"; goto failed; }
  for (int i = 0; i < CACHED_CHUNKS; i++) pack->slots[i].file = -1;
  if (!disc_pack_is_index(index, bytes)) { problem = "not a disc pack index"; goto failed; }
  uint32_t version = little32(index + 8), files = little32(index + 12), dirs = little32(index + 16), parts = little32(index + 20);
  uint32_t name_bytes = little32(index + 28);
  if (version != RAW_VERSION && version != CHUNKED_VERSION) { problem = "an index version this build can't read"; goto failed; }
  int chunked = version == CHUNKED_VERSION;
  uint32_t chunk_bytes = chunked ? little32(index + 48) : 0, chunks = chunked ? little32(index + 52) : 0;
  uint32_t dictionary_bytes = chunked ? little32(index + 56) : 0;
  size_t file_bytes = chunked ? FILE_BYTES_CHUNKED : FILE_BYTES;
  if (chunked && (chunk_bytes < MIN_CHUNK || chunk_bytes > MAX_CHUNK || (chunk_bytes & (chunk_bytes - 1)))) {
    problem = "a bad chunk size";
    goto failed;
  }
  uint64_t need = HEADER_BYTES + (uint64_t)parts * PART_BYTES + (uint64_t)files * file_bytes + (uint64_t)dirs * DIR_BYTES +
                  name_bytes + (uint64_t)chunks * 4 + dictionary_bytes;
  if (need != bytes) { problem = "the index is the wrong size (cut short?)"; goto failed; }
  if (fnv1a64(index + HEADER_BYTES, bytes - HEADER_BYTES) != little64(index + 40)) { problem = "the index is damaged (checksum)"; goto failed; }
  if (!parts || parts > MOST_PARTS) { problem = "a bad part count"; goto failed; }
  pack->version = version, pack->chunk_bytes = chunk_bytes, pack->part_count = parts, pack->file_count = files;
  const uint8_t *part_table = index + HEADER_BYTES, *file_table = part_table + (size_t)parts * PART_BYTES;
  const uint8_t *dir_table = file_table + (size_t)files * file_bytes;
  const char *names = (const char *)(dir_table + (size_t)dirs * DIR_BYTES);
  const uint8_t *chunk_table = (const uint8_t *)names + name_bytes;

  pack->parts = calloc(parts, sizeof *pack->parts);
  pack->part_bytes = calloc(parts, sizeof *pack->part_bytes);
  pack->files = calloc(files ? files : 1, sizeof *pack->files);
  pack->by_name = calloc(files ? files : 1, sizeof *pack->by_name);
  pack->by_folded = calloc(files ? files : 1, sizeof *pack->by_folded);
  pack->chunk_words = calloc(chunks ? chunks : 1, sizeof *pack->chunk_words);
  pack->chunk_at = calloc(chunks ? chunks : 1, sizeof *pack->chunk_at);
  pack->chunk_count = chunks;
  if (!pack->parts || !pack->part_bytes || !pack->files || !pack->by_name || !pack->by_folded || !pack->chunk_words ||
      !pack->chunk_at) { problem = "out of memory"; goto failed; }
  for (uint32_t i = 0; i < chunks; i++) pack->chunk_words[i] = little32(chunk_table + (size_t)i * 4);
  if (dictionary_bytes) {
    pack->dictionary = malloc(dictionary_bytes);
    if (!pack->dictionary) { problem = "out of memory"; goto failed; }
    memcpy(pack->dictionary, chunk_table + (size_t)chunks * 4, dictionary_bytes);
    pack->dictionary_bytes = dictionary_bytes;
  }

  // The parts: opened once and kept; one that isn't the size the index gives is an interrupted copy.
  char part_path[1100];
  for (uint32_t i = 0; i < parts; i++) {
    pack->part_bytes[i] = little64(part_table + (size_t)i * PART_BYTES);
    snprintf(part_path, sizeof part_path, "%s.%03u", path, i);
    pack->parts[i] = fopen(part_path, "rb");
    struct stat info = {0};
    if (!pack->parts[i]) { say(error, error_bytes, "%s: can't open part %s", path, part_path); goto quiet; }
    setvbuf(pack->parts[i], 0, _IONBF, 0);  // Reads go straight into the pack's own buffer.
    if (fstat(fileno(pack->parts[i]), &info) || (uint64_t)info.st_size != pack->part_bytes[i]) {
      say(error, error_bytes, "%s: part %s is %lld bytes, the index says %llu (an interrupted copy?)", path, part_path,
          (long long)info.st_size, (unsigned long long)pack->part_bytes[i]);
      goto quiet;
    }
  }

  int any_zstd = 0, any_lz4 = 0;
  owned = calloc(chunks ? chunks : 1, 1);  // Each chunk belongs to one file.
  if (!owned) { problem = "out of memory"; goto failed; }
  uint32_t folder_room = 0;
  for (uint32_t i = 0; i < files; i++) {
    const uint8_t *at = file_table + (size_t)i * file_bytes;
    Entry *entry = &pack->files[i];
    uint32_t name_at = little32(at);
    uint16_t name_length = little16(at + 4);
    if (!name_length || (uint64_t)name_at + name_length > name_bytes) { problem = "a file entry's name is outside the index"; goto failed; }
    entry->name = malloc(name_length + 1u);
    if (!entry->name) { problem = "out of memory"; goto failed; }
    memcpy(entry->name, names + name_at, name_length);
    entry->name[name_length] = 0;
    if (strlen(entry->name) != name_length) { problem = "a file name with a 0 byte"; goto failed; }
    entry->part = little16(at + 6), entry->offset = little64(at + 8), entry->size = entry->stored = little64(at + 16);
    if (chunked) {
      entry->stored = little64(at + 56), entry->chunk_first = little32(at + 64);
      uint32_t method = little32(at + 68);
      if (method > METHOD_LZ4 || (method == METHOD_RAW && entry->stored != entry->size)) { say(error, error_bytes, "%s: bad method for %s", path, entry->name); goto quiet; }
      entry->method = method;
      any_zstd |= method == METHOD_ZSTD, any_lz4 |= method == METHOD_LZ4;
    }
    if (entry->part >= parts || entry->offset > pack->part_bytes[entry->part] ||
        entry->stored > pack->part_bytes[entry->part] - entry->offset) {
      say(error, error_bytes, "%s: %s lies outside its part", path, entry->name);
      goto quiet;
    }
    if (entry->method != METHOD_RAW) {  // Every chunk inside the file's stored bytes, and adding up to them.
      uint64_t count = entry->size / chunk_bytes + (entry->size % chunk_bytes != 0), offset = entry->offset;
      if (entry->chunk_first > chunks || count > chunks - entry->chunk_first) { say(error, error_bytes, "%s: chunk table range of %s", path, entry->name); goto quiet; }
      for (uint64_t c = 0; c < count; c++) {
        uint32_t word = pack->chunk_words[entry->chunk_first + c];
        uint64_t stored = word & ~RAW_CHUNK, raw = entry->size - c * chunk_bytes < chunk_bytes ? entry->size - c * chunk_bytes : chunk_bytes;
        if (!stored || ((word & RAW_CHUNK) ? stored != raw : stored > raw + raw / 128 + 1024)) {
          say(error, error_bytes, "%s: bad chunk length in %s", path, entry->name);
          goto quiet;
        }
        if (owned[entry->chunk_first + c]++) { say(error, error_bytes, "%s: %s shares chunks with another file", path, entry->name); goto quiet; }
        pack->chunk_at[entry->chunk_first + c] = offset;
        offset += stored;
      }
      if (offset - entry->offset != entry->stored) { say(error, error_bytes, "%s: chunks of %s don't add up", path, entry->name); goto quiet; }
    }
    pack->by_name[i] = pack->by_folded[i] = (int)i;
    if (!add_folder(pack, &folder_room, entry->name, parent_length(entry->name))) { problem = "out of memory"; goto failed; }
  }
#ifndef WII_DISC_PACK_ZSTD
  if (any_zstd) { problem = "it has zstd-compressed files, and this build has no zstd decoder"; goto failed; }
#else
  if (any_zstd && !(pack->context = ZSTD_createDCtx())) { problem = "out of memory"; goto failed; }
#endif
#ifndef WII_DISC_PACK_LZ4
  if (any_lz4) { problem = "it has LZ4-compressed files, and this build has no LZ4 decoder"; goto failed; }
#endif
  if (dictionary_bytes && any_lz4) { problem = "a dictionary with LZ4 files"; goto failed; }
  if (any_zstd || any_lz4)
    for (int i = 0; i < CACHED_CHUNKS; i++)
      if (!(pack->slots[i].data = malloc(chunk_bytes))) { problem = "out of memory"; goto failed; }
  for (uint32_t i = 0; i < dirs; i++) {
    const uint8_t *at = dir_table + (size_t)i * DIR_BYTES;
    uint32_t name_at = little32(at);
    uint16_t name_length = little16(at + 4);
    if (!name_length || (uint64_t)name_at + name_length > name_bytes) { problem = "a folder entry's name is outside the index"; goto failed; }
    if (!add_folder(pack, &folder_room, names + name_at, name_length)) { problem = "out of memory"; goto failed; }
  }
  if (pack->folder_count) qsort(pack->folders, pack->folder_count, sizeof *pack->folders, strings);
  uint32_t kept = 0;
  for (uint32_t i = 0; i < pack->folder_count; i++) {
    if (kept && !strcmp(pack->folders[kept - 1], pack->folders[i])) free(pack->folders[i]);
    else pack->folders[kept++] = pack->folders[i];
  }
  pack->folder_count = kept;
  sorting = pack;
  if (files) qsort(pack->by_name, files, sizeof *pack->by_name, by_name);
  if (files) qsort(pack->by_folded, files, sizeof *pack->by_folded, by_folded);
  for (uint32_t i = 1; i < files; i++)
    if (!strcmp(pack->files[pack->by_name[i - 1]].name, pack->files[pack->by_name[i]].name)) {
      say(error, error_bytes, "%s: %s is in it twice", path, pack->files[pack->by_name[i]].name);
      goto quiet;
    }

  size_t bounce_kib = BOUNCE_KIB;
  const char *asked = getenv("WII_DISC_PACK_BOUNCE_KB");
  if (asked && atoi(asked) > 0) bounce_kib = (size_t)atoi(asked);
  bounce_kib = bounce_kib < LEAST_BOUNCE_KIB ? LEAST_BOUNCE_KIB : bounce_kib > MOST_BOUNCE_KIB ? MOST_BOUNCE_KIB : bounce_kib;
  pack->bounce_bytes = bounce_kib << 10;
  // A compressed chunk is read whole into the buffer, so it holds the largest one.
  if (chunked && pack->bounce_bytes < (size_t)chunk_bytes + chunk_bytes / 128 + 1024) pack->bounce_bytes = (size_t)chunk_bytes + chunk_bytes / 128 + 1024;
  pack->bounce = malloc(pack->bounce_bytes);
  if (!pack->bounce) { problem = "out of memory"; goto failed; }
  free(owned);
  free(index);
  return pack;

failed:
  say(error, error_bytes, "%s: %s", path, problem);
quiet:
  free(owned);
  free(index);
  disc_pack_close(pack);
  return 0;
}

uint32_t disc_pack_file_count(const DiscPack *pack) { return pack->file_count; }
uint32_t disc_pack_part_count(const DiscPack *pack) { return pack->part_count; }
uint32_t disc_pack_version(const DiscPack *pack) { return pack->version; }
const char *disc_pack_name(const DiscPack *pack, int file) { return file >= 0 && (uint32_t)file < pack->file_count ? pack->files[file].name : 0; }
uint64_t disc_pack_size(const DiscPack *pack, int file) { return file >= 0 && (uint32_t)file < pack->file_count ? pack->files[file].size : 0; }
const void *disc_pack_bounce(const DiscPack *pack, size_t *bytes) {
  *bytes = pack->bounce_bytes;
  return pack->bounce;
}

static int search(const DiscPack *pack, const int *order, const char *name, int (*compare)(const char *, const char *)) {
  int low = 0, high = (int)pack->file_count;
  while (low < high) {
    int middle = low + (high - low) / 2, sign = compare(pack->files[order[middle]].name, name);
    if (!sign) return order[middle];
    if (sign < 0) low = middle + 1; else high = middle;
  }
  return -1;
}

static int find_as_is(const DiscPack *pack, const char *name) {
  int found = search(pack, pack->by_name, name, strcmp);
  return found >= 0 ? found : search(pack, pack->by_folded, name, folded_compare);
}

// Latin-1 bytes as UTF-8; 0 if there were none above 0x7f (nothing new to try).
static int latin1_as_utf8(const char *name, char *out, size_t room) {
  int changed = 0;
  size_t used = 0;
  for (const unsigned char *at = (const unsigned char *)name; *at; at++) {
    if (used + 3 > room) return 0;
    if (*at < 0x80) out[used++] = (char)*at;
    else out[used++] = (char)(0xc0 | *at >> 6), out[used++] = (char)(0x80 | (*at & 0x3f)), changed = 1;
  }
  out[used] = 0;
  return changed;
}

int disc_pack_find(const DiscPack *pack, const char *name) {
  if (!pack || !name) return -1;
  int found = find_as_is(pack, name);
  char converted[1024];
  if (found < 0 && latin1_as_utf8(name, converted, sizeof converted)) found = find_as_is(pack, converted);
  return found;
}

static int folder_index(const DiscPack *pack, const char *name) {
  int low = 0, high = (int)pack->folder_count;
  while (low < high) {
    int middle = low + (high - low) / 2, sign = strcmp(pack->folders[middle], name);
    if (!sign) return middle;
    if (sign < 0) low = middle + 1; else high = middle;
  }
  for (uint32_t i = 0; i < pack->folder_count; i++)
    if (!folded_compare(pack->folders[i], name)) return (int)i;
  return -1;
}

int disc_pack_is_folder(const DiscPack *pack, const char *name) { return pack && name && (!*name || folder_index(pack, name) >= 0); }

typedef struct {
  const char *leaf;
  int is_folder;
  uint64_t size;
} Child;
static int by_leaf(const void *a, const void *b) { return strcmp(((const Child *)a)->leaf, ((const Child *)b)->leaf); }

static int in_folder(const char *name, const char *folder, size_t folder_length) {
  if (parent_length(name) != folder_length) return 0;
  return !folder_length || (!strncmp(name, folder, folder_length) && name[folder_length] == '/');
}

int disc_pack_list(const DiscPack *pack, const char *name, void (*each)(void *, const char *, int, uint64_t), void *context) {
  if (!disc_pack_is_folder(pack, name)) return -1;
  const char *folder = *name ? pack->folders[folder_index(pack, name)] : "";  // Its true case.
  size_t length = strlen(folder);
  Child *children = malloc(((size_t)pack->file_count + pack->folder_count + 1) * sizeof *children);
  if (!children) return -1;
  int count = 0;
  for (uint32_t i = 0; i < pack->folder_count; i++)
    if (in_folder(pack->folders[i], folder, length)) children[count++] = (Child){pack->folders[i] + (length ? length + 1 : 0), 1, 0};
  for (uint32_t i = 0; i < pack->file_count; i++)
    if (in_folder(pack->files[i].name, folder, length)) children[count++] = (Child){pack->files[i].name + (length ? length + 1 : 0), 0, pack->files[i].size};
  qsort(children, (size_t)count, sizeof *children, by_leaf);
  for (int i = 0; i < count && each; i++) each(context, children[i].leaf, children[i].is_folder, children[i].size);
  free(children);
  return count;
}

// Part bytes into the pack's own buffer, then out: the reader never sees `out`.
static int read_part(DiscPack *pack, uint16_t part, uint64_t at, uint8_t *out, size_t bytes) {
  while (bytes) {
    size_t step = bytes < pack->bounce_bytes ? bytes : pack->bounce_bytes;
    if (reader(pack->parts[part], at, pack->bounce, step) != step) return 0;
    memcpy(out, pack->bounce, step);
    at += step, out += step, bytes -= step;
  }
  return 1;
}

static uint64_t now_ns(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}
static void add(_Atomic uint64_t *counter, uint64_t amount) { atomic_fetch_add_explicit(counter, amount, memory_order_relaxed); }

// Chunk `chunk` of a compressed file, `raw` bytes, into `into`: its stored bytes through the
// pack's buffer, then copied (a chunk stored raw) or decoded. 0 on a short read or a damaged chunk.
static int decode_chunk(DiscPack *pack, int file, uint32_t chunk, uint8_t *into, size_t raw) {
  const Entry *entry = &pack->files[file];
  uint32_t word = pack->chunk_words[entry->chunk_first + chunk];
  uint64_t at = pack->chunk_at[entry->chunk_first + chunk];
  size_t stored = word & ~RAW_CHUNK;
  uint64_t began = now_ns();
  if (reader(pack->parts[entry->part], at, pack->bounce, stored) != stored) return 0;
  uint64_t read_at = now_ns();
  add(&pack->stat_card_ns, read_at - began), add(&pack->stat_stored, stored);
  if (word & RAW_CHUNK) {
    memcpy(into, pack->bounce, raw);
    add(&pack->stat_raw_chunks, 1);
    return 1;
  }
  int good = 0;
#ifdef WII_DISC_PACK_ZSTD
  if (entry->method == METHOD_ZSTD) {
    size_t got = pack->dictionary_bytes
                     ? ZSTD_decompress_usingDict(pack->context, into, raw, pack->bounce, stored, pack->dictionary, pack->dictionary_bytes)
                     : ZSTD_decompressDCtx(pack->context, into, raw, pack->bounce, stored);
    good = !ZSTD_isError(got) && got == raw;
  }
#endif
#ifdef WII_DISC_PACK_LZ4
  if (entry->method == METHOD_LZ4)
    good = raw <= 0x7fffffff && LZ4_decompress_safe((const char *)pack->bounce, (char *)into, (int)stored, (int)raw) == (int)raw;
#endif
  if (!good) {
    fprintf(stderr, "disc pack: chunk %u of %s is damaged\n", chunk, entry->name);
    return 0;
  }
  uint64_t took = now_ns() - read_at, most = atomic_load_explicit(&pack->stat_decode_max_ns, memory_order_relaxed);
  add(&pack->stat_decode_ns, took), add(&pack->stat_chunks, 1), add(&pack->stat_decoded, raw);
  if (took > most) atomic_store_explicit(&pack->stat_decode_max_ns, took, memory_order_relaxed);
  int bucket = 0;  // Microseconds, by powers of two: [0] under 2, [1] under 4, ...
  for (uint64_t us = took / 1000; us > 1 && bucket < DISC_PACK_HISTOGRAM - 1; us >>= 1) bucket++;
  add(&pack->stat_histogram[bucket], 1);
  return 1;
}

static size_t chunk_raw_bytes(const DiscPack *pack, const Entry *entry, uint32_t chunk) {
  uint64_t start = (uint64_t)chunk * pack->chunk_bytes;
  return entry->size - start < pack->chunk_bytes ? (size_t)(entry->size - start) : pack->chunk_bytes;
}

static Slot *cached(DiscPack *pack, int file, uint32_t chunk) {
  for (int i = 0; i < CACHED_CHUNKS; i++)
    if (pack->slots[i].file == file && pack->slots[i].chunk == chunk) return &pack->slots[i];
  return 0;
}

// One chunk of a compressed file, decoded into a cache slot (kept for the reads after it).
static const Slot *chunk_of(DiscPack *pack, int file, uint32_t chunk) {
  Slot *slot = cached(pack, file, chunk);
  if (slot) {
    slot->used = ++pack->uses;
    add(&pack->stat_hits, 1);
    return slot;
  }
  slot = &pack->slots[0];
  for (int i = 1; i < CACHED_CHUNKS; i++)
    if (pack->slots[i].used < slot->used) slot = &pack->slots[i];
  size_t raw = chunk_raw_bytes(pack, &pack->files[file], chunk);
  slot->file = -1;
  if (!decode_chunk(pack, file, chunk, slot->data, raw)) return 0;
  slot->file = file, slot->chunk = chunk, slot->bytes = raw, slot->used = ++pack->uses;
  return slot;
}

size_t disc_pack_read(DiscPack *pack, int file, uint64_t offset, void *out, size_t bytes) {
  if (!pack || file < 0 || (uint32_t)file >= pack->file_count) return 0;
  const Entry *entry = &pack->files[file];
  if (offset >= entry->size) return 0;
  if (bytes > entry->size - offset) bytes = (size_t)(entry->size - offset);
  if (entry->method == METHOD_RAW) {
    uint64_t began = now_ns();
    if (!read_part(pack, entry->part, entry->offset + offset, out, bytes)) return 0;
    add(&pack->stat_card_ns, now_ns() - began), add(&pack->stat_stored, bytes), add(&pack->stat_out, bytes);
    return bytes;
  }
  size_t done = 0;
  while (done < bytes) {
    uint64_t at = offset + done;
    uint32_t chunk = (uint32_t)(at / pack->chunk_bytes);
    size_t inside = (size_t)(at - (uint64_t)chunk * pack->chunk_bytes), raw = chunk_raw_bytes(pack, entry, chunk);
    // A whole chunk the caller wants and the cache doesn't hold: decoded straight into its memory.
    // (A damaged chunk can leave part of it written there; the read comes back short, as it says.)
    if (!inside && bytes - done >= raw && !cached(pack, file, chunk)) {
      if (!decode_chunk(pack, file, chunk, (uint8_t *)out + done, raw)) break;
      add(&pack->stat_direct, 1);
      done += raw;
      continue;
    }
    const Slot *slot = chunk_of(pack, file, chunk);
    if (!slot) break;
    size_t step = slot->bytes - inside;
    if (step > bytes - done) step = bytes - done;
    memcpy((uint8_t *)out + done, slot->data + inside, step);
    done += step;
  }
  add(&pack->stat_out, done);
  return done;
}

void disc_pack_stats(const DiscPack *pack, DiscPackStats *stats) {
  memset(stats, 0, sizeof *stats);
  if (!pack) return;
  DiscPack *p = (DiscPack *)pack;  // Loads only.
#define LOAD(x) atomic_load_explicit(&p->x, memory_order_relaxed)
  stats->chunks = LOAD(stat_chunks), stats->decoded_bytes = LOAD(stat_decoded), stats->raw_chunks = LOAD(stat_raw_chunks), stats->direct = LOAD(stat_direct);
  stats->hits = LOAD(stat_hits), stats->stored_bytes = LOAD(stat_stored), stats->out_bytes = LOAD(stat_out);
  stats->card_ns = LOAD(stat_card_ns), stats->decode_ns = LOAD(stat_decode_ns), stats->decode_max_ns = LOAD(stat_decode_max_ns);
  for (int i = 0; i < DISC_PACK_HISTOGRAM; i++) stats->histogram[i] = LOAD(stat_histogram[i]);
#undef LOAD
  for (uint32_t i = 0; i < p->file_count; i++) stats->methods |= 1u << p->files[i].method;
}

uint64_t disc_pack_stats_percentile_us(const DiscPackStats *stats, int percent) {
  uint64_t total = 0, seen = 0;
  for (int i = 0; i < DISC_PACK_HISTOGRAM; i++) total += stats->histogram[i];
  if (!total) return 0;
  for (int i = 0; i < DISC_PACK_HISTOGRAM; i++) {
    seen += stats->histogram[i];
    if (seen * 100 >= total * (uint64_t)percent) return 2ull << i;  // The bucket's top.
  }
  return 2ull << (DISC_PACK_HISTOGRAM - 1);
}
