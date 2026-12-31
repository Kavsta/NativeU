// Disc packs (disc_pack.c) and the drive reading one (drive.c), driven by
// test_recomp_disc_pack.py on made-up discs. Commands:
//   open  <index>                     "ok", or the reason it isn't opened
//   cat   <index> <name> <at> <bytes> the bytes, to stdout
//   find  <index> <name>              the name found, or "none"
//   ls    <index> <folder>            "d leaf" / "f leaf size" per child, or "not a folder"
//   bounce <index>                    reads every file with a watching reader: it is only
//                                     ever given the pack's buffer; a failing reader fails reads
//   drive <sys folder> <index> <disc bytes>  the drive reads the same disc from both, everywhere
//   dread <index> <disc offset> <bytes>      the drive's bytes, from the pack
//   stream <sys folder> <index> <disc bytes> as drive, by hashes of 4 MiB windows (a whole real disc)
//   reads <index> <name> <at:bytes>...       several reads of one file on one open pack, their bytes in turn
//   stats <index> <name> <at:bytes>...       the same reads, then the pack's counters (disc_pack_stats)
//   bench <index>                            pack_bench_one's line
#include <string.h>
#include "harness.h"
#include "disc_pack.h"
#include "drive.h"
#include "pack_bench.h"

static DiscPack *open_or_say(const char *index) {
  char error[1400];
  DiscPack *pack = disc_pack_open(index, error, sizeof error);
  if (!pack) printf("%s\n", error);
  return pack;
}

static void child(void *context, const char *leaf, int is_folder, uint64_t size) {
  (void)context;
  if (is_folder) printf("d %s\n", leaf); else printf("f %s %llu\n", leaf, (unsigned long long)size);
}

static const void *expected_into;
static size_t expected_room;
static int wrong_buffer, reads_seen, fail_after = -1;
static size_t watching_reader(void *file, uint64_t at, void *into, size_t bytes) {
  reads_seen++;
  if ((const char *)into < (const char *)expected_into || (const char *)into + bytes > (const char *)expected_into + expected_room) wrong_buffer++;
  if (fail_after >= 0 && reads_seen > fail_after) return bytes / 2;
  if (fseeko((FILE *)file, (off_t)at, SEEK_SET)) return 0;
  return fread(into, 1, bytes, (FILE *)file);
}

static uint64_t next_random(uint64_t *state) {
  *state = *state * 6364136223846793005ull + 1442695040888963407ull;
  return *state >> 33;
}

