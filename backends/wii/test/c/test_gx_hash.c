// gx_hash.c on made-up bytes. The eight-byte texture hash must see every write the one-byte one
// sees (a change at any place that one reads changes it too), never read past the range, and
// not depend on where the bytes sit; the key hash must change with any one byte of a key.
// Built with the address and undefined-behaviour sanitizers, each range in a block of its
// exact size, so a read past the end stops the test.
//   test_gx_hash            the checks
//   test_gx_hash words      prints the two words as read (WII_RECOMP_FAST_HASH, WII_RECOMP_FAST_KEYS)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_hash.h"

static int failures;
#define CHECK(test) do { if (!(test)) { printf("FAILED line %d: %s\n", __LINE__, #test); failures++; } } while (0)

static uint32_t seed = 2463534242u;
static uint32_t next(void) {
  seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
  return seed;
}

static uint8_t *random_block(uint32_t bytes) {
  uint8_t *block = malloc(bytes ? bytes : 1);
  for (uint32_t i = 0; i < bytes; i++) block[i] = (uint8_t)next();
  return block;
}

// Each place the one-byte hash reads: a change there must change the eight-byte hash.
static void texture_sees_what_the_byte_hash_sees(uint32_t bytes) {
  uint8_t *block = random_block(bytes);
  uint64_t before = gx_hash_sampled_words(block, bytes);
  CHECK(gx_hash_sampled_words(block, bytes) == before);
  unsigned places = 0, missed = 0;
  for (uint32_t i = 0; i < bytes; i += 1 + bytes / 4096) {
    uint8_t kept = block[i], flip = (uint8_t)(1u << (next() & 7));
    block[i] ^= flip;
    uint64_t byte_after = gx_hash_sampled_bytes(block, bytes), word_after = gx_hash_sampled_words(block, bytes);
    block[i] = kept;
    places++;
    if (byte_after != gx_hash_sampled_bytes(block, bytes) && word_after == before) missed++;
  }
  if (missed) printf("FAILED %u bytes: %u of %u places changed unseen\n", bytes, missed, places);
  failures += missed != 0;
  // The same bytes anywhere in memory hash the same (reads at any alignment).
  uint8_t *moved = malloc(bytes + 7);
  for (int shift = 1; shift < 8; shift += 3) {
    memcpy(moved + shift, block, bytes);
    CHECK(gx_hash_sampled_words(moved + shift, bytes) == before);
  }
  free(moved);
  free(block);
}

// Two changes in the top bit of words in one hash (the last byte of each, as a multiply alone only
// carries changes upwards) must not cancel. Pairs of places the byte hash reads, all bits 7.
static void top_bits_twice_dont_cancel(uint32_t bytes) {
  uint8_t *block = random_block(bytes);
  uint64_t before = gx_hash_sampled_words(block, bytes);
  uint32_t step = 1 + bytes / 4096, places = (bytes - 1) / step + 1;
  unsigned missed = 0, tried = 0;
  for (int pair = 0; pair < 2000; pair++) {
    uint32_t x = (next() % places) * step, y = (next() % places) * step;
    if (x == y) continue;
    // The top byte of the word read at a place is seven bytes on, when that is still inside.
    uint32_t tx = x + 7 < bytes ? x + 7 : x, ty = y + 7 < bytes ? y + 7 : y;
    if (tx == ty) continue;
    block[tx] ^= 0x80, block[ty] ^= 0x80;
    missed += gx_hash_sampled_words(block, bytes) == before;
    block[tx] ^= 0x80, block[ty] ^= 0x80;
    tried++;
  }
  if (missed) printf("FAILED %u bytes: %u of %u pairs of top-bit changes cancelled\n", bytes, missed, tried);
  failures += missed != 0;
  free(block);
}

// Every byte of a key counts, for any length the table may have.
static void key_sees_every_byte(uint32_t count) {
  uint8_t *key = random_block(count);
  uint32_t before = gx_hash_key_words(key, count);
  unsigned missed = 0;
  for (uint32_t i = 0; i < count; i++) {
    for (int bit = 0; bit < 8; bit += bit == 6 ? 1 : 3) {  // Bits 0, 3, 6 and 7.
      key[i] ^= (uint8_t)(1u << bit);
      missed += gx_hash_key_words(key, count) == before;
      key[i] ^= (uint8_t)(1u << bit);
    }
  }
  // Top bits of two words at once (bytes 7 and 15 on, ...).
  for (uint32_t i = 7; i + 8 < count; i += 8) {
    key[i] ^= 0x80, key[i + 8] ^= 0x80;
    missed += gx_hash_key_words(key, count) == before;
    key[i] ^= 0x80, key[i + 8] ^= 0x80;
  }
  if (missed) printf("FAILED key of %u bytes: %u changes unseen\n", count, missed);
  failures += missed != 0;
  uint8_t *moved = malloc(count + 7);
  memcpy(moved + 3, key, count);
  CHECK(gx_hash_key_words(moved + 3, count) == before);
  free(moved);
  free(key);
}

