// The meter's overlay and its hint (hud.c, swing.c's view): a vertical bar inside the
// picture's right-hand edge, light at the ends and strong in the middle, the marker where
// the meter is, the strength under it, laid out in the game's pixels so it follows the
// picture; the canvas turned into few fills that paint exactly it; the same pixels through
// a backend's fills or its pokes; and the hint shown until the meter is first held.
// Compiled with hud.c, swing.c and input.c.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "harness.h"
#include "hud.h"
#include "swing.h"
#include "settings_menu.h"

static uint64_t now;
uint64_t time_base(void) { return now; }
const GxBackend *gx_backend;

enum { LIGHT = 0xff50c050u, MEDIUM = 0xff30c0e0u, STRONG = 0xff3040e0u, EDGE = 0xff181818u, WHITE = 0xffffffffu, GREY = 0xffa0a0a0u };

static HudCanvas canvas;
static uint32_t at(int x, int y) { return canvas.rgba[(y - canvas.y) * canvas.width + (x - canvas.x)]; }

// The bar's column in picture pixels (its middle), and its top and bottom inner rows, found
// from the canvas: the rows of the middle column that are a strength's color.
static int bar_x, bar_top, bar_bottom;
static int is_zone(uint32_t c) { return c == LIGHT || c == MEDIUM || c == STRONG; }
static void find_bar(void) {
  bar_x = canvas.x + canvas.width / 2;
  bar_top = bar_bottom = -1;
  // Beside the middle; the marker crosses the bar (a gap of a few rows), the label under it
  // (in the same colors) is further down.
  for (int y = canvas.y, gap = 0; y < canvas.y + canvas.height; y++) {
    if (!is_zone(at(bar_x - 1, y))) {
      if (bar_top >= 0 && ++gap > 8) break;
      continue;
    }
    gap = 0;
    if (bar_top < 0) bar_top = y;
    bar_bottom = y;
  }
}
static int marker_row(uint32_t color) {
  for (int y = canvas.y; y < canvas.y + canvas.height; y++) if (at(bar_x, y) == color && at(bar_x - 1, y) == color) return y;
  return -1;
}

// A picture buffer to paint fills and pokes into.
static uint32_t painted[EFB_HEIGHT][EFB_WIDTH];
static int fill_calls, poke_calls;
static void fill(const GxFill *fills, int count) {
  fill_calls++;
  for (int i = 0; i < count; i++) {
    for (int y = fills[i].y; y < fills[i].y + fills[i].height; y++)
      for (int x = fills[i].x; x < fills[i].x + fills[i].width; x++) painted[y][x] = fills[i].rgba;
  }
}
static void poke(int depth, int x, int y, int width, uint32_t rgba, float depth_value) {
  (void)depth_value;
  CHECK(!depth);
  poke_calls++;
  for (int i = x; i < x + width; i++) painted[y][i] = rgba;
}