int main(int count, char **arguments) {
  if (count < 3) return 2;
  const char *command = arguments[1];
  if (!strcmp(command, "open")) {
    DiscPack *pack = open_or_say(arguments[2]);
    if (pack) printf("ok %u %u\n", disc_pack_file_count(pack), disc_pack_part_count(pack));
    disc_pack_close(pack);
    return 0;
  }
  if (!strcmp(command, "cat") && count == 6) {
    DiscPack *pack = open_or_say(arguments[2]);
    if (!pack) return 1;
    int file = disc_pack_find(pack, arguments[3]);
    size_t bytes = (size_t)strtoull(arguments[5], 0, 0);
    uint8_t *data = malloc(bytes ? bytes : 1);
    size_t got = disc_pack_read(pack, file, strtoull(arguments[4], 0, 0), data, bytes);
    fwrite(data, 1, got, stdout);
    free(data);
    disc_pack_close(pack);
    return 0;
  }
  if (!strcmp(command, "bench")) {
    char line[900];
    pack_bench_one(arguments[2], line, sizeof line);
    printf("%s\n", line);
    return 0;
  }
  if ((!strcmp(command, "reads") || !strcmp(command, "stats")) && count >= 5) {
    DiscPack *pack = open_or_say(arguments[2]);
    if (!pack) return 1;
    int file = disc_pack_find(pack, arguments[3]), quiet = !strcmp(command, "stats");
    for (int i = 4; i < count; i++) {
      char *colon = strchr(arguments[i], ':');
      if (!colon) return 2;
      uint64_t at = strtoull(arguments[i], 0, 0);
      size_t bytes = (size_t)strtoull(colon + 1, 0, 0);
      uint8_t *data = malloc(bytes ? bytes : 1);
      size_t got = disc_pack_read(pack, file, at, data, bytes);
      if (!quiet) fwrite(data, 1, got, stdout);
      free(data);
    }
    if (quiet) {
      DiscPackStats st;
      disc_pack_stats(pack, &st);
      uint64_t histogram = 0;
      for (int i = 0; i < DISC_PACK_HISTOGRAM; i++) histogram += st.histogram[i];
      printf("chunks %llu raw %llu direct %llu hits %llu stored %llu out %llu methods %u histogram %llu p50 %llu\n",
             (unsigned long long)st.chunks, (unsigned long long)st.raw_chunks, (unsigned long long)st.direct,
             (unsigned long long)st.hits, (unsigned long long)st.stored_bytes, (unsigned long long)st.out_bytes, st.methods,
             (unsigned long long)histogram, (unsigned long long)disc_pack_stats_percentile_us(&st, 50));
    }
    disc_pack_close(pack);
    return 0;
  }
  if (!strcmp(command, "find") && count == 4) {
    DiscPack *pack = open_or_say(arguments[2]);
    if (!pack) return 1;
    int file = disc_pack_find(pack, arguments[3]);
    printf("%s\n", file < 0 ? "none" : disc_pack_name(pack, file));
    disc_pack_close(pack);
    return 0;
  }
  if (!strcmp(command, "ls") && count == 4) {
    DiscPack *pack = open_or_say(arguments[2]);
    if (!pack) return 1;
    if (disc_pack_list(pack, arguments[3], child, 0) < 0) printf("not a folder\n");
    disc_pack_close(pack);
    return 0;
  }
  if (!strcmp(command, "bounce")) {
    DiscPack *pack = open_or_say(arguments[2]);
    if (!pack) return 1;
    expected_into = disc_pack_bounce(pack, &expected_room);
    CHECK(expected_into && expected_room >= 64 * 1024);
    disc_pack_set_reader(watching_reader);
    for (uint32_t i = 0; i < disc_pack_file_count(pack); i++) {
      uint64_t size = disc_pack_size(pack, (int)i);
      uint8_t *whole = malloc(size + 1), *again = malloc(size + 1);
      CHECK_EQ(disc_pack_read(pack, (int)i, 0, whole, (size_t)size), size);
      uint64_t state = i + 1;
      for (int round = 0; round < 40 && size; round++) {  // Random pieces match the whole read.
        uint64_t at = next_random(&state) % size, bytes = next_random(&state) % (size - at + 1);
        memset(again, 0xee, (size_t)bytes + 1);
        CHECK_EQ(disc_pack_read(pack, (int)i, at, again, (size_t)bytes), bytes);
        CHECK(!memcmp(again, whole + at, (size_t)bytes));
        CHECK_EQ(again[bytes], 0xee);  // Not a byte past what was asked.
      }
      CHECK_EQ(disc_pack_read(pack, (int)i, size, again, 16), 0);       // At the end: nothing.
      CHECK_EQ(disc_pack_read(pack, (int)i, size + 5, again, 16), 0);
      if (size) CHECK_EQ(disc_pack_read(pack, (int)i, size - 1, again, 16), 1);  // Cut at the end.
      free(whole);
      free(again);
    }
    CHECK(reads_seen > 0);
    CHECK_EQ(wrong_buffer, 0);
    CHECK_EQ(disc_pack_read(pack, -1, 0, &(uint8_t){0}, 1), 0);
    CHECK_EQ(disc_pack_read(pack, (int)disc_pack_file_count(pack), 0, &(uint8_t){0}, 1), 0);
    // A reader that comes up short fails the read, and never reports bytes it didn't read.
    int biggest = 0;
    for (uint32_t i = 1; i < disc_pack_file_count(pack); i++)
      if (disc_pack_size(pack, (int)i) > disc_pack_size(pack, biggest)) biggest = (int)i;
    uint64_t size = disc_pack_size(pack, biggest);
    uint8_t *data = malloc(size + 1);
    disc_pack_close(pack);  // Re-opened, so nothing comes from a chunk decoded before.
    pack = open_or_say(arguments[2]);
    expected_into = disc_pack_bounce(pack, &expected_room);
    fail_after = reads_seen;
    CHECK(disc_pack_read(pack, biggest, 0, data, (size_t)size) < size);
    fail_after = -1;
    disc_pack_close(pack);  // Re-opened: nothing from the failing reads is kept.
    pack = open_or_say(arguments[2]);
    CHECK_EQ(disc_pack_read(pack, biggest, 0, data, (size_t)size), size);
    free(data);
    disc_pack_set_reader(0);
    disc_pack_close(pack);
    return finish();
  }
  if (!strcmp(command, "drive") && count == 5) {
    uint64_t bytes = strtoull(arguments[4], 0, 0);
    uint8_t *folder = malloc(bytes), *packed = malloc(bytes);
    CHECK(drive_insert(arguments[2]));
    CHECK(!drive_is_pack());
    CHECK(drive_read(0, (uint32_t)bytes, folder));
    uint8_t folder_raw[0x100], packed_raw[0x100], folder_ticket[64], packed_ticket[64], folder_tmd[64], packed_tmd[64];
    CHECK(drive_read_raw(0, sizeof folder_raw, folder_raw));
    size_t ticket_bytes = drive_ticket(folder_ticket, sizeof folder_ticket), tmd_bytes = drive_tmd(folder_tmd, sizeof folder_tmd);
    CHECK(drive_insert(arguments[3]));
    CHECK(drive_has_disc());
    CHECK(drive_is_pack());
    CHECK(drive_read(0, (uint32_t)bytes, packed));
    CHECK(!memcmp(folder, packed, bytes));
    CHECK(drive_read_raw(0, sizeof packed_raw, packed_raw));
    CHECK(!memcmp(folder_raw, packed_raw, sizeof folder_raw));
    CHECK_EQ(drive_ticket(packed_ticket, sizeof packed_ticket), ticket_bytes);
    CHECK_EQ(drive_tmd(packed_tmd, sizeof packed_tmd), tmd_bytes);
    CHECK(!memcmp(folder_tmd, packed_tmd, tmd_bytes));
    uint64_t state = 7;
    uint8_t *piece = malloc(bytes);
    for (int round = 0; round < 300; round++) {  // Across files and the padding between them.
      uint64_t at = next_random(&state) % bytes, length = next_random(&state) % (bytes - at + 1);
      if (round % 3 == 0 && length > 64) length = next_random(&state) % 64;
      CHECK(drive_read(at, (uint32_t)length, piece));
      CHECK(!memcmp(piece, folder + at, length));
    }
    drive_eject();
    CHECK(!drive_has_disc());
    CHECK(!drive_is_pack());
    CHECK(!drive_read(0, 4, piece));
    free(folder), free(packed), free(piece);
    return finish();
  }
  if (!strcmp(command, "dread") && count == 5) {  // The drive's bytes at a disc offset, from a pack.
    uint32_t bytes = (uint32_t)strtoul(arguments[4], 0, 0);
    uint8_t *data = malloc(bytes ? bytes : 1);
    if (drive_insert(arguments[2]) && drive_read(strtoull(arguments[3], 0, 0), bytes, data)) fwrite(data, 1, bytes, stdout);
    free(data);
    return 0;
  }
  if (!strcmp(command, "stream") && count == 5) {  // As drive, for a whole real disc: in windows, by hash.
    enum { WINDOW = 4 << 20 };
    uint64_t bytes = strtoull(arguments[4], 0, 0), windows = (bytes + WINDOW - 1) / WINDOW;
    uint64_t *hashes = calloc(windows ? windows : 1, sizeof *hashes);
    uint8_t *window = malloc(WINDOW);
    for (int pass = 0; pass < 2; pass++) {
      CHECK(drive_insert(arguments[pass ? 3 : 2]));
      CHECK_EQ(drive_is_pack(), pass);
      for (uint64_t i = 0; i < windows; i++) {
        uint64_t at = i * WINDOW;
        uint32_t length = (uint32_t)(bytes - at < WINDOW ? bytes - at : WINDOW);
        uint64_t hash = 0xcbf29ce484222325ull;
        if (!drive_read(at, length, window)) { printf("read failed at %llx\n", (unsigned long long)at); failures++; break; }
        for (uint32_t k = 0; k < length; k++) hash = (hash ^ window[k]) * 0x100000001b3ull;
        if (!pass) hashes[i] = hash;
        else if (hashes[i] != hash) { printf("differs in %llx..+%x\n", (unsigned long long)at, length); failures++; }
      }
    }
    printf("%llu windows\n", (unsigned long long)windows);
    drive_eject();
    return finish();
  }
  return 2;
}
