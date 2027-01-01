// Viewport/scissor agreement when GX moves the screen origin for an offscreen pass.
// Include the real state-to-backend code; unused draw paths are stripped at link time.
#include "../../recomp/runtime/gx_draw.c"
#include <assert.h>
#include <math.h>

GxState gx;
const GxBackend *gx_backend;
static GxViewport shown;
static GxRectangle clipped;

void debug_unsupported(const char *id, const char *what, uint32_t value) { (void)id; (void)what; (void)value; }
int gx_transform_point(const Vertex *v, float out[3]) { memcpy(out, v->position, sizeof v->position); return 1; }
static void viewport_capture(const GxViewport *v) { shown = *v; }
static void scissor_capture(const GxRectangle *r) { clipped = *r; }
static void xf_value(int at, float value) { memcpy(&gx.xf[at], &value, sizeof value); }
static int close_to(float a, float b) { return fabsf(a - b) < 0.00001f; }

int main(void) {
  GxBackend backend = {.viewport = viewport_capture, .scissor = scissor_capture};
  gx_backend = &backend;
  xf_value(XF_VIEWPORT, 320); xf_value(XF_VIEWPORT + 1, -240);
  xf_value(XF_VIEWPORT + 2, 16777216); xf_value(XF_VIEWPORT + 5, 16777216);
  xf_value(XF_VIEWPORT + 3, 662); xf_value(XF_VIEWPORT + 4, 582);
  gx.bp[BP_SCISSOR_FIRST] = (342 << 12) | 342;
  gx.bp[BP_SCISSOR_LAST] = (597 << 12) | 597;

  // Ordinary full-screen origin is unchanged.
  gx.bp[BP_SCISSOR_OFFSET] = 171 | (171 << 10);
  apply_viewport(); apply_scissor();
  assert(shown.x == 0 && shown.y == 0 && shown.width == 640 && shown.height == 480);
  assert(shown.depth_near == 0 && shown.depth_far == 1);
  assert(clipped.x == 0 && clipped.y == 0 && clipped.width == 256 && clipped.height == 256);

  // A 256-square pass in the EFB: both viewport and scissor must move, not just the
  // clipping rectangle. The old fixed 342 viewport origin fails this case.
  gx.bp[BP_SCISSOR_OFFSET] = 75 | (115 << 10);
  apply_viewport(); apply_scissor();
  assert(shown.x == 192 && shown.y == 112 && shown.width == 640 && shown.height == 480);
  assert(clipped.x == 192 && clipped.y == 112 && clipped.width == 256 && clipped.height == 256);

  // Frozen depth is evaluated in the same shifted, scaled pixel coordinates sent
  // to the backend, rather than being displaced from the geometry that made it.
  Vertex vertices[3] = {{{-1, -1, 0.1f}}, {{1, -1, 0.3f}}, {{-1, 1, 0.5f}}};
  gx_reserved = vertices;
  note_depth_plane(PRIM_TRIANGLES, 3);
  assert(gx_frozen_plane_known);
  for (int i = 0; i < 3; i++) {
    float x = (shown.x + (vertices[i].position[0] + 1) * shown.width / 2) * 2;
    float y = (shown.y + (1 - vertices[i].position[1]) * shown.height / 2) * 2;
    assert(close_to(gx_frozen_plane[0] * x + gx_frozen_plane[1] * y + gx_frozen_plane[2], vertices[i].position[2]));
  }

  // Subpixel XF positions survive; each BP offset unit moves two pixels. Negative
  // origins remain available to the backend instead of being silently clamped.
  xf_value(XF_VIEWPORT + 3, 662.5f); xf_value(XF_VIEWPORT + 4, 582.25f);
  gx.bp[BP_SCISSOR_OFFSET] = 172 | (173 << 10);
  apply_viewport();
  assert(shown.x == -1.5f && shown.y == -3.75f);
  puts("ok");
  return 0;
}
