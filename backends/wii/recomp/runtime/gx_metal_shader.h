// Shader text for the Metal backend: the GLSL that gx_tev.c, gx_transform.c and gx_light.c
// write (see the note in gx_backend.h), made into SPIR-V by shaderc and then into the Metal
// Shading Language by SPIRV-Cross. Plain C with no Metal in it, so it can be tested alone.
//
// Where things land in Metal's argument tables, the same for both stages:
//   constant block n (GX_BLOCK(n))   buffer GX_METAL_FIRST_BLOCK + n
//   bounding box (GX_BOUNDING_BOX)   buffer GX_METAL_BOUNDING_BOX
//   texture map n (GX_MAP(n))        texture n and sampler n
//   vertex attribute at location n   attribute n, from buffer GX_METAL_VERTICES
// Each function is called main0.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum {
  GX_METAL_FIRST_BLOCK = 1, GX_METAL_BOUNDING_BOX = 8, GX_METAL_VERTICES = 30,
};

// The text each stage starts with, ahead of the backend-neutral text.
extern const char gx_metal_prefix[];

// The whole text a stage is compiled from, prefix included, in `source`. Returns its length.
size_t gx_metal_full_text(char *source, size_t size, const char *text);

// MSL for one stage (GX_STAGE_VERTEX or GX_STAGE_FRAGMENT) from its full text, in memory
// the caller frees, or 0 with what went wrong in `error`. Safe on several threads at once.
// `inputs`, if not 0, gets the vertex attribute locations a vertex stage reads, a bit each.
char *gx_metal_translate(int kind, const char *source, size_t bytes, uint32_t *inputs, char *error, size_t error_size);

// A 64-bit hash of a full text and its kind, never 0, for finding a stage again.
uint64_t gx_metal_text_hash(int kind, const char *source, size_t bytes);
