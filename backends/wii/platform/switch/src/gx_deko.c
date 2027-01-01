// SPDX-License-Identifier: MPL-2.0
// Switch: the deko3d graphics backend (gx_backend.h), WII_RECOMP_RENDERER=deko, the default on Horizon.
//
// What it does, in the same shape as gx_gl.c and gx_metal.m:
// - The picture (EFB) is one RGBA8 + ZF32 pair at EFB_SCALE, drawn into all the time, stored top row
//   first. deko3d with DkDeviceFlags_OriginUpperLeft maps OpenGL's clip space (y up) onto it with a
//   plain positive viewport, so the runtime's shaders run as they are and the game's rectangles are
//   used unchanged (gx_deko_logic.c, deko_viewport). Depth is 0..1, as the Vulkan prefix's GX_DEPTH.
// - Shaders: Horizon has no compiler, so every text comes from a pack built on the build machine
//   (tools/wii_recipe_texts + tools/wii_dksh_pack.py: GLSL -> uam -> DKSH), sdmc:/wii_recomp/shaders.dkp,
//   looked up by the text's key (nx_glsl_key). A text the pack lacks is written to glsl/ (gx_nx.c's
//   dump) and its draws are skipped and counted, so the next pack has it.
// - Each frame has its own slot (two): command memory, and rings for vertices, constant blocks and
//   texture uploads, reused once the GPU has finished the frame that used the slot (a fence). A ring
//   that fills mid frame submits and waits for the GPU, then starts again.
// - Textures live in an image heap (32 MiB chunks, gx_deko_logic.c's DekoHeap). An upload always goes
//   to new memory with a new descriptor, so draws sent earlier keep the old picture; the old memory
//   and descriptor are let go once the frame is finished on the GPU.
// - Copies from the picture are 2D-engine blits (scaled, filtered when smooth); depth copies keep
//   ZF32 and read as d, d, d, 1 through the descriptor's swizzle, as are a color copy's channels.
// - Transfers (uploads, blits, read backs) sit between full barriers with the texture cache
//   invalidated, and descriptor writes go in the command stream (dkCmdBufPushData) followed by a
//   barrier before the next draw: the deko3d practice the SWHD fork's renderer uses on real hardware
//   (runtime/src/gfx/deko, MPL-2.0; no code taken from it, only those rules).
// - Read backs copy into CPU-visible memory and hand out a ticket per fence.
// - Present: a linear blit of the shown part of the picture onto the 1280x720 screen.
//
// Not here yet (named where hit): the bounding box (no storage buffers: gx_efb.c names the gap), the
// copy filter (named by gx_copy.c, as on Vulkan).
//
// Settings (env.txt): NX_WII_SHOTS=n,n,...  presents to save as frames/frame_<n>.ppm (the shown
// picture at the Wii's size); NX_WII_SWAP_INTERVAL (1; dev builds only, nx_dev.h); NX_WII_ZCULL=1 lets the GPU keep zcull;
// NX_WII_FRONT=cw turns the facing over (a bring-up switch); NX_WII_SHADER_PACK another pack.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <switch.h>
#include <deko3d.h>

#include "../../../recomp/runtime/gx_backend.h"
#include "../../../recomp/runtime/gx_shot.h"
#include "../../../recomp/runtime/gx_zones.h"
#include "gx_deko_logic.h"
#include "nx_dev.h"
#include "nx_census.h"
#include "nx_wii.h"
#include "nx_remote.h"
#include "nxfps.h"

enum {
  SLOTS = 2, SWAP_IMAGES = 2, SCREEN_WIDTH = 1280, SCREEN_HEIGHT = 720,
  UPLOAD_PITCH_ALIGN = 64, UPLOAD_LEVEL_ALIGN = 512,
  MIN_VERTEX_RING = 8 << 20, CONSTANT_RING = 4 << 20, STAGING_RING = 16 << 20, MOST_WRITTEN = 16,
  COMMAND_BYTES = 1 << 20, CODE_BYTES = 4 << 20, CHUNK_BYTES = 32 << 20, MOST_CHUNKS = 24,
  READ_BYTES = 24 << 20, READ_SLOTS = 16,
  IMAGE_DESCRIPTORS = 8192, SAMPLER_DESCRIPTORS = 1024, DESCRIPTOR_BYTES = 32,
  MOST_STAGES = 8192, MOST_PROGRAMS = 16384, MOST_RETIRED = 16384, MOST_EXTRA = 16, MOST_LOCATIONS = 32,
};

typedef struct {
  DkImage image;
  int chunk;  // -1: none.
  uint32_t at, bytes;
} Image;

struct GxTexture {
  Image image;
  uint32_t width, height, levels;
  int depth;       // ZF32, read as d, d, d, 1.
  int descriptor;  // Image descriptor slot, 0 for none.
  GxChannels channels;
};

typedef struct {
  DkMemBlock data;
  DekoRing vertices, constants, staging;
  DkMemBlock command;
  DkMemBlock upload;  // STAGING_RING of texture pictures on their way in (an image block: pitch-linear sources).
  DkMemBlock extra[MOST_EXTRA];
  int extra_count;
  DkFence fence;
  uint64_t frame;  // The frame last recorded in it, 0 if none.
  int signalled;   // Its fence was signalled after that frame (frame 0 counts too).
} Slot;

typedef struct {
  uint64_t key;
  DkShader shader;
  int ok;
} Stage;

typedef struct { GxStage vertex, fragment; } Program;

typedef struct {
  uint64_t frame;
  int chunk, descriptor;  // chunk -1: a descriptor only.
  uint32_t at, bytes;
} Retired;

static DkDevice device;
static DkQueue queue;
static DkCmdBuf cmd;
static DkMemBlock code_block, descriptor_block, read_block, efb_block, swap_block;
static DkSwapchain swapchain;
static DkImage efb_color, efb_depth, swap_images[SWAP_IMAGES];
static DkImageView efb_color_view, efb_depth_view;
static uint32_t efb_width, efb_height;
static Slot slots[SLOTS];
static Slot *slot;
static uint64_t frame = 1, completed;
static int started, front_cw;
// Holds the largest draw (MAX_VERTICES vertices), set at start.
static uint32_t VERTEX_RING = MIN_VERTEX_RING;

static struct { DkMemBlock block; DekoHeap *heap; } chunks[MOST_CHUNKS];
static int chunk_count;
static Retired retired[MOST_RETIRED];
static int retired_count;

static uint8_t *pack_data;
static DekoPack pack;
static uint32_t code_used;
static Stage stages[MOST_STAGES];
static unsigned stage_count;
static Program programs[MOST_PROGRAMS];
static unsigned program_count;

static int free_descriptors[IMAGE_DESCRIPTORS], free_descriptor_count, next_descriptor = 1;
static struct { uint64_t key; int id; } samplers[SAMPLER_DESCRIPTORS * 2];
static int sampler_count;

// What the game set, and what's bound on the GPU.
static size_t vertex_bytes;
static uint32_t first_vertex;
static int vertices_ready;
static GxShader program_wanted, program_bound;
static GxRenderState state_wanted;
static int state_dirty = 1;
static DkViewport viewport_wanted;
static DkScissor scissor_wanted;
static int viewport_dirty = 1, scissor_dirty = 1;
static struct { uint8_t data[GX_CONSTANT_BYTES]; size_t bytes; int dirty; } blocks[GX_CONSTANT_BLOCKS];
static GxTexture *map_texture[MAX_TEXTURE_MAPS];
static int map_sampler[MAX_TEXTURE_MAPS];
static uint64_t map_sampling[MAX_TEXTURE_MAPS];  // The GxSampling bytes, for the draw log.
static unsigned draw_log_present;  // NX_WII_DEKO_DRAW_LOG=n: every draw of picture n, for finding a wrong one.
static DkResHandle map_bound[MAX_TEXTURE_MAPS];
static int maps_dirty = 1, targets_dirty = 1;
static DkVtxAttribState attributes[MOST_LOCATIONS];
static int attribute_count;
// Barriers owed: after transfers before the next draw, descriptors written, and 3D work since a transfer.
static int one_stage_blocks;  // NX_WII_DEKO_ONE_STAGE=1 (deko_block_stages).
static int transfer_pending, descriptors_written, drawn_since_transfer = 1, shaders_loaded;
// Images written by transfers since the last barrier: a transfer touching one waits for it first.
static DkGpuAddr written[MOST_WRITTEN];
static int written_count;

static struct {
  uint64_t presents, draws, skipped, missing_stages, uploads, upload_bytes, copies, reads, flushes;
  uint64_t no_memory, last_tick, reads_evicted;
} counts;
static DekoReadCounts read_counts;  // waits = the GPU still running when the bytes were asked for.

// What ran out, counted apart, and the first few of each in the log with their size.
enum { NO_MEMORY_IMAGE_SIZE, NO_MEMORY_IMAGE_HEAP, NO_MEMORY_DESCRIPTOR, NO_MEMORY_UPLOAD, NO_MEMORY_VERTEX, NO_MEMORY_READ, NO_MEMORY_KINDS };
static const char *const no_memory_names[NO_MEMORY_KINDS] = {"image size", "image heap", "descriptors", "upload", "vertices", "read-back"};
static uint64_t no_memory_kind[NO_MEMORY_KINDS];

static void no_memory_for(int kind, uint32_t width, uint32_t height) {
  counts.no_memory++;
  if (++no_memory_kind[kind] <= 3) nx_wii_log("graphics: out of memory (%s) for %ux%u", no_memory_names[kind], width, height);
}

static struct {
  unsigned ticket;
  DkFence fence;
  int pending, pick;
  uint32_t at, bytes;
  int width, height, area_width, area_height;
  uint8_t *picked;
  size_t picked_size;
} reads[READ_SLOTS];
static DekoHeap *read_heap;
static unsigned next_ticket = 1;

