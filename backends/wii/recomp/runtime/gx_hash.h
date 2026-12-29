// Hashes the graphics files use to tell whether something changed (gx_texture.c) and where a
// key sits in a table (gx_shader.c). Plain functions of their bytes, tested on their own
// (test/c/test_gx_hash.c).
#pragma once
#include <stdint.h>

// Texture and palette bytes: at most about 4096 places spread over the range.
uint64_t gx_hash_sampled_bytes(const uint8_t *data, uint32_t bytes);  // One byte at each place.
uint64_t gx_hash_sampled_words(const uint8_t *data, uint32_t bytes);  // Eight at each (WII_RECOMP_FAST_HASH=1).
// The same at about `most` places (16 to 4096; gx_hash_sampled_words is 4096).
uint64_t gx_hash_sampled_words_at(const uint8_t *data, uint32_t bytes, uint32_t most);
// WII_RECOMP_HASH_PLACES=<16-4096> (read once; 4096 when unset or out of range): the places a texture's
// word hash reads. Dolphin's default reads 128 (SafeTextureCacheColorSamples) and runs this title right.
uint32_t gx_texture_hash_places(void);
int gx_fast_texture_hash(void);  // WII_RECOMP_FAST_HASH=1, read once.

// Table keys: every byte.
uint32_t gx_hash_key_bytes(const uint8_t *bytes, uint32_t count);  // One a step.
uint32_t gx_hash_key_words(const uint8_t *bytes, uint32_t count);  // Eight a step (WII_RECOMP_FAST_KEYS=1).
int gx_fast_key_hash(void);  // WII_RECOMP_FAST_KEYS=1, read once.