int main(void) {
  // The hint: none until a controller offers the meter, then for THROW_HINT_FIRST seconds,
  // again for THROW_HINT_AGAIN after each press of A, and never once the meter's been held.
  CHECK(!throw_meter_view().hint);
  throw_meter_hint_tick(0.5f);
  CHECK(!throw_meter_view().hint);
  throw_meter_offer("r", 0);
  ThrowMeterView view = throw_meter_view();
  CHECK(view.hint && !strcmp(view.button, "r") && !view.visible);
  throw_meter_hint_tick(THROW_HINT_FIRST - 0.5f);
  CHECK(throw_meter_view().hint);
  throw_meter_offer("r", 0);
  throw_meter_hint_tick(1);
  CHECK(!throw_meter_view().hint);
  throw_meter_offer("r", 1);
  CHECK(throw_meter_view().hint);
  // Two controllers offering it in one poll count its time once.
  for (int i = 0; i < 11; i++) {
    throw_meter_offer("r", 0);
    throw_meter_offer("r", 0);
    throw_meter_hint_tick(0.5f);
  }
  CHECK(throw_meter_view().hint);
  throw_meter_offer("r", 0);
  throw_meter_hint_tick(1);
  CHECK(!throw_meter_view().hint);
  // No controller offering it any more (unplugged during the hint): gone at the next poll.
  throw_meter_offer("r", 1);
  throw_meter_hint_tick(0.01f);
  CHECK(throw_meter_view().hint);
  throw_meter_hint_tick(0.01f);
  CHECK(!throw_meter_view().hint);
  throw_meter_offer("r", 1);
  ThrowMeter let_go = {.shown_for = 0.3f};  // A meter showing but not held doesn't count as used.
  throw_meter_publish(1, &let_go, 0);
  CHECK(throw_meter_view().hint);
  ThrowMeter held = {.held = 1};
  throw_meter_publish(1, &held, 0);
  CHECK(!throw_meter_view().hint);
  ThrowMeter cleared = {0};
  throw_meter_publish(1, &cleared, 0);
  throw_meter_offer("r", 1);
  CHECK(!throw_meter_view().hint);

  GxRectangle from = {0, 0, 640, 448};
  ThrowMeterView hidden = {0};
  CHECK(!hud_meter_canvas(&hidden, &from, &canvas));
  CHECK(!hud_hint_canvas(&hidden, &from, &canvas));

  // In the middle, held: a tall narrow bar at the right-hand edge, inside the picture.
  ThrowMeterView middle = {.visible = 1, .held = 1, .position = 0, .strength = 1, .curve = 1};
  CHECK(hud_meter_canvas(&middle, &from, &canvas));
  CHECK(canvas.x >= from.x + from.width * 7 / 8 && canvas.x + canvas.width <= from.x + from.width - 8);
  CHECK(canvas.y >= 0 && canvas.y + canvas.height <= from.height);
  CHECK(canvas.height > from.height / 2 && canvas.width < 64);
  find_bar();
  CHECK(bar_top > 0 && bar_bottom - bar_top + 1 == from.height * 11 / 20);
  CHECK((bar_top + bar_bottom) / 2 > from.height / 2 - 20 && (bar_top + bar_bottom) / 2 < from.height / 2 + 20);  // Centred.
  // Light at both ends, strong in the middle, medium between, as the meter's strengths.
  int bar_middle = (bar_top + bar_bottom) / 2, quarter = (bar_bottom - bar_top) * 3 / 20;  // strength 0.7: inside the default yellow (0.56-0.86)
  CHECK_EQ(at(bar_x - 1, bar_top), LIGHT);
  CHECK_EQ(at(bar_x - 1, bar_bottom), LIGHT);
  CHECK_EQ(at(bar_x + 1, bar_middle + 6), STRONG);
  CHECK_EQ(at(bar_x - 1, bar_middle - quarter), MEDIUM);
  CHECK_EQ(at(bar_x - 1, bar_middle + quarter), MEDIUM);
  int eighth = (bar_bottom - bar_top) / 8;  // Strength a quarter: still light.
  CHECK_EQ(at(bar_x - 1, bar_top + eighth), LIGHT);
  CHECK_EQ(at(bar_x - 1, bar_bottom - eighth), LIGHT);
  // A dark edge around it.
  int left = bar_x - 1;
  while (is_zone(at(left - 1, bar_middle - quarter))) left--;
  CHECK_EQ(at(left - 1, bar_middle - quarter), EDGE);
  CHECK_EQ(at(left - 1, bar_top - 1), EDGE);
  // The white marker in the middle, wider than the bar.
  int marker = marker_row(WHITE);
  CHECK(marker >= bar_middle - 3 && marker <= bar_middle + 1);
  CHECK_EQ(at(left - 1, marker), WHITE);
  // Under it, "Strong" in red on dark.
  int red_text = 0;
  for (int y = bar_bottom + 4; y < canvas.y + canvas.height; y++)
    for (int x = canvas.x; x < canvas.x + canvas.width; x++) red_text += at(x, y) == STRONG;
  CHECK(red_text > 20);

  // At the top end, and let go at the bottom: the marker follows, grey once let go, and the
  // label goes green.
  ThrowMeterView top = middle;
  top.position = 1, top.strength = 0;
  CHECK(hud_meter_canvas(&top, &from, &canvas));
  int marker_top = marker_row(WHITE);
  CHECK(marker_top >= bar_top - 3 && marker_top <= bar_top);  // Centred on the end row.
  ThrowMeterView bottom = middle;
  bottom.held = 0, bottom.position = -1, bottom.strength = 0;
  CHECK(hud_meter_canvas(&bottom, &from, &canvas));
  CHECK_EQ(marker_row(WHITE), (uint64_t)-1);
  int marker_bottom = marker_row(GREY);
  CHECK(marker_bottom >= bar_bottom - 2 && marker_bottom <= bar_bottom);
  int green_text = 0;
  for (int y = bar_bottom + 4; y < canvas.y + canvas.height; y++)
    for (int x = canvas.x; x < canvas.x + canvas.width; x++) green_text += at(x, y) == LIGHT;
  CHECK(green_text > 20);
  // The label's word follows the parts (meter_zones): by default light under 0.56, strong from 0.86.
  CHECK(!strcmp(hud_strength_name(&middle, 0), "Light") && !strcmp(hud_strength_name(&middle, 0.57f), "Medium") &&
        !strcmp(hud_strength_name(&middle, 0.87f), "Strong"));
  CHECK(!strcmp(hud_strength_name(&middle, 0.55f), "Light") && !strcmp(hud_strength_name(&middle, 0.85f), "Medium"));
  ThrowMeterView thirds = middle;
  thirds.medium_from = 1.0f / 3, thirds.strong_from = 2.0f / 3;  // The old parts, given by the view.
  CHECK(!strcmp(hud_strength_name(&thirds, 0.34f), "Medium") && !strcmp(hud_strength_name(&thirds, 0.67f), "Strong"));
  // The parts are by place on the bar, so meter_curve changes the strengths, not where the colours are.
  ThrowMeterView wide = middle;
  wide.curve = 3;
  CHECK(hud_meter_canvas(&wide, &from, &canvas));
  CHECK_EQ(at(bar_x - 1, bar_middle - quarter), MEDIUM);
  CHECK_EQ(at(bar_x + 1, bar_middle + 6), STRONG);
  CHECK_EQ(at(bar_x - 1, bar_top + eighth), LIGHT);
  // The parts' sizes: green 56 %, yellow 30 %, red the rest, and the bar
  // no taller than before (11/20 of the picture) whatever the parts.
  {
    const float zone_sets[][2] = {{METER_ZONE_LIGHT_DEFAULT, METER_ZONE_MEDIUM_DEFAULT}, {1.0f / 3, 1.0f / 3}, {0.2f, 0.3f}, {0.6f, 0.35f}};
    for (size_t z = 0; z < sizeof zone_sets / sizeof *zone_sets; z++) {
      MotionSettings m;
      motion_defaults(&m);
      m.meter_zones[0] = zone_sets[z][0], m.meter_zones[1] = zone_sets[z][1];
      ThrowMeter held_meter = {.held = 1, .position = 0.5f, .strength = 0.5f};
      throw_meter_publish(2, &held_meter, &m);
      ThrowMeterView v = throw_meter_view();
      CHECK(hud_meter_canvas(&v, &from, &canvas));
      find_bar();
      int rows = bar_bottom - bar_top + 1, counts[3] = {0};
      CHECK_EQ(rows, from.height * 11 / 20);
      for (int y = bar_top; y <= bar_bottom; y++) {
        uint32_t c = at(bar_x - 1, y);
        if (c == LIGHT) counts[0]++;
        else if (c == MEDIUM) counts[1]++;
        else if (c == STRONG) counts[2]++;
        else if (c != WHITE && c != EDGE) CHECK(0);  // nothing else in the bar but the marker and its edge
      }
      int marker_rows = rows - counts[0] - counts[1] - counts[2];  // under the marker: not counted
      float shares[3] = {zone_sets[z][0], zone_sets[z][1], 1 - zone_sets[z][0] - zone_sets[z][1]};
      for (int i = 0; i < 3; i++) CHECK(fabsf(counts[i] - shares[i] * rows) <= 2 + marker_rows);
      held_meter.held = 0, held_meter.shown_for = 0;
      throw_meter_publish(2, &held_meter, &m);
    }
    // The default parts exactly: 0.56 / 0.30 / 0.14 (USER 01-01; was 0.4333 / 0.4333 / 0.1334).
    CHECK(fabsf(METER_ZONE_LIGHT_DEFAULT - 0.56f) < 1e-6f && fabsf(METER_ZONE_MEDIUM_DEFAULT - 0.30f) < 1e-6f);
  }

  // Laid out in the game's pixels, by the picture: a picture copied from further in keeps
  // the bar inside it, a smaller one gets a smaller bar, and one too small gets none.
  GxRectangle inset = {40, 20, 560, 400};
  CHECK(hud_meter_canvas(&middle, &inset, &canvas));
  CHECK(canvas.x + canvas.width <= 600 && canvas.x > 500 && canvas.y >= 20 && canvas.y + canvas.height <= 420);
  GxRectangle half = {0, 0, 320, 224};
  CHECK(hud_meter_canvas(&middle, &half, &canvas));
  find_bar();
  CHECK_EQ(bar_bottom - bar_top + 1, 224 * 11 / 20);
  CHECK(canvas.x + canvas.width <= 320);
  GxRectangle tiny = {0, 0, 60, 60};
  CHECK(!hud_meter_canvas(&middle, &tiny, &canvas));
  GxRectangle none = {0, 0, 0, 0};
  CHECK(!hud_meter_canvas(&middle, &none, &canvas));
  GxRectangle huge = {-300, -100, 1300, 800};  // Never past the picture buffer, whatever the copy says.
  CHECK(hud_meter_canvas(&middle, &huge, &canvas));
  CHECK(canvas.x >= 0 && canvas.x + canvas.width <= EFB_WIDTH && canvas.y >= 0 && canvas.y + canvas.height <= EFB_HEIGHT);

  // Fills: few, inside the picture, not overlapping, and painting exactly the canvas.
  CHECK(hud_meter_canvas(&middle, &from, &canvas));
  static GxFill fills[1024];
  int count = hud_canvas_fills(&canvas, &from, fills, 1024);
  CHECK(count > 10 && count < 200);
  memset(painted, 0, sizeof painted);
  for (int i = 0; i < count; i++) {
    CHECK(fills[i].width > 0 && fills[i].height > 0 && fills[i].x >= 0 && fills[i].y >= 0);
    CHECK_EQ(fills[i].rgba >> 24, 0xff);  // The canvas's clear pixels are left out.
    CHECK(fills[i].x + fills[i].width <= 640 && fills[i].y + fills[i].height <= 448);
    for (int y = fills[i].y; y < fills[i].y + fills[i].height; y++)
      for (int x = fills[i].x; x < fills[i].x + fills[i].width; x++) {
        CHECK(!painted[y][x]);  // No overlaps.
        painted[y][x] = fills[i].rgba;
      }
  }
  int same = 1;
  for (int y = 0; y < 448; y++)
    for (int x = 0; x < 640; x++) {
      int inside = x >= canvas.x && x < canvas.x + canvas.width && y >= canvas.y && y < canvas.y + canvas.height;
      uint32_t want = inside ? at(x, y) : 0;
      if (!(want >> 24)) want = 0;
      same &= painted[y][x] == want;
    }
  CHECK(same);
  // Tall runs of one color go as one fill: the bar's edges and zones aren't a fill a row.
  int tall = 0;
  for (int i = 0; i < count; i++) tall += fills[i].height > 20;
  CHECK(tall >= 5);
  CHECK_EQ(hud_canvas_fills(&canvas, &from, fills, 5), 5);  // A full list stops.
  // Clipped to the picture: a canvas reaching past it paints only inside it.
  GxRectangle narrow = {0, 0, canvas.x + 3, 448};
  count = hud_canvas_fills(&canvas, &narrow, fills, 1024);
  CHECK(count > 0);
  for (int i = 0; i < count; i++) CHECK(fills[i].x + fills[i].width <= canvas.x + 3);
  GxRectangle short_one = {0, canvas.y + 3, 640, 40};
  count = hud_canvas_fills(&canvas, &short_one, fills, 1024);
  CHECK(count > 0);
  for (int i = 0; i < count; i++) CHECK(fills[i].y >= canvas.y + 3 && fills[i].y + fills[i].height <= canvas.y + 43);

  // Drawn through the backend's fills in one call, or its pokes a row each, to the same pixels.
  static GxBackend backend;
  backend.fill = fill;
  backend.poke = poke;
  gx_backend = &backend;
  ThrowMeter showing = {.held = 1, .position = 0, .strength = 1};
  throw_meter_publish(0, &showing, 0);
  memset(painted, 0, sizeof painted);
  hud_draw(&from);
  CHECK_EQ(fill_calls, 1);
  CHECK_EQ(poke_calls, 0);
  static uint32_t through_fills[EFB_HEIGHT][EFB_WIDTH];
  memcpy(through_fills, painted, sizeof painted);
  CHECK_EQ(painted[marker][canvas.x + canvas.width / 2], WHITE);  // The marker, over the middle.
  backend.fill = 0;
  memset(painted, 0, sizeof painted);
  hud_draw(&from);
  CHECK(poke_calls > 100);
  CHECK(!memcmp(painted, through_fills, sizeof painted));
  // Let go, it lingers; gone, nothing is drawn.
  ThrowMeter gone = {0};
  throw_meter_publish(0, &gone, 0);
  fill_calls = poke_calls = 0;
  backend.fill = fill;
  hud_draw(&from);
  CHECK_EQ(fill_calls + poke_calls, 0);

  // The hint: shown in the same place, naming the button, only while no meter shows.
  ThrowMeterView hinting = {.hint = 1, .button = "zr"};
  CHECK(hud_hint_canvas(&hinting, &from, &canvas));
  CHECK(canvas.x + canvas.width <= 640 - 8 && canvas.x > 640 * 3 / 4);
  int white = 0;
  for (int i = 0; i < canvas.width * canvas.height; i++) white += canvas.rgba[i] == WHITE;
  CHECK(white > 60);
  ThrowMeterView hinting_r = {.hint = 1, .button = "r"};
  CHECK(hud_hint_canvas(&hinting_r, &from, &canvas));
  int width_r = canvas.width;
  CHECK(hud_hint_canvas(&hinting, &from, &canvas));
  CHECK(canvas.width >= width_r);  // "Hold ZR" is wider than "Hold R" or as wide, never cut.
  static HudCanvas upper;
  ThrowMeterView hinting_upper = {.hint = 1, .button = "ZR"};
  CHECK(hud_hint_canvas(&hinting_upper, &from, &upper));
  CHECK(!memcmp(upper.rgba, canvas.rgba, (size_t)canvas.width * canvas.height * sizeof *canvas.rgba));  // Named in capitals.
  hinting.visible = 1;
  CHECK(!hud_hint_canvas(&hinting, &from, &canvas));
  ThrowMeterView no_button = {.hint = 1};
  CHECK(!hud_hint_canvas(&no_button, &from, &canvas));

  // (boomblox-meterzones-0102) The settings screen: centred panel inside the picture, the chosen row in its colour,
  // few enough fills for every backend (Vulkan / deko take 1024 a call), the no-gyro line; the title's hint low in the
  // middle; and while the screen is open hud_draw draws it instead of the meter.
  {
    enum { CHOSEN = 0xff30d0f0u, PANEL = 0xff202020u };
    SettingsMenuView menu = {.open = 1, .player = 0, .row = MENU_ROW_SPEED, .has_gyro = 1, .pref = {1, 7, 0, 1}};
    SettingsMenuView closed = menu;
    closed.open = 0;
    CHECK(!hud_menu_canvas(&closed, &from, &canvas));
    GxRectangle small = {0, 0, 150, 120};
    CHECK(!hud_menu_canvas(&menu, &small, &canvas));
    const GxRectangle pictures[] = {{0, 0, 640, 448}, {0, 0, 640, 528}, {0, 0, 320, 224}, {40, 20, 560, 400}};
    for (size_t k = 0; k < sizeof pictures / sizeof *pictures; k++) {
      const GxRectangle *pic = &pictures[k];
      CHECK(hud_menu_canvas(&menu, pic, &canvas));
      CHECK(canvas.x >= pic->x && canvas.y >= pic->y && canvas.x + canvas.width <= pic->x + pic->width && canvas.y + canvas.height <= pic->y + pic->height);
      int mid_x = canvas.x + canvas.width / 2, mid_y = canvas.y + canvas.height / 2;
      CHECK(abs(mid_x - (pic->x + pic->width / 2)) <= 1 && abs(mid_y - (pic->y + pic->height / 2)) <= 1);
      int chosen = 0, panel = 0;
      for (int i = 0; i < canvas.width * canvas.height; i++) chosen += canvas.rgba[i] == CHOSEN, panel += canvas.rgba[i] == PANEL;
      CHECK(chosen > 50 && panel > canvas.width * canvas.height / 2);
      static GxFill menu_fills[4096];
      int n = hud_canvas_fills(&canvas, pic, menu_fills, 4096);
      CHECK(n > 50 && n < 2048);  // hud.c / gx_vulkan.c / gx_deko.c take 2048 a call
      SettingsMenuView worst = {.open = 1, .row = MENU_ROW_SPEED, .has_gyro = 0, .pref = {0, 10, 1, 1}};
      CHECK(hud_menu_canvas(&worst, pic, &canvas));
      n = hud_canvas_fills(&canvas, pic, menu_fills, 4096);
      CHECK(n > 50 && n < 2048);
    }
    // The speed row's cells: 7 lit in the chosen colour, 3 dark.
    CHECK(hud_menu_canvas(&menu, &from, &canvas));
    SettingsMenuView slower = menu;
    slower.pref.sensitivity = 2;
    static HudCanvas other;
    CHECK(hud_menu_canvas(&slower, &from, &other));
    int chosen_fast = 0, chosen_slow = 0;
    for (int i = 0; i < canvas.width * canvas.height; i++) chosen_fast += canvas.rgba[i] == CHOSEN, chosen_slow += other.rgba[i] == CHOSEN;
    CHECK(chosen_fast > chosen_slow);
    SettingsMenuView no_gyro = menu;
    no_gyro.has_gyro = 0;
    CHECK(hud_menu_canvas(&no_gyro, &from, &other));
    CHECK(memcmp(canvas.rgba, other.rgba, sizeof(uint32_t) * (size_t)(canvas.width * canvas.height)) != 0);
    // The hint.
    SettingsMenuView hint = {.hint = 1, .button = "minus"};
    CHECK(hud_menu_hint_canvas(&hint, &from, &canvas));
    CHECK(canvas.y > from.height / 2 && canvas.y + canvas.height <= from.height && abs(canvas.x + canvas.width / 2 - 320) <= 1);
    hint.open = 1;
    CHECK(!hud_menu_hint_canvas(&hint, &from, &canvas));
    hint.open = 0, hint.button[0] = 0;
    CHECK(!hud_menu_hint_canvas(&hint, &from, &canvas));
    // hud_draw: the screen open covers the meter.
    MenuSettings on;
    menu_settings_defaults(&on);
    on.on = 1;
    settings_menu_reset();
    settings_menu_configure(&on, 0);
    for (int i = 0; i < 250; i++) settings_menu_poll(0, PAD_MINUS, 0.004f, 1);
    CHECK(settings_menu_is_open());
    ThrowMeter meter_up = {.held = 1, .position = 0, .strength = 1};
    throw_meter_publish(0, &meter_up, 0);
    memset(painted, 0, sizeof painted);
    hud_draw(&from);
    CHECK_EQ(painted[448 / 2][640 / 2] != 0, 1);  // the panel in the middle
    int red_right = 0;
    for (int y = 0; y < 448; y++) for (int x = 600; x < 640; x++) red_right += painted[y][x] == STRONG;
    CHECK_EQ(red_right, 0);  // no meter
    settings_menu_reset();
    meter_up.held = 0;
    throw_meter_publish(0, &meter_up, 0);
  }

  return finish();
}