static uint64_t shots[32];
static int shot_count;
// The picture chord (nx_pads.c, NX_WII_SHOT_CHORD=1): asked for from the game's thread, taken here.
static atomic_int shot_asked, shots_taken_by_chord;

int nx_wii_shot_request(void) {
  if (atomic_load(&shots_taken_by_chord) + atomic_load(&shot_asked) >= NX_WII_SHOT_CHORD_MAX) return 0;
  atomic_fetch_add(&shot_asked, 1);
  return 1;
}

// ---- memory ----

static DkMemBlock block_make(uint32_t bytes, uint32_t flags) {
  DkMemBlockMaker maker;
  dkMemBlockMakerDefaults(&maker, device, (bytes + DK_MEMBLOCK_ALIGNMENT - 1) & ~(uint32_t)(DK_MEMBLOCK_ALIGNMENT - 1));
  maker.flags = flags;
  DkMemBlock block = dkMemBlockCreate(&maker);
  if (!block) {
    nx_wii_log("graphics: stop: no memory for a block of %u bytes", bytes);
    abort();
  }
  return block;
}

static void add_command_memory(void *user, DkCmdBuf buffer, size_t at_least) {
  (void)user;
  if (slot->extra_count == MOST_EXTRA) {
    nx_wii_log("graphics: stop: command memory used up in one frame");
    abort();
  }
  uint32_t bytes = at_least > COMMAND_BYTES ? (uint32_t)at_least : COMMAND_BYTES;
  DkMemBlock more = block_make(bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  slot->extra[slot->extra_count++] = more;
  dkCmdBufAddMemory(buffer, more, 0, dkMemBlockGetSize(more));
}

// NX_WII_DEKO_TRACE=n: log every backend call until n pictures were shown (finding a hang).
static int trace_presents = -1;
static int upload_by_copy = 1;  // Unless NX_WII_DEKO_UPLOAD=blit (see texture_upload).
static int tiles_matched = 1;  // deko_tile_height's tiles; NX_WII_DEKO_TILES=0 leaves deko3d's own pick.
#define TRACE(name) do { if (trace_presents > 0 && counts.presents < (unsigned)trace_presents) nx_wii_log("deko: %s", name); } while (0)

static void debug_message(void *user, const char *context, DkResult result, const char *message) {
  (void)user;
  nx_wii_log("deko3d: %s: %s (%d)", context, message, (int)result);
}

static int image_alloc(Image *image, uint32_t width, uint32_t height, uint32_t levels, DkImageFormat format, uint32_t flags) {
  DkImageLayoutMaker maker;
  dkImageLayoutMakerDefaults(&maker, device);
  maker.flags = flags;
  maker.format = format;
  maker.dimensions[0] = width, maker.dimensions[1] = height, maker.dimensions[2] = 1;
  maker.mipLevels = levels;
  if (tiles_matched && !(flags & DkImageFlags_PitchLinear)) {
    maker.flags |= DkImageFlags_CustomTileSize;
    maker.tileSize = deko_tile_height(height);
  }
  DkImageLayout layout;
  dkImageLayoutInitialize(&layout, &maker);
  uint64_t size = dkImageLayoutGetSize(&layout);
  uint32_t alignment = dkImageLayoutGetAlignment(&layout);
  if (size > CHUNK_BYTES) {
    no_memory_for(NO_MEMORY_IMAGE_SIZE, width, height);
    return 0;
  }
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < chunk_count; i++) {
      uint32_t at = deko_heap_alloc(chunks[i].heap, (uint32_t)size, alignment);
      if (at == UINT32_MAX) continue;
      dkImageInitialize(&image->image, &layout, chunks[i].block, at);
      image->chunk = i, image->at = at, image->bytes = (uint32_t)size;
      return 1;
    }
    if (pass || chunk_count == MOST_CHUNKS) break;
    chunks[chunk_count].block = block_make(CHUNK_BYTES, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    chunks[chunk_count].heap = malloc(sizeof(DekoHeap));
    deko_heap_init(chunks[chunk_count].heap, CHUNK_BYTES);
    chunk_count++;
  }
  no_memory_for(NO_MEMORY_IMAGE_HEAP, width, height);
  return 0;
}

// Let go once the GPU is done with the frame being recorded.
static void retire(int chunk, uint32_t at, uint32_t bytes, int descriptor) {
  if (retired_count == MOST_RETIRED) return;  // Leaked rather than reused too early.
  retired[retired_count++] = (Retired){frame, chunk, descriptor, at, bytes};
}

static void release_finished(void) {
  int kept = 0;
  for (int i = 0; i < retired_count; i++) {
    Retired *one = &retired[i];
    if (one->frame > completed) {
      retired[kept++] = *one;
      continue;
    }
    if (one->chunk >= 0) deko_heap_free(chunks[one->chunk].heap, one->at, one->bytes);
    if (one->descriptor > 0) free_descriptors[free_descriptor_count++] = one->descriptor;
  }
  retired_count = kept;
}

static int descriptor_take(void) {
  if (free_descriptor_count) return free_descriptors[--free_descriptor_count];
  if (next_descriptor < IMAGE_DESCRIPTORS) return next_descriptor++;
  no_memory_for(NO_MEMORY_DESCRIPTOR, 0, 0);
  return 0;
}

static DkGpuAddr image_descriptors(void) { return dkMemBlockGetGpuAddr(descriptor_block); }
static DkGpuAddr sampler_descriptors(void) { return image_descriptors() + IMAGE_DESCRIPTORS * DESCRIPTOR_BYTES; }

// Adjacent strips can share one indexed draw when all bindings match.
// Indices live beside the vertex data in the same fenced slot. An explicit
// restart preserves winding, unlike concatenating the original vertices.
static int batch_strips, stage_indices;
// Avoid alternating tiny uncached index and vertex stores on every strip.
static uint32_t pending_indices[8192];
static uint32_t index_bytes, index_used, strip_start, strip_count;
static uint64_t strips_joined, strip_batches;

static void flush_strips(void) {
  if (!strip_count) return;
  if (stage_indices) {
    uint8_t *data = dkMemBlockGetCpuAddr(slot->data);
    memcpy(data + VERTEX_RING + CONSTANT_RING + strip_start * sizeof(uint32_t),
           pending_indices, strip_count * sizeof(uint32_t));
  }
  dkCmdBufDrawIndexed(cmd, DkPrimitive_TriangleStrip, strip_count, 1, strip_start, 0, 0);
  strip_count = 0;
  strip_batches++;
}

static void append_strip(uint32_t first, uint32_t count) {
  // Every vertex range is consumed once and each strip needs at most one
  // extra index. If the ring is exhausted, keep the original draw.
  if (stage_indices && (uint64_t)strip_count + count + 1 > sizeof pending_indices / sizeof *pending_indices) {
    flush_strips();
    if (count > sizeof pending_indices / sizeof *pending_indices) {
      dkCmdBufDraw(cmd, DkPrimitive_TriangleStrip, count, 1, first, 0);
      return;
    }
  }
  if ((uint64_t)index_used + count + 1 > index_bytes / sizeof(uint32_t)) {
    flush_strips();
    dkCmdBufDraw(cmd, DkPrimitive_TriangleStrip, count, 1, first, 0);
    return;
  }
  uint8_t *data = dkMemBlockGetCpuAddr(slot->data);
  uint32_t *indices = (uint32_t *)(data + VERTEX_RING + CONSTANT_RING);
  uint32_t pos = index_used;
  if (stage_indices) indices = pending_indices, pos = strip_count;
  if (strip_count) {
    indices[pos++] = UINT32_MAX;
    index_used++;
    strips_joined++;
  } else strip_start = index_used;
  for (uint32_t i = 0; i < count; i++) indices[pos++] = first + i;
  index_used += count;
  strip_count = index_used - strip_start;
}

// A new descriptor for the texture's image as it is now: its channels, or d, d, d, 1 for depth.
static void describe(GxTexture *texture) {
  if (texture->descriptor) retire(-1, 0, 0, texture->descriptor);
  texture->descriptor = descriptor_take();
  if (!texture->descriptor) return;
  DkImageView view;
  dkImageViewDefaults(&view, &texture->image.image);
  if (texture->depth) {
    view.swizzle[0] = view.swizzle[1] = view.swizzle[2] = DkImageSwizzle_Red;
    view.swizzle[3] = DkImageSwizzle_One;
  } else {
    view.swizzle[0] = deko_swizzle(texture->channels.red), view.swizzle[1] = deko_swizzle(texture->channels.green);
    view.swizzle[2] = deko_swizzle(texture->channels.blue), view.swizzle[3] = deko_swizzle(texture->channels.alpha);
  }
  DkImageDescriptor descriptor;
  dkImageDescriptorInitialize(&descriptor, &view, false, false);
  flush_strips();
  dkCmdBufPushData(cmd, image_descriptors() + (DkGpuAddr)texture->descriptor * DESCRIPTOR_BYTES, &descriptor, sizeof descriptor);
  descriptors_written = 1;
  maps_dirty = 1;
}

static void texture_drop_image(GxTexture *texture) {
  if (texture->image.chunk >= 0) retire(texture->image.chunk, texture->image.at, texture->image.bytes, 0);
  texture->image.chunk = -1;
}

// ---- frames and submits ----

static void all_dirty(void) {
  state_dirty = viewport_dirty = scissor_dirty = maps_dirty = targets_dirty = 1;
  program_bound = 0;
  for (int i = 0; i < GX_CONSTANT_BLOCKS; i++) blocks[i].dirty = blocks[i].bytes != 0;
  for (int i = 0; i < MAX_TEXTURE_MAPS; i++) map_bound[i] = 0;
}

