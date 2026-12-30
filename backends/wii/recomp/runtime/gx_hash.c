// See gx_hash.h.
#include "gx_hash.h"

#include <stdlib.h>
#include <string.h>

static int word_on(const char *name) {
  const char *value = getenv(name);
  return value && value[0] == '1';
}

int gx_fast_texture_hash(void) {
  static int on = -1;
  if (on < 0) on = word_on("WII_RECOMP_FAST_HASH");
  return on;
}

int gx_fast_key_hash(void) {
  static int on = -1;
  if (on < 0) on = word_on("WII_RECOMP_FAST_KEYS");
  return on;
}

uint64_t gx_hash_sampled_bytes(const uint8_t *data, uint32_t bytes) {
  uint64_t value = 1469598103934665603ull;
  for (uint32_t i = 0; i < bytes; i += 1 + bytes / 4096) value = (value ^ data[i]) * 1099511628211ull;
  return value;
}

// One step of a chain. The shift brings each change down from the high bits, which a multiply
// alone never does: without it a change in the top bit of two words in one hash cancelled out.
static inline uint64_t step_in(uint64_t chain, uint64_t word, uint64_t prime) {
  chain = (chain ^ word) * prime;
  return chain ^ chain >> 32;
}

// Chains are joined turned by different amounts: the same change in two chains with no step after
// it would otherwise leave them the same and cancel when joined.
static inline uint64_t joined(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t prime) {
  return step_in(step_in(step_in(a, b << 16 | b >> 48, prime), c << 32 | c >> 32, prime), d << 48 | d >> 16, prime);
}

static inline uint64_t word_at(const uint8_t *data, uint32_t at) {
  uint64_t word;
  memcpy(&word, data + at, sizeof word);
  return word;
}

// The same places as gx_hash_sampled_bytes, eight bytes read at each, in four chains that don't
// wait on each other. Each byte the one-byte hash reads is inside a word read here: places up to
// the last full word are read where they are, and the places past it are all inside that last
// word, read once. No word is read twice (the same word twice in a chain could take a change out
// again), and each step mixes high bits down (step_in).
// Where nothing catches writes (the Switch, WII_RECOMP_NO_WATCH), each texture drawn is hashed
// again every frame, and one long chain of multiplies was most of the commands thread's own work
// in a level (replay, null backend: 0.51 -> 0.37 ms a frame).
uint32_t gx_texture_hash_places(void) {
  static uint32_t places;
  if (!places) {
    const char *value = getenv("WII_RECOMP_HASH_PLACES");
    long asked = value ? strtol(value, 0, 10) : 0;
    places = asked >= 16 && asked <= 4096 ? (uint32_t)asked : 4096;
  }
  return places;
}

uint64_t gx_hash_sampled_words(const uint8_t *data, uint32_t bytes) { return gx_hash_sampled_words_at(data, bytes, 4096); }

uint64_t gx_hash_sampled_words_at(const uint8_t *data, uint32_t bytes, uint32_t most) {
  if (bytes < 8) return gx_hash_sampled_bytes(data, bytes);
  if (most < 16) most = 16;
  const uint64_t prime = 1099511628211ull;
  uint32_t step = 1 + bytes / most, last = bytes - 8, places = last / step + 1, k = 0;  // Places at or before `last`.
  uint64_t a = 1469598103934665603ull, b = 0x9e3779b97f4a7c15ull, c = 0xc2b2ae3d27d4eb4full, d = 0x165667b19e3779f9ull;
  for (; k + 4 <= places; k += 4) {
    a = step_in(a, word_at(data, k * step), prime);
    b = step_in(b, word_at(data, (k + 1) * step), prime);
    c = step_in(c, word_at(data, (k + 2) * step), prime);
    d = step_in(d, word_at(data, (k + 3) * step), prime);
  }
  for (; k < places; k++) a = step_in(a, word_at(data, k * step), prime);
  if ((places - 1) * step != last && places * step < bytes) b = step_in(b, word_at(data, last), prime);
  uint64_t value = joined(a, b, c, d, prime) ^ bytes;
  value ^= value >> 33, value *= 0xff51afd7ed558ccdull, value ^= value >> 33;  // Every bit down into the low ones too.
  return value;
}

uint32_t gx_hash_key_bytes(const uint8_t *bytes, uint32_t count) {
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < count; i++) hash = (hash ^ bytes[i]) * 16777619u;
  return hash;
}

// Eight bytes at a time in four chains. A program's key is about 800 bytes, hashed at every
// change of shader in a frame; one multiply a byte, each waiting on the last, was a tenth of the
// commands thread's own work in a level (replay, null backend). Only where a key sits in the
// table depends on it: finding one still compares every byte.
uint32_t gx_hash_key_words(const uint8_t *bytes, uint32_t count) {
  const uint64_t prime = 0x100000001b3ull;
  uint64_t a = 0xcbf29ce484222325ull, b = 0x9e3779b97f4a7c15ull, c = 0xc2b2ae3d27d4eb4full, d = 0x165667b19e3779f9ull, word;
  uint32_t i = 0;
  for (; i + 32 <= count; i += 32) {
    memcpy(&word, bytes + i, 8), a = step_in(a, word, prime);
    memcpy(&word, bytes + i + 8, 8), b = step_in(b, word, prime);
    memcpy(&word, bytes + i + 16, 8), c = step_in(c, word, prime);
    memcpy(&word, bytes + i + 24, 8), d = step_in(d, word, prime);
  }
  for (; i + 8 <= count; i += 8) memcpy(&word, bytes + i, 8), a = step_in(a, word, prime);
  for (; i < count; i++) a = step_in(a, bytes[i], prime);
  uint64_t value = joined(a, b, c, d, prime);
  return (uint32_t)(value ^ value >> 29 ^ value >> 47);  // The table takes the low bits: fold the high ones in.
}