// Keys a table holds should spread over its low bits: 4096 keys that differ in one place
// into 8192 slots, as gx_shader.c's half-full table would, fill most slots apart.
static void keys_spread(void) {
  enum { KEYS = 4096, SLOTS = 8192, BYTES = 800 };
  static uint8_t used[SLOTS];
  uint8_t key[BYTES];
  memset(key, 0, sizeof key);
  unsigned taken = 0;
  for (unsigned k = 0; k < KEYS; k++) {
    key[100 + (k % 7) * 97] = (uint8_t)k, key[700] = (uint8_t)(k >> 8);
    uint32_t slot = gx_hash_key_words(key, BYTES) & (SLOTS - 1);
    taken += !used[slot];
    used[slot] = 1;
  }
  // Random slots would leave about 3150 apart; anything far under means the low bits are poor.
  if (taken < 2900) printf("FAILED keys spread over %u slots only\n", taken);
  failures += taken < 2900;
}

// WII_RECOMP_HASH_PLACES: about `most` places read, each one seen when changed, 4096 the same as
// gx_hash_sampled_words, nothing read past the end (ASan run).
static void fewer_places(uint32_t bytes, uint32_t most) {
  uint8_t *block = random_block(bytes);
  if (most == 4096) CHECK(gx_hash_sampled_words_at(block, bytes, most) == gx_hash_sampled_words(block, bytes));
  uint64_t before = gx_hash_sampled_words_at(block, bytes, most);
  uint32_t step = 1 + bytes / most, seen = 0, places = 0;
  for (uint32_t at = 0; at < bytes; at += step) {  // The one-byte hash's places at this count.
    places++;
    block[at] ^= 0x5a;
    seen += gx_hash_sampled_words_at(block, bytes, most) != before;
    block[at] ^= 0x5a;
  }
  CHECK(seen == places);
  CHECK(places <= most + 1);
  CHECK(gx_hash_sampled_words_at(block, bytes, most) == before);
  free(block);
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "words")) {
    printf("%d %d %u\n", gx_fast_texture_hash(), gx_fast_key_hash(), gx_texture_hash_places());
    return 0;
  }
  static const uint32_t few_sizes[] = {8, 100, 4096, 65536 + 5};
  static const uint32_t mosts[] = {16, 128, 4096};
  for (size_t i = 0; i < sizeof few_sizes / sizeof *few_sizes; i++)
    for (size_t j = 0; j < 3; j++) fewer_places(few_sizes[i], mosts[j]);
  // Under eight bytes there is no word to read: the one-byte hash is the answer.
  for (uint32_t bytes = 0; bytes < 8; bytes++) {
    uint8_t *block = random_block(bytes);
    CHECK(gx_hash_sampled_words(block, bytes) == gx_hash_sampled_bytes(block, bytes));
    free(block);
  }
  static const uint32_t sizes[] = {8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100, 4095, 4096, 4097, 4103, 8191, 8192, 8199, 16383,
                                   32768, 65536 + 5, 131072, 262144 + 3, 1u << 20, (1u << 20) + 37, 3u << 20};
  for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) texture_sees_what_the_byte_hash_sees(sizes[i]);
  for (int i = 0; i < 40; i++) texture_sees_what_the_byte_hash_sees(8 + next() % 70000);
  static const uint32_t pair_sizes[] = {16, 64, 4096, 65536, 1u << 20};
  for (size_t i = 0; i < sizeof pair_sizes / sizeof *pair_sizes; i++) top_bits_twice_dont_cancel(pair_sizes[i]);
  static const uint32_t counts[] = {0, 1, 7, 8, 9, 31, 32, 33, 40, 63, 64, 65, 116, 677, 678, 794, 800, 801};
  for (size_t i = 0; i < sizeof counts / sizeof *counts; i++) key_sees_every_byte(counts[i]);
  keys_spread();
  if (!failures) printf("ok\n");
  return failures != 0;
}