// Everything a command list starts from: nothing is assumed to carry from one list to the next.
static void bind_basics(void) {
  if (batch_strips) {
    dkCmdBufBindIdxBuffer(cmd, DkIdxFormat_Uint32, dkMemBlockGetGpuAddr(slot->data) + VERTEX_RING + CONSTANT_RING);
    dkCmdBufSetPrimitiveRestart(cmd, true, UINT32_MAX);
  }
  dkCmdBufBindImageDescriptorSet(cmd, image_descriptors(), IMAGE_DESCRIPTORS);
  dkCmdBufBindSamplerDescriptorSet(cmd, sampler_descriptors(), SAMPLER_DESCRIPTORS);
  if (attribute_count) dkCmdBufBindVtxAttribState(cmd, attributes, (uint32_t)attribute_count);
  DkVtxBufferState buffer = {(uint32_t)vertex_bytes, 0};
  dkCmdBufBindVtxBufferState(cmd, &buffer, 1);
  dkCmdBufBindVtxBuffer(cmd, 0, dkMemBlockGetGpuAddr(slot->data), VERTEX_RING);
  all_dirty();
}

static void slot_rings_reset(void) {
  index_used = 0;
  slot->vertices = (DekoRing){VERTEX_RING, 0};
  slot->constants = (DekoRing){CONSTANT_RING, 0};
  slot->staging = (DekoRing){STAGING_RING, 0};
}

// A fence wait that ends the run (nx_remote.h, NX_WII_GPU_HANG_S) when the GPU never signals: a run
// nobody watches must not hang the console. Waits in 1 s parts; 0 seconds = for ever, the old way.
static DkResult fence_wait(DkFence *fence, const char *where) {
  double limit = nx_remote_gpu_hang_s();
  if (limit <= 0) return dkFenceWait(fence, -1);
  for (double waited = 0;; waited += 1) {
    DkResult done = dkFenceWait(fence, 1000000000ll);
    if (done != DkResult_Timeout) return done;
    if (waited + 1 >= limit) {
      char detail[96];
      snprintf(detail, sizeof detail, "GPU fence (%s) not signalled in %.0f s", where, limit);
      nx_remote_leave(NX_END_GPU_HANG, 0, detail);
      return dkFenceWait(fence, -1);  // Not a remote run's way out: wait as before.
    }
  }
}

// NX_WII_PROF_SPLIT=1 (dev builds, nx_wii_prof_split): each frame slot's list starts with a top-of-pipe
// timestamp and its present ends with an end-of-work one, into a small CPU-readable block; once the slot's
// fence is signalled the span is read (frame_begin), and every 5 s present prints the "[prof]" lines (GPU ms
// a picture, the zones' game / gx split). Off: no block, no reports, one test a frame.
enum { PROF_REPORT_BYTES = 16, PROF_LOG_NS = 5000000000ull };
static int prof_split;
static DkMemBlock prof_block;
static NxProfGpu prof_gpu;
static uint64_t prof_zone_ticks[ZONE_COUNT], prof_since, prof_pictures;

static void prof_start(void) {
  prof_split = nx_wii_prof_split();
  if (!prof_split) return;
  prof_block = block_make(SLOTS * 2 * PROF_REPORT_BYTES, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  memset(dkMemBlockGetCpuAddr(prof_block), 0, SLOTS * 2 * PROF_REPORT_BYTES);
  prof_since = armGetSystemTick();
  nx_wii_log("[prof] GPU timestamps and the game / gx split on (NX_WII_PROF_SPLIT=1, dev build)");
}

// The timestamp field of a slot's report (a four-word report: payload, then the 64-bit timestamp).
static volatile uint64_t *prof_report(int slot_index, int end) {
  return (volatile uint64_t *)((uint8_t *)dkMemBlockGetCpuAddr(prof_block) + (slot_index * 2 + end) * PROF_REPORT_BYTES + 8);
}
static DkGpuAddr prof_report_gpu(int slot_index, int end) {
  return dkMemBlockGetGpuAddr(prof_block) + (DkGpuAddr)(slot_index * 2 + end) * PROF_REPORT_BYTES;
}

// After the slot's fence: its last frame's span, then both reports cleared for the next.
static void prof_read_slot(void) {
  int index = (int)(slot - slots);
  volatile uint64_t *begin = prof_report(index, 0), *end = prof_report(index, 1);
  nx_wii_prof_gpu_add(&prof_gpu, *begin ? dkTimestampToNs(*begin) : 0, *end ? dkTimestampToNs(*end) : 0);
  *begin = *end = 0;
}

static void prof_log(void) {
  prof_pictures++;
  uint64_t now = armGetSystemTick();
  if (now - prof_since < armNsToTicks(PROF_LOG_NS)) return;
  double ms[ZONE_COUNT], scale = 1000.0 / gx_zone_tick_hz() / (double)prof_pictures;
  for (int zone = 0; zone < ZONE_COUNT; zone++) {
    uint64_t ticks = atomic_load_explicit(&gx_zone_ticks[zone], memory_order_relaxed);
    ms[zone] = (double)(ticks - prof_zone_ticks[zone]) * scale;
    prof_zone_ticks[zone] = ticks;
  }
  char text[768];
  if (gx_zones_on >= 2) {
    gx_zones_format(ms, text, sizeof text);
    nx_wii_log_soon("%s", text);
  }
  nx_wii_prof_format(ms, ZONE_COUNT, &prof_gpu, text, sizeof text);
  for (char *line = text, *next; *line; line = next) {
    next = strchr(line, '\n');
    if (!next) break;
    *next++ = 0;
    nx_wii_log_soon("%s", line);
  }
  prof_gpu = (NxProfGpu){0};
  prof_pictures = 0;
  prof_since = now;
}

static void frame_begin(void) {
  TRACE("frame_begin");
  slot = &slots[frame % SLOTS];
  if (slot->signalled) {
    uint64_t waited = nx_census_start();
    int zone = gx_zone_enter(ZONE_GX_FENCE);
    fence_wait(&slot->fence, "frame slot");
    gx_zone_leave(zone);
    nx_census_add(NX_CENSUS_FENCE, waited, 0);
    if (slot->frame > completed) completed = slot->frame;
    release_finished();
    if (prof_split) prof_read_slot();
  }
  for (int i = 0; i < slot->extra_count; i++) dkMemBlockDestroy(slot->extra[i]);
  slot->extra_count = 0;
  slot->frame = frame;
  slot_rings_reset();
  dkCmdBufClear(cmd);
  dkCmdBufAddMemory(cmd, slot->command, 0, dkMemBlockGetSize(slot->command));
  if (prof_split) dkCmdBufReportCounter(cmd, DkCounter_TimestampPipelineTop, prof_report_gpu((int)(slot - slots), 0));
  bind_basics();
}

static void submit(void) { flush_strips(); dkQueueSubmitCommands(queue, dkCmdBufFinishList(cmd)); }

// NX_WII_GPU_KICK=<draws> (nx_wii_gpu_kick_word; off by default): the frame's commands so far are
// handed to the GPU every that many draws and after each picture copy, without waiting, so it
// starts on the frame while the game is still making it, rather than at the first read back or
// at present (PrimeTrilogyNX's batching). The next list starts from nothing, as after a read back.
static unsigned kick_every, draws_since_kick;
static void kick(void) {
  uint64_t started_at = nx_census_start();
  submit();
  dkQueueFlush(queue);
  bind_basics();
  draws_since_kick = 0;
  nx_census_add(NX_CENSUS_KICK, started_at, 0);
}

// A ring of this frame is full: everything so far is drawn, then the frame's rings start again.
static void flush_wait(void) {
  TRACE("flush_wait");
  counts.flushes++;
  uint64_t waited = nx_census_start();
  submit();
  dkQueueWaitIdle(queue);
  nx_census_add(NX_CENSUS_FLUSH, waited, 0);
  written_count = 0;
  completed = frame;  // Whatever was retired so far is no longer read.
  release_finished();
  slot_rings_reset();
  bind_basics();
}

static int was_written(const DkImage *image) {
  if (!image) return 0;
  if (written_count > MOST_WRITTEN) return 1;  // Lost count: any might be.
  DkGpuAddr at = dkImageGetGpuAddr(image);
  for (int i = 0; i < written_count; i++) {
    if (written[i] == at) return 1;
  }
  return 0;
}

// A transfer reading `from` and writing `to` (either may be 0): it waits for the 3D work before it,
// and for an earlier transfer that wrote either image (a copy then its read back, an upload then a blit).
static void transfer_begin(const DkImage *from, const DkImage *to) {
  flush_strips();
  if (drawn_since_transfer || was_written(from) || was_written(to)) {
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    written_count = 0;
  }
  drawn_since_transfer = 0;
}
static void transfer_end(const DkImage *to) {
  transfer_pending = 1;
  if (!to) return;
  if (written_count < MOST_WRITTEN) written[written_count++] = dkImageGetGpuAddr(to);
  else written_count = MOST_WRITTEN + 1;
}

static void before_3d(void) {
  if (transfer_pending) {
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    transfer_pending = 0;
    written_count = 0;
  }
  if (shaders_loaded) {  // deko3d invalidates the shader caches only at a queue flush.
    dkCmdBufBarrier(cmd, DkBarrier_None, DkInvalidateFlags_Shader);
    shaders_loaded = 0;
  }
  if (descriptors_written) {
    dkCmdBufBarrier(cmd, DkBarrier_Primitives, DkInvalidateFlags_Descriptors);
    descriptors_written = 0;
  }
  if (targets_dirty) {
    const DkImageView *colors[] = {&efb_color_view};
    dkCmdBufBindRenderTargets(cmd, colors, 1, &efb_depth_view);
    targets_dirty = 0;
  }
  if (viewport_dirty) dkCmdBufSetViewports(cmd, 0, &viewport_wanted, 1), viewport_dirty = 0;
  if (scissor_dirty) dkCmdBufSetScissors(cmd, 0, &scissor_wanted, 1), scissor_dirty = 0;
  drawn_since_transfer = 1;
}

// ---- the backend ----

static void window_prepare(void) {}
static void window_ready(struct GLFWwindow *window) { (void)window; }

static void load_pack(void) {
  const char *path = getenv("NX_WII_SHADER_PACK");
  if (!path) path = NX_WII_ROOT "/shaders.dkp";
  FILE *file = fopen(path, "rb");
  if (!file) {
    nx_wii_log("graphics: no shader pack at %s: every draw waits for one (texts go to glsl/)", path);
    return;
  }
  fseek(file, 0, SEEK_END);
  long size = ftell(file);
  fseek(file, 0, SEEK_SET);
  pack_data = size > 0 ? malloc((size_t)size) : 0;
  if (!pack_data || fread(pack_data, 1, (size_t)size, file) != (size_t)size) size = 0;
  fclose(file);
  const char *why = size > 0 ? deko_pack_open(&pack, pack_data, (size_t)size) : "unreadable";
  if (why) {
    nx_wii_log("graphics: shader pack %s refused: %s", path, why);
    free(pack_data);
    pack_data = 0;
    return;
  }
  nx_wii_log("graphics: shader pack %s: %u shaders, %ld bytes", path, pack.count, size);
}

static void read_settings(void) {
  const char *one_stage = getenv("NX_WII_DEKO_ONE_STAGE");
  one_stage_blocks = one_stage && one_stage[0] == '1';
  if (one_stage_blocks) nx_wii_log("graphics: constant blocks bound to the one stage that reads each (NX_WII_DEKO_ONE_STAGE=1)");
  const char *list = getenv("NX_WII_SHOTS");
  for (const char *at = list; at && *at && shot_count < (int)(sizeof shots / sizeof shots[0]);) {
    char *end;
    unsigned long long value = strtoull(at, &end, 10);
    if (end == at) break;
    shots[shot_count++] = value;
    at = *end ? end + 1 : end;
  }
  if (shot_count && !strcmp(nx_wii_out_dir, NX_WII_ROOT)) mkdir(NX_WII_ROOT "/frames", 0777);
  const char *front = getenv("NX_WII_FRONT");
  front_cw = front && !strcmp(front, "cw");
}

static void start(const GxAttribute *given, int given_count, size_t bytes) {
  TRACE("start");
  read_settings();
  DkDeviceMaker device_maker;
  const char *trace = getenv("NX_WII_DEKO_TRACE");
  if (trace) trace_presents = atoi(trace);
  // The 2D-engine upload stopped the rig at the first texture (s6a, frame 2): the copy engine stays
  // the default until the blit path is understood; NX_WII_DEKO_UPLOAD=blit tries it.
  const char *upload = getenv("NX_WII_DEKO_UPLOAD");
  upload_by_copy = !upload || strcmp(upload, "blit");
  const char *tiles = getenv("NX_WII_DEKO_TILES");
  tiles_matched = !tiles || strcmp(tiles, "0");
  if (!tiles_matched) nx_wii_log("deko: images keep deko3d's own tile heights (NX_WII_DEKO_TILES=0)");
  const char *draw_log = getenv("NX_WII_DEKO_DRAW_LOG");
  if (draw_log) draw_log_present = (unsigned)atoi(draw_log);
  dkDeviceMakerDefaults(&device_maker);
  device_maker.cbDebug = debug_message;
  device_maker.flags = DkDeviceFlags_DepthZeroToOne | DkDeviceFlags_OriginUpperLeft;
  device = dkDeviceCreate(&device_maker);

  DkQueueMaker queue_maker;
  dkQueueMakerDefaults(&queue_maker, device);
  kick_every = nx_wii_gpu_kick_word(getenv("NX_WII_GPU_KICK"));
  if (kick_every) nx_wii_log("deko: the GPU is handed the frame's commands every %u draws and after each picture copy (NX_WII_GPU_KICK)", kick_every);
  const char *zcull = getenv("NX_WII_ZCULL");
  queue_maker.flags = DkQueueFlags_Graphics | DkQueueFlags_MediumPrio |
                      (zcull && zcull[0] == '1' ? DkQueueFlags_EnableZcull : DkQueueFlags_DisableZcull);
  queue = dkQueueCreate(&queue_maker);

  DkCmdBufMaker cmd_maker;
  dkCmdBufMakerDefaults(&cmd_maker, device);
  cmd_maker.cbAddMem = add_command_memory;
  cmd = dkCmdBufCreate(&cmd_maker);

  const char *stage = getenv("NX_WII_STAGE_INDICES");
  stage_indices = stage && !strcmp(stage, "1");
  const char *batch = getenv("NX_WII_BATCH_STRIPS");
  batch_strips = batch && !strcmp(batch, "1");
  if (batch_strips && VERTEX_RING < (16u << 20)) VERTEX_RING = 16u << 20;
  uint64_t largest = (uint64_t)MAX_VERTICES * bytes;
  if (largest > VERTEX_RING) VERTEX_RING = (uint32_t)((largest + 0xffff) & ~(uint64_t)0xffff);
  if (batch_strips) index_bytes = (uint32_t)(((VERTEX_RING / bytes) * 8 + 0xffff) & ~(uint64_t)0xffff);
  for (int i = 0; i < SLOTS; i++) {
    slots[i].data = block_make(VERTEX_RING + CONSTANT_RING + index_bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    slots[i].upload = block_make(STAGING_RING, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached |
                                                    (upload_by_copy ? 0 : DkMemBlockFlags_Image));  // Copy: as s4b had it.
    slots[i].command = block_make(COMMAND_BYTES, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  }
  code_block = block_make(CODE_BYTES, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
  descriptor_block = block_make((IMAGE_DESCRIPTORS + SAMPLER_DESCRIPTORS) * DESCRIPTOR_BYTES,
                                DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  read_block = block_make(READ_BYTES, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached);
  read_heap = malloc(sizeof(DekoHeap));
  deko_heap_init(read_heap, READ_BYTES);

  // The picture, and the screen.
  efb_width = (uint32_t)(EFB_WIDTH * EFB_SCALE), efb_height = (uint32_t)(EFB_HEIGHT * EFB_SCALE);
  DkImageLayoutMaker maker;
  DkImageLayout color_layout, depth_layout, swap_layout;
  dkImageLayoutMakerDefaults(&maker, device);
  maker.flags = DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
  maker.format = DkImageFormat_RGBA8_Unorm;
  maker.dimensions[0] = efb_width, maker.dimensions[1] = efb_height, maker.dimensions[2] = 1;
  dkImageLayoutInitialize(&color_layout, &maker);
  maker.format = DkImageFormat_ZF32;
  dkImageLayoutInitialize(&depth_layout, &maker);
  uint32_t depth_align = dkImageLayoutGetAlignment(&depth_layout);
  uint64_t color_size = (dkImageLayoutGetSize(&color_layout) + depth_align - 1) & ~(uint64_t)(depth_align - 1);
  efb_block = block_make((uint32_t)(color_size + dkImageLayoutGetSize(&depth_layout)), DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
  dkImageInitialize(&efb_color, &color_layout, efb_block, 0);
  dkImageInitialize(&efb_depth, &depth_layout, efb_block, (uint32_t)color_size);
  dkImageViewDefaults(&efb_color_view, &efb_color);
  dkImageViewDefaults(&efb_depth_view, &efb_depth);

  dkImageLayoutMakerDefaults(&maker, device);
  maker.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_Usage2DEngine;
  maker.format = DkImageFormat_RGBA8_Unorm;
  maker.dimensions[0] = SCREEN_WIDTH, maker.dimensions[1] = SCREEN_HEIGHT, maker.dimensions[2] = 1;
  dkImageLayoutInitialize(&swap_layout, &maker);
  uint32_t swap_align = dkImageLayoutGetAlignment(&swap_layout);
  uint64_t swap_size = (dkImageLayoutGetSize(&swap_layout) + swap_align - 1) & ~(uint64_t)(swap_align - 1);
  swap_block = block_make((uint32_t)(swap_size * SWAP_IMAGES), DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
  const DkImage *swap_list[SWAP_IMAGES];
  for (int i = 0; i < SWAP_IMAGES; i++) {
    dkImageInitialize(&swap_images[i], &swap_layout, swap_block, (uint32_t)(swap_size * i));
    swap_list[i] = &swap_images[i];
  }
  DkSwapchainMaker swap_maker;
  dkSwapchainMakerDefaults(&swap_maker, device, nwindowGetDefault(), swap_list, SWAP_IMAGES);
  swapchain = dkSwapchainCreate(&swap_maker);
  dkSwapchainSetSwapInterval(swapchain, nx_wii_swap_interval());  // 1 (60 fps cap) outside dev builds (nx_dev.h).

  // Every vertex has the same layout (gx_draw.c's Vertex); locations no attribute names stay fixed.
  vertex_bytes = bytes;
  for (int i = 0; i < MOST_LOCATIONS; i++) {
    attributes[i] = (DkVtxAttribState){.bufferId = 0, .isFixed = 1, .offset = 0, .size = DkVtxAttribSize_1x32, .type = DkVtxAttribType_Float};
  }
  for (int i = 0; i < given_count; i++) {
    static const DkVtxAttribSize floats[] = {DkVtxAttribSize_1x32, DkVtxAttribSize_2x32, DkVtxAttribSize_3x32, DkVtxAttribSize_4x32};
    static const DkVtxAttribSize bytes8[] = {DkVtxAttribSize_1x8, DkVtxAttribSize_2x8, DkVtxAttribSize_3x8, DkVtxAttribSize_4x8};
    int location = given[i].location, components = given[i].components;
    if (location < 0 || location >= MOST_LOCATIONS || components < 1 || components > 4) continue;
    int is_byte = given[i].kind == GX_ATTRIBUTE_BYTE;
    attributes[location] = (DkVtxAttribState){.bufferId = 0, .isFixed = 0, .offset = (uint32_t)given[i].offset,
                                              .size = is_byte ? bytes8[components - 1] : floats[components - 1],
                                              .type = is_byte ? DkVtxAttribType_Uint : DkVtxAttribType_Float};
    if (location + 1 > attribute_count) attribute_count = location + 1;
  }
  load_pack();
  prof_start();
  started = 1;
  frame_begin();
  viewport_wanted = (DkViewport){0, 0, (float)efb_width, (float)efb_height, 0, 1};
  scissor_wanted = (DkScissor){0, 0, efb_width, efb_height};
  nx_wii_log("graphics: deko3d, picture %ux%u (scale %d/%d: the shader pack must be built at this scale, NX_WII_SCALE), "
             "%d vertex attributes, %zu bytes a vertex, vertex ring %u bytes", efb_width, efb_height, gx_scale_numerator,
             gx_scale_denominator, given_count, bytes, VERTEX_RING);
}

static GxStage stage_compile(int kind, const char *text) {
  TRACE("stage_compile");
  uint64_t key = nx_glsl_key(kind, text);
  for (unsigned i = 0; i < stage_count; i++) {
    if (stages[i].key == key) return i + 1;
  }
  if (stage_count == MOST_STAGES) return 0;
  Stage *stage = &stages[stage_count++];
  stage->key = key;
  uint32_t size = 0;
  const uint8_t *dksh = pack_data ? deko_pack_find(&pack, key, &size) : 0;
  uint32_t at = (code_used + DK_SHADER_CODE_ALIGNMENT - 1) & ~(uint32_t)(DK_SHADER_CODE_ALIGNMENT - 1);
  if (dksh && at + size <= CODE_BYTES - DK_SHADER_CODE_UNUSABLE_SIZE) {
    memcpy((uint8_t *)dkMemBlockGetCpuAddr(code_block) + at, dksh, size);
    DkShaderMaker maker;
    dkShaderMakerDefaults(&maker, code_block, at);
    dkShaderInitialize(&stage->shader, &maker);
    stage->ok = dkShaderIsValid(&stage->shader);
    if (stage->ok) code_used = at + size, shaders_loaded = 1;
  } else if (dksh) {
    nx_wii_log("graphics: shader code memory full (%u bytes): %016llx not loaded", code_used, (unsigned long long)key);
  }
  if (!stage->ok) {
    counts.missing_stages++;
    nx_wii_dump_glsl(kind, key, text);
    nx_wii_log("graphics: no shader %016llx (%s) in the pack: its draws are skipped", (unsigned long long)key,
               kind == GX_STAGE_VERTEX ? "vertex" : "fragment");
  }
  return stage_count;
}

static GxShader shader_link(GxStage vertex, GxStage fragment) {
  TRACE("shader_link");
  for (unsigned i = 0; i < program_count; i++) {
    if (programs[i].vertex == vertex && programs[i].fragment == fragment) return i + 1;
  }
  if (program_count == MOST_PROGRAMS) return 0;
  programs[program_count] = (Program){vertex, fragment};
  return ++program_count;
}

static int stage_ok(GxStage stage) { return stage && stage <= stage_count && stages[stage - 1].ok; }

static void shader_use(GxShader shader) { program_wanted = shader; }

static void constants_send(int index, const void *data, size_t bytes) {
  TRACE("constants_send");
  if (index < 0 || index >= GX_CONSTANT_BLOCKS || bytes > GX_CONSTANT_BYTES) return;
  if (blocks[index].bytes == bytes && !memcmp(blocks[index].data, data, bytes)) return;
  memcpy(blocks[index].data, data, bytes);
  blocks[index].bytes = bytes;
  blocks[index].dirty = 1;
}

static void render_state(const GxRenderState *state) {
  TRACE("render_state");
  if (!memcmp(&state_wanted, state, sizeof *state)) return;
  state_wanted = *state;
  state_dirty = 1;
}

static void viewport(const GxViewport *v) {
  TRACE("viewport");
  DkViewport wanted;
  deko_viewport(v, gx_scale_numerator, gx_scale_denominator, &wanted);
  if (memcmp(&wanted, &viewport_wanted, sizeof wanted)) viewport_wanted = wanted, viewport_dirty = 1;
}

static void scissor(const GxRectangle *area) {
  TRACE("scissor");
  DkScissor wanted;
  deko_scaled_rect(area, gx_scale_numerator, gx_scale_denominator, efb_width, efb_height, &wanted);
  if (memcmp(&wanted, &scissor_wanted, sizeof wanted)) scissor_wanted = wanted, scissor_dirty = 1;
}

static GxTexture *texture_create(void) {
  TRACE("texture_create");
  GxTexture *texture = calloc(1, sizeof *texture);
  texture->image.chunk = -1;
  texture->channels = (GxChannels){GX_CHANNEL_RED, GX_CHANNEL_GREEN, GX_CHANNEL_BLUE, GX_CHANNEL_ALPHA};
  return texture;
}

// The copy engine from a buffer (default). NX_WII_DEKO_UPLOAD=blit instead blits from a pitch-linear
// picture with the 2D engine, as the EFB copies do (it hung the rig at its first use). 64x8 pictures (a
// game's dialog window sides) came out grey and one 16-pixel block off until image_alloc picked tile
// heights the texture unit agrees with (deko_tile_height).
static void texture_upload(GxTexture *texture, uint32_t width, uint32_t height, uint32_t levels, const uint8_t *rgba) {
  uint64_t census_start = nx_census_start();
  TRACE("texture_upload");
  if (!started || !width || !height || !levels || levels > 16) return;
  DekoLevel layout[16];
  uint32_t total = upload_by_copy ? 0 : deko_upload_layout(width, height, levels, UPLOAD_PITCH_ALIGN, UPLOAD_LEVEL_ALIGN, layout);
  size_t tight = 0;
  for (uint32_t level = 0; level < levels; level++) {
    uint32_t w = width >> level ? width >> level : 1, h = height >> level ? height >> level : 1;
    tight += (size_t)w * h * 4;
  }
  if (upload_by_copy) total = (uint32_t)tight;
  if (tight > STAGING_RING || total > STAGING_RING) {
    no_memory_for(NO_MEMORY_UPLOAD, width, height);
    return;
  }
  uint32_t at = deko_ring_take(&slot->staging, total, UPLOAD_LEVEL_ALIGN);
  if (at == UINT32_MAX) {
    flush_wait();
    at = deko_ring_take(&slot->staging, total, UPLOAD_LEVEL_ALIGN);
  }
  texture_drop_image(texture);
  texture->depth = 0;
  texture->channels = (GxChannels){GX_CHANNEL_RED, GX_CHANNEL_GREEN, GX_CHANNEL_BLUE, GX_CHANNEL_ALPHA};
  if (!image_alloc(&texture->image, width, height, levels, DkImageFormat_RGBA8_Unorm, DkImageFlags_Usage2DEngine)) {
    texture->image.chunk = -1;
    if (texture->descriptor) retire(-1, 0, 0, texture->descriptor), texture->descriptor = 0;
    return;
  }
  texture->width = width, texture->height = height, texture->levels = levels;
  uint8_t *cpu = (uint8_t *)dkMemBlockGetCpuAddr(slot->upload) + at;
  transfer_begin(0, &texture->image.image);
  if (upload_by_copy) {
    memcpy(cpu, rgba, tight);
    DkGpuAddr from_gpu = dkMemBlockGetGpuAddr(slot->upload) + at;
    for (uint32_t level = 0; level < levels; level++) {
      uint32_t w = width >> level ? width >> level : 1, h = height >> level ? height >> level : 1;
      DkImageView view;
      dkImageViewDefaults(&view, &texture->image.image);
      view.mipLevelOffset = (uint8_t)level, view.mipLevelCount = 1;
      DkCopyBuf from = {from_gpu, w * 4, w * 4 * h};  // As s4b and the SWHD fork (surfaces.cpp) pass it.
      DkImageRect rect = {0, 0, 0, w, h, 1};
      dkCmdBufCopyBufferToImage(cmd, &from, &view, &rect, 0);
      from_gpu += (size_t)w * h * 4;
    }
  } else {
    for (uint32_t level = 0; level < levels; level++) {
      const DekoLevel *l = &layout[level];
      deko_rows_copy(cpu + l->offset, rgba, l->width, l->height, l->pitch);
      rgba += (size_t)l->width * l->height * 4;
      DkImageLayoutMaker maker;
      dkImageLayoutMakerDefaults(&maker, device);
      maker.flags = DkImageFlags_PitchLinear | DkImageFlags_Usage2DEngine;
      maker.format = DkImageFormat_RGBA8_Unorm;
      maker.dimensions[0] = l->width, maker.dimensions[1] = l->height, maker.dimensions[2] = 1;
      maker.pitchStride = l->pitch;
      DkImageLayout source_layout;
      dkImageLayoutInitialize(&source_layout, &maker);
      if ((at + l->offset) % dkImageLayoutGetAlignment(&source_layout)) {
        nx_wii_log("graphics: upload picture misaligned (%u)", dkImageLayoutGetAlignment(&source_layout));
        continue;
      }
      DkImage source;
      dkImageInitialize(&source, &source_layout, slot->upload, at + l->offset);
      DkImageView from, to;
      dkImageViewDefaults(&from, &source);
      dkImageViewDefaults(&to, &texture->image.image);
      to.mipLevelOffset = (uint8_t)level, to.mipLevelCount = 1;
      DkImageRect rect = {0, 0, 0, l->width, l->height, 1};
      dkCmdBufBlitImage(cmd, &from, &rect, &to, &rect, DkBlitFlag_FilterNearest, 0);
    }
  }
  transfer_end(&texture->image.image);
  describe(texture);
  counts.uploads++, counts.upload_bytes += total;
  nx_census_add(NX_CENSUS_UPLOAD, census_start, total);
}

static int sampler_for(const GxSampling *sampling) {
  GxSampling keyed = *sampling;
  keyed.anisotropy = (uint8_t)(sampling->anisotropy | GX_SAMPLING_IN_USE);  // No key is 0, a free slot.
  uint64_t key;
  memcpy(&key, &keyed, sizeof key);
  enum { TABLE = SAMPLER_DESCRIPTORS * 2 };
  uint32_t at = (uint32_t)((key * 0x9e3779b97f4a7c15ull) >> 40) & (TABLE - 1);
  while (samplers[at].key && samplers[at].key != key) at = (at + 1) & (TABLE - 1);
  if (samplers[at].key) return samplers[at].id;
  if (sampler_count == SAMPLER_DESCRIPTORS) return 0;  // Slot 0: the first ever made.
  DkSampler sampler;
  deko_sampler(sampling, &sampler);
  DkSamplerDescriptor descriptor;
  dkSamplerDescriptorInitialize(&descriptor, &sampler);
  int id = sampler_count++;
  flush_strips();
  dkCmdBufPushData(cmd, sampler_descriptors() + (DkGpuAddr)id * DESCRIPTOR_BYTES, &descriptor, sizeof descriptor);
  descriptors_written = 1;
  samplers[at].key = key, samplers[at].id = id;
  return id;
}

static void texture_bind(int map, GxTexture *texture, const GxSampling *sampling) {
  TRACE("texture_bind");
  if (map < 0 || map >= MAX_TEXTURE_MAPS || !started) return;
  map_texture[map] = texture;
  map_sampler[map] = sampler_for(sampling);
  memcpy(&map_sampling[map], sampling, sizeof map_sampling[map]);
  maps_dirty = 1;
}

static void vertices_send(const void *vertices, int count) {
  TRACE("vertices_send");
  if (!started || count <= 0) return;
  uint32_t bytes = (uint32_t)((size_t)count * vertex_bytes), stride = (uint32_t)vertex_bytes;
  if (bytes > VERTEX_RING) {  // More than MAX_VERTICES: gx_draw.c never sends that many.
    no_memory_for(NO_MEMORY_VERTEX, (uint32_t)count, 0);
    return;
  }
  uint32_t at = (slot->vertices.used + stride - 1) / stride * stride;
  if (at + bytes > VERTEX_RING) {
    flush_wait();
    at = 0;
  }
  slot->vertices.used = at + bytes;
  memcpy((uint8_t *)dkMemBlockGetCpuAddr(slot->data) + at, vertices, bytes);
  first_vertex = at / stride;
  vertices_ready = 1;
}

static void bind_state(void) {
  const GxRenderState *s = &state_wanted;
  DkRasterizerState rasterizer;
  dkRasterizerStateDefaults(&rasterizer);
  rasterizer.cullMode = deko_cull(s->cull);
  // As gx_vulkan_pipeline.c, whose flipped viewport keeps OpenGL's facing: both put clip space's top at row 0.
  rasterizer.frontFace = front_cw ? DkFrontFace_CW : DkFrontFace_CCW;
  dkCmdBufBindRasterizerState(cmd, &rasterizer);
  DkColorState color;
  dkColorStateDefaults(&color);
  dkColorStateSetBlendEnable(&color, 0, s->blend_on);
  dkCmdBufBindColorState(cmd, &color);
  DkColorWriteState write;
  dkColorWriteStateDefaults(&write);
  dkColorWriteStateSetMask(&write, 0, (s->color_write ? DkColorMask_RGB : 0) | (s->alpha_write ? DkColorMask_A : 0));
  dkCmdBufBindColorWriteState(cmd, &write);
  DkBlendState blend;
  dkBlendStateDefaults(&blend);
  dkBlendStateSetOps(&blend, s->blend_subtract ? DkBlendOp_RevSub : DkBlendOp_Add, s->blend_subtract_alpha ? DkBlendOp_RevSub : DkBlendOp_Add);
  dkBlendStateSetFactors(&blend, deko_blend_factor(s->blend_source), deko_blend_factor(s->blend_target), deko_blend_factor(s->blend_source_alpha),
                         deko_blend_factor(s->blend_target_alpha));
  dkCmdBufBindBlendState(cmd, 0, &blend);
  DkDepthStencilState depth;
  dkDepthStencilStateDefaults(&depth);
  depth.depthTestEnable = s->depth_test_on;
  depth.depthWriteEnable = s->depth_write;
  depth.depthCompareOp = deko_compare(s->depth_test);
  dkCmdBufBindDepthStencilState(cmd, &depth);
}

// Returns 0 when the ring filled and was started again: everything is to be bound once more.
static int bind_constants(void) {
  for (int i = 0; i < GX_CONSTANT_BLOCKS; i++) {
    if (!blocks[i].dirty) continue;
    uint32_t bytes = (uint32_t)((blocks[i].bytes + DK_UNIFORM_BUF_ALIGNMENT - 1) & ~(size_t)(DK_UNIFORM_BUF_ALIGNMENT - 1));
    uint32_t at = deko_ring_take(&slot->constants, bytes, DK_UNIFORM_BUF_ALIGNMENT);
    if (at == UINT32_MAX) {
      flush_wait();
      return 0;
    }
    uint32_t offset = VERTEX_RING + at;
    DkGpuAddr gpu = dkMemBlockGetGpuAddr(slot->data) + offset;
    memcpy((uint8_t *)dkMemBlockGetCpuAddr(slot->data) + offset, blocks[i].data, blocks[i].bytes);
    // The ubershader's key is read by both of its stages, whatever NX_WII_DEKO_ONE_STAGE says.
    unsigned stages = i == CONSTANTS_UBER ? DEKO_STAGE_VERTEX | DEKO_STAGE_FRAGMENT : deko_block_stages(i, CONSTANTS_PIXEL, one_stage_blocks);
    if (stages & DEKO_STAGE_VERTEX) dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, (uint32_t)i, gpu, bytes);
    if (stages & DEKO_STAGE_FRAGMENT) dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, (uint32_t)i, gpu, bytes);
    blocks[i].dirty = 0;
  }
  return 1;
}

static void draw(int primitive, int count) {
  TRACE("draw");
  if (!started || !vertices_ready) return;
  vertices_ready = 0;
  counts.draws++;
  Program *program = program_wanted && program_wanted <= program_count ? &programs[program_wanted - 1] : 0;
  Stage *vertex = program && program->vertex ? &stages[program->vertex - 1] : 0;
  Stage *fragment = program && program->fragment ? &stages[program->fragment - 1] : 0;
  DkPrimitive kind = deko_primitive(primitive);
  if (!vertex || !fragment || !vertex->ok || !fragment->ok || kind == DkPrimitive_Points) {
    counts.skipped++;
    return;
  }
  int strip = batch_strips && kind == DkPrimitive_TriangleStrip && count >= 3;
  if (strip_count) {
    int change = !strip || state_dirty || maps_dirty || viewport_dirty || scissor_dirty || targets_dirty ||
                 program_bound != program_wanted || transfer_pending || descriptors_written || shaders_loaded;
    for (int i = 0; i < GX_CONSTANT_BLOCKS; i++) change |= blocks[i].dirty;
    if (change) flush_strips();
  }
  if (!bind_constants()) {
    // The rings started again after the GPU went idle; this draw's vertices are still where they were.
    slot->vertices.used = (first_vertex + (uint32_t)count) * (uint32_t)vertex_bytes;
    bind_constants();  // An empty ring holds every block.
  }
  before_3d();
  if (state_dirty) bind_state(), state_dirty = 0;
  if (program_bound != program_wanted) {
    const DkShader *both[] = {&vertex->shader, &fragment->shader};
    dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, both, 2);
    program_bound = program_wanted;
  }
  if (maps_dirty) {
    for (int map = 0; map < MAX_TEXTURE_MAPS; map++) {
      GxTexture *texture = map_texture[map];
      if (!texture || !texture->descriptor) continue;
      DkResHandle handle = dkMakeTextureHandle((uint32_t)texture->descriptor, (uint32_t)map_sampler[map]);
      if (handle != map_bound[map]) dkCmdBufBindTexture(cmd, DkStage_Fragment, (uint32_t)map, handle), map_bound[map] = handle;
    }
    maps_dirty = 0;
  }
  if (draw_log_present && counts.presents == draw_log_present) {
    const float *v = (const float *)((const uint8_t *)dkMemBlockGetCpuAddr(slot->data) + (size_t)first_vertex * vertex_bytes);
    char line[600];
    int n = snprintf(line, sizeof line, "drawlog %u: kind %d count %d program %d", counts.draws, (int)kind, count, program_wanted);
    for (int map = 0; map < MAX_TEXTURE_MAPS && n < 400; map++) {
      GxTexture *t = map_texture[map];
      if (!t) continue;
      n += snprintf(line + n, sizeof line - (size_t)n, " | map%d %ux%u l%u d%d s%016llx", map, t->width, t->height, t->levels,
                    t->descriptor, (unsigned long long)map_sampling[map]);
    }
    for (int i = 0; i < count && i < 4 && n < 560; i++) {
      const float *f = (const float *)((const uint8_t *)v + (size_t)i * vertex_bytes);
      const Vertex *w = (const Vertex *)f;
      n += snprintf(line + n, sizeof line - (size_t)n, " | v%d %.1f %.1f %.1f uv %.4f %.4f m%u,%u", i, w->position[0], w->position[1],
                    w->position[2], w->uv[0][0], w->uv[0][1], w->matrix[0], w->matrix[1]);
    }
    nx_wii_log("%s", line);
  }
  if (strip) append_strip(first_vertex, (uint32_t)count);
  else dkCmdBufDraw(cmd, kind, (uint32_t)count, 1, first_vertex, 0);
  if (kick_every && ++draws_since_kick >= kick_every) kick();
}

static void clear(const GxClear *c) {
  flush_strips();
  TRACE("clear");
  if (!started) return;
  DkScissor area;
  if (!deko_scaled_rect(&c->area, gx_scale_numerator, gx_scale_denominator, efb_width, efb_height, &area)) return;
  before_3d();
  dkCmdBufSetScissors(cmd, 0, &area, 1);
  uint32_t mask = (c->color_write ? DkColorMask_RGB : 0) | (c->alpha_write ? DkColorMask_A : 0);
  if (mask) dkCmdBufClearColorFloat(cmd, 0, mask, c->color[0], c->color[1], c->color[2], c->color[3]);
  if (c->depth_write) dkCmdBufClearDepthStencil(cmd, true, (float)c->depth, 0, 0);
  scissor_dirty = 1;  // The game's own again for the next draw.
}

static void poke(int depth, int x, int y, int width, uint32_t rgba, float depth_value) {
  flush_strips();
  TRACE("poke");
  GxClear c;
  memset(&c, 0, sizeof c);
  c.area = (GxRectangle){x, y, width, 1};
  if (depth) {
    c.depth_write = 1, c.depth = depth_value;
  } else {
    c.color_write = c.alpha_write = 1;
    for (int i = 0; i < 4; i++) c.color[i] = (float)((rgba >> (i * 8)) & 255) / 255.0f;
  }
  clear(&c);
}

// Fills (hud.h's overlays: the throw meter and its hint): one scissored clear of the picture each, in the game's pixels,
// after the frame and before present's blit, so they reach the screen and the frame shots. As poke's clears, but the
// state is set once for the lot (boomblox-nxmeter-1231).
static void fill(const GxFill *fills, int count) {
  TRACE("fill");
  if (!started || count <= 0) return;
  enum { FILLS_MOST = 2048 };  // the settings screen's text takes ~1050 (boomblox-meterzones-0102)
  static DkScissor areas[FILLS_MOST];
  static float colors[FILLS_MOST][4];
  int n = deko_fill_rects(fills, count, gx_scale_numerator, gx_scale_denominator, efb_width, efb_height, areas, colors, FILLS_MOST);
  if (!n) return;
  before_3d();
  for (int i = 0; i < n; i++) {
    dkCmdBufSetScissors(cmd, 0, &areas[i], 1);
    dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, colors[i][0], colors[i][1], colors[i][2], colors[i][3]);
  }
  scissor_dirty = 1;  // the game's own again for the next draw
}

// Makes `to` an image of this kind and size, keeping the one it has when it fits: the full barrier
// before a blit lets every draw sent earlier finish reading it first.
static int copy_target(GxTexture *to, int width, int height, int depth, GxChannels channels) {
  if (to->image.chunk < 0 || to->depth != depth || to->width != (uint32_t)width || to->height != (uint32_t)height || to->levels != 1) {
    texture_drop_image(to);
    if (!image_alloc(&to->image, (uint32_t)width, (uint32_t)height, 1, depth ? DkImageFormat_ZF32 : DkImageFormat_RGBA8_Unorm,
                     DkImageFlags_Usage2DEngine)) {
      to->image.chunk = -1;
      if (to->descriptor) retire(-1, 0, 0, to->descriptor), to->descriptor = 0;
      return 0;
    }
    to->width = (uint32_t)width, to->height = (uint32_t)height, to->levels = 1, to->depth = depth;
    to->channels = channels;
    describe(to);
  } else if (!depth && memcmp(&to->channels, &channels, sizeof channels)) {
    to->channels = channels;
    describe(to);
  }
  return to->descriptor != 0;
}

static void blit_from_picture(GxTexture *to, const GxRectangle *from, int width, int height, int depth, int smooth) {
  DkScissor area;
  if (!deko_scaled_rect(from, gx_scale_numerator, gx_scale_denominator, efb_width, efb_height, &area)) return;
  transfer_begin(depth ? &efb_depth : &efb_color, &to->image.image);
  DkImageView source, target;
  dkImageViewDefaults(&source, depth ? &efb_depth : &efb_color);
  dkImageViewDefaults(&target, &to->image.image);
  DkImageRect source_rect = {area.x, area.y, 0, area.width, area.height, 1}, target_rect = {0, 0, 0, (uint32_t)width, (uint32_t)height, 1};
  dkCmdBufBlitImage(cmd, &source, &source_rect, &target, &target_rect, smooth && !depth ? DkBlitFlag_FilterLinear : DkBlitFlag_FilterNearest, 0);
  transfer_end(&to->image.image);
  counts.copies++;
  if (kick_every) kick();
}

static void copy_color(GxTexture *to, const GxRectangle *from, int width, int height, GxChannels channels, int smooth) {
  TRACE("copy_color");
  if (!started || width <= 0 || height <= 0 || !copy_target(to, width, height, 0, channels)) return;
  blit_from_picture(to, from, width, height, 0, smooth);
}

static void copy_depth(GxTexture *to, const GxRectangle *from, int width, int height) {
  TRACE("copy_depth");
  GxChannels channels = {GX_CHANNEL_RED, GX_CHANNEL_RED, GX_CHANNEL_RED, GX_CHANNEL_ONE};
  if (!started || width <= 0 || height <= 0 || !copy_target(to, width, height, 1, channels)) return;
  blit_from_picture(to, from, width, height, 1, 0);
}

// ---- reading back ----

static int read_wait(int i) {
  if (!reads[i].pending) return 1;
  int signalled = dkFenceWait(&reads[i].fence, 0) == DkResult_Success;
  if (deko_read_must_wait(&read_counts, 1, signalled)) {
    uint64_t waited = nx_census_start();
    int zone = gx_zone_enter(ZONE_GX_FENCE);
    DkResult done = fence_wait(&reads[i].fence, "read back");
    gx_zone_leave(zone);
    nx_census_add(NX_CENSUS_READ_WAIT, waited, 0);
    if (done != DkResult_Success) return 0;
  }
  reads[i].pending = 0;
  armDCacheFlush((uint8_t *)dkMemBlockGetCpuAddr(read_block) + reads[i].at, reads[i].bytes);  // Clean + invalidate: the GPU's bytes.
  return 1;
}

static unsigned read_age(int i, void *user) {
  (void)user;
  return reads[i].bytes ? reads[i].ticket : 0;
}

static void read_evict(int i, void *user) {
  (void)user;
  read_wait(i);  // The GPU may still be writing it.
  deko_heap_free(read_heap, reads[i].at, reads[i].bytes);
  reads[i].bytes = 0, reads[i].ticket = 0;
  counts.reads_evicted++;
}

// Starts copying `rect` of `image` into read-back memory; a ticket, or 0.
static unsigned read_start(DkImage *image, const DkImageRect *rect, int pick, int area_width, int area_height) {
  int i = (int)(next_ticket % READ_SLOTS);
  read_wait(i);
  if (reads[i].bytes) deko_heap_free(read_heap, reads[i].at, reads[i].bytes);
  reads[i].bytes = 0, reads[i].ticket = 0;
  uint32_t bytes = rect->width * rect->height * 4;
  // Picture-sized reads at a raised scale fill the heap in a few slots: older reads, which the
  // game has had (or will never ask for again), make room rather than this one failing.
  uint32_t at = deko_heap_take_evicting(read_heap, bytes, 256, READ_SLOTS, i, read_age, read_evict, 0);
  if (at == UINT32_MAX) {
    no_memory_for(NO_MEMORY_READ, rect->width, rect->height);
    return 0;
  }
  reads[i].at = at, reads[i].bytes = bytes;
  reads[i].width = (int)rect->width, reads[i].height = (int)rect->height;
  reads[i].pick = pick, reads[i].area_width = area_width, reads[i].area_height = area_height;
  transfer_begin(image, 0);
  DkImageView view;
  dkImageViewDefaults(&view, image);
  DkCopyBuf to = {dkMemBlockGetGpuAddr(read_block) + at, rect->width * 4, rect->width * 4 * rect->height};
  dkCmdBufCopyImageToBuffer(cmd, &view, rect, &to, 0);
  dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_L2Cache);
  transfer_end(0);
  submit();
  dkQueueSignalFence(queue, &reads[i].fence, true);
  dkQueueFlush(queue);
  bind_basics();  // A new command list starts from nothing.
  reads[i].pending = 1;
  reads[i].ticket = next_ticket++;
  counts.reads++;
  return reads[i].ticket;
}

static unsigned read_texture(GxTexture *t, int width, int height, int smooth) {
  TRACE("read_texture");
  (void)width, (void)height, (void)smooth;  // Read whole: gx_copy.c picks each texel's pixels.
  if (!started || t->image.chunk < 0 || !t->width || !t->height) return 0;
  DkImageRect rect = {0, 0, 0, t->width, t->height, 1};
  return read_start(&t->image.image, &rect, 0, 0, 0);
}

static unsigned read_picture(int depth, const GxRectangle *area) {
  TRACE("read_picture");
  if (!started || area->width <= 0 || area->height <= 0 || area->x < 0 || area->y < 0 || area->x + area->width > EFB_WIDTH ||
      area->y + area->height > EFB_HEIGHT) {
    return 0;
  }
  DkScissor scaled;
  if (!deko_scaled_rect(area, gx_scale_numerator, gx_scale_denominator, efb_width, efb_height, &scaled)) return 0;
  DkImageRect rect = {scaled.x, scaled.y, 0, scaled.width, scaled.height, 1};
  return read_start(depth ? &efb_depth : &efb_color, &rect, 1, area->width, area->height);
}

static int read_ready(unsigned ticket) {
  TRACE("read_ready");
  int i = (int)(ticket % READ_SLOTS);
  if (reads[i].ticket != ticket) return 0;
  return !reads[i].pending || dkFenceWait(&reads[i].fence, 0) == DkResult_Success;
}

static const void *read_finish(unsigned ticket, int *width, int *height) {
  TRACE("read_finish");
  int i = (int)(ticket % READ_SLOTS);
  if (reads[i].ticket != ticket || !read_wait(i)) return 0;
  const uint8_t *data = (const uint8_t *)dkMemBlockGetCpuAddr(read_block) + reads[i].at;
  if (!reads[i].pick) {
    *width = reads[i].width, *height = reads[i].height;
    return data;
  }
  size_t need = (size_t)reads[i].area_width * reads[i].area_height * 4;
  if (need > reads[i].picked_size) reads[i].picked = realloc(reads[i].picked, reads[i].picked_size = need);
  deko_pick_pixels(data, reads[i].width, reads[i].height, reads[i].area_width, reads[i].area_height, reads[i].picked);
  *width = reads[i].area_width, *height = reads[i].area_height;
  return reads[i].picked;
}

// ---- presenting ----

static void shot_if_wanted(const GxRectangle *from) {
  for (int i = 0; i < shot_count; i++) {
    if (shots[i] != counts.presents) continue;
    char path[320];
    // The run folder is flat (the agent fetches no subfolders); the rig keeps frames/.
    if (strcmp(nx_wii_out_dir, NX_WII_ROOT)) snprintf(path, sizeof path, "%s/frame_%llu.ppm", nx_wii_out_dir, (unsigned long long)counts.presents);
    else snprintf(path, sizeof path, NX_WII_ROOT "/frames/frame_%llu.ppm", (unsigned long long)counts.presents);
    gx_shot(path);
  }
  if (atomic_load(&shot_asked) > 0) {
    atomic_fetch_sub(&shot_asked, 1);
    int number = atomic_fetch_add(&shots_taken_by_chord, 1) + 1;
    char path[320];
    if (strcmp(nx_wii_out_dir, NX_WII_ROOT))
      snprintf(path, sizeof path, "%s/shot_%02d_%llu.ppm", nx_wii_out_dir, number, (unsigned long long)counts.presents);
    else {
      mkdir(NX_WII_ROOT "/frames", 0777);
      snprintf(path, sizeof path, NX_WII_ROOT "/frames/shot_%02d_%llu.ppm", number, (unsigned long long)counts.presents);
    }
    nx_wii_log("shot %d (chord) at present %llu: %s", number, (unsigned long long)counts.presents, path);
    gx_shot(path);
  }
  if (!gx_shot_wanted()) return;
  unsigned ticket = read_picture(0, from);
  int width = 0, height = 0;
  const uint8_t *rgba = ticket ? read_finish(ticket, &width, &height) : 0;
  if (rgba) gx_shot_write(rgba, width, height);
}

// The 5 s statistics: into the log buffer only (nx_wii_log_soon), as this is the graphics thread at a present.
static void log_now(void) {
  uint64_t now = armGetSystemTick();
  if (counts.presents != 1 && now - counts.last_tick < armNsToTicks(5000000000ull)) return;
  counts.last_tick = now;
  if (batch_strips) nx_wii_log_soon("strips: %llu batches, %llu draws saved", (unsigned long long)strip_batches,
                                    (unsigned long long)strips_joined);
  nx_wii_log_soon("present %llu: %llu draws (%llu skipped), %u stages (%llu missing), %u programs, %llu uploads (%llu MiB), "
             "%llu copies, %llu reads (%llu waits, %llu back already, %llu let go for room), %llu flushes, %d image chunks, %d retired, %llu out of memory "
             "(image %llu+%llu, descriptors %llu, upload %llu, vertices %llu, read-back %llu)",
             (unsigned long long)counts.presents, (unsigned long long)counts.draws, (unsigned long long)counts.skipped, stage_count,
             (unsigned long long)counts.missing_stages, program_count, (unsigned long long)counts.uploads,
             (unsigned long long)(counts.upload_bytes >> 20), (unsigned long long)counts.copies, (unsigned long long)counts.reads,
             (unsigned long long)read_counts.waits, (unsigned long long)read_counts.back_already, (unsigned long long)counts.reads_evicted, (unsigned long long)counts.flushes,
             chunk_count, retired_count, (unsigned long long)counts.no_memory, (unsigned long long)no_memory_kind[0],
             (unsigned long long)no_memory_kind[1], (unsigned long long)no_memory_kind[2], (unsigned long long)no_memory_kind[3],
             (unsigned long long)no_memory_kind[4], (unsigned long long)no_memory_kind[5]);
  // gx_shader.c: NX_WII_SHADER_FALLBACK=1 and NX_WII_UBERSHADER=1.
  extern unsigned gx_shader_fallbacks, gx_shader_fallbacks_none, gx_shader_vertex_fallbacks, gx_shader_vertex_fallbacks_none, gx_shader_uber_keys;
  if (gx_shader_fallbacks || gx_shader_fallbacks_none || gx_shader_vertex_fallbacks || gx_shader_vertex_fallbacks_none || gx_shader_uber_keys) {
    nx_wii_log_soon("shaders: %u fragment keys drawn with a fallback, %u left out (no stand-in), %u vertex keys with one, %u left out, "
               "%u keys drawn with the ubershader",
               gx_shader_fallbacks, gx_shader_fallbacks_none, gx_shader_vertex_fallbacks, gx_shader_vertex_fallbacks_none, gx_shader_uber_keys);
  }
}

// NX_WII_SHOW_FPS=1 (boomblox-switch-1231): the frames presented each half second, top-left, cleared onto the
// screen image after the picture's blit (nxfps.h: rectangles, one scissored clear each; no shader). Not in shots.
static int fps_meter_on = -1;
static NxFpsMeter fps_meter;
static void fps_meter_draw(int image) {
  if (fps_meter_on < 0) {
    const char *word = getenv("NX_WII_SHOW_FPS");
    fps_meter_on = word && !strcmp(word, "1");
    nxfps_reset(&fps_meter);
    if (fps_meter_on) nx_wii_log("deko: frame-rate meter on (NX_WII_SHOW_FPS=1): frames presented a second, top-left");
  }
  if (!fps_meter_on) return;
  nxfps_frame(&fps_meter, armTicksToNs(armGetSystemTick()), 500000000ull);
  char text[8];
  nxfps_text(fps_meter.shown, text);
  NxFpsRect rects[1 + 7 * 7];
  int count = nxfps_rects(text, 16, 16, 4, rects, (int)(sizeof rects / sizeof *rects));
  float rgb[3];
  nxfps_colour(fps_meter.shown, rgb);
  dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);  // the blit's writes land before the clears
  DkImageView view;
  dkImageViewDefaults(&view, &swap_images[image]);
  const DkImageView *colors[] = {&view};
  dkCmdBufBindRenderTargets(cmd, colors, 1, NULL);
  for (int i = 0; i < count; i++) {
    DkScissor area = {(uint32_t)rects[i].x, (uint32_t)rects[i].y, (uint32_t)rects[i].w, (uint32_t)rects[i].h};
    dkCmdBufSetScissors(cmd, 0, &area, 1);
    if (i == 0) dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, 0, 0, 0, 1);
    else dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, rgb[0], rgb[1], rgb[2], 1);
  }
  targets_dirty = scissor_dirty = 1;  // the game's own target and scissor again for the next draw
  drawn_since_transfer = 1;
}

static void present(const GxRectangle *from) {
  TRACE("present");
  if (!started) return;
  flush_strips();
  counts.presents++;
  shot_if_wanted(from);
  uint64_t acquired = nx_census_start();
  int zone = gx_zone_enter(ZONE_GX_ACQUIRE);
  int image = dkQueueAcquireImage(queue, swapchain);
  gx_zone_leave(zone);
  nx_census_add(NX_CENSUS_ACQUIRE, acquired, 0);
  transfer_begin(&efb_color, 0);
  DkImageView source, target;
  dkImageViewDefaults(&source, &efb_color);
  dkImageViewDefaults(&target, &swap_images[image]);
  DkImageRect screen = {0, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 1};
  DkScissor area;
  if (deko_scaled_rect(from, gx_scale_numerator, gx_scale_denominator, efb_width, efb_height, &area)) {
    DkImageRect picture = {area.x, area.y, 0, area.width, area.height, 1};
    dkCmdBufBlitImage(cmd, &source, &picture, &target, &screen, DkBlitFlag_FilterLinear, 0);
  }
  transfer_end(0);
  fps_meter_draw(image);
  if (prof_split) dkCmdBufReportCounter(cmd, DkCounter_Timestamp, prof_report_gpu((int)(slot - slots), 1));
  submit();
  dkQueueSignalFence(queue, &slot->fence, true);
  slot->signalled = 1;
  uint64_t presented = nx_census_start();
  dkQueuePresentImage(queue, swapchain, image);
  nx_census_add(NX_CENSUS_PRESENT, presented, 0);
  nx_census_frame();
  log_now();
  if (prof_split) prof_log();
  frame++;
  frame_begin();
}

const GxBackend gx_backend_deko = {
  .name = "deko",
  .window_prepare = window_prepare,
  .window_ready = window_ready,
  .start = start,
  .stage_compile = stage_compile,
  .shader_link = shader_link,
  .stage_ok = stage_ok,
  .shader_use = shader_use,
  .constants_send = constants_send,
  .render_state = render_state,
  .viewport = viewport,
  .scissor = scissor,
  .texture_create = texture_create,
  .texture_upload = texture_upload,
  .texture_bind = texture_bind,
  .vertices_send = vertices_send,
  .draw = draw,
  .clear = clear,
  .copy_color = copy_color,
  .copy_depth = copy_depth,
  .present = present,
  .read_texture = read_texture,
  .read_picture = read_picture,
  .read_ready = read_ready,
  .read_finish = read_finish,
  .poke = poke,
  .fill = fill,
};
