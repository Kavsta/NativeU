// The overlay hud.h describes.
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "hud.h"

// Light at the ends, medium either side, strong in the middle, as the meter's strength.
static const uint32_t LIGHT = 0xff50c050u, MEDIUM = 0xff30c0e0u, STRONG = 0xff3040e0u, EDGE = 0xff181818u,
                      MARKER = 0xffffffffu, MARKER_LET_GO = 0xffa0a0a0u, TEXT = 0xffffffffu;

// ---- A small font: rows of five pixels, the leftmost in bit 4, seven to the line and two under it ----

enum { GLYPH_WIDTH = 5, GLYPH_ROWS = 9, GLYPH_ADVANCE = 6 };
static const struct { char letter; uint8_t rows[GLYPH_ROWS]; } glyphs[] = {
  {'A', {0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}}, {'B', {0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e}},
  {'C', {0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e}}, {'D', {0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e}},
  {'E', {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f}}, {'F', {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10}},
  {'G', {0x0e, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0f}}, {'H', {0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}},
  {'I', {0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0c}},
  {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f}},
  {'M', {0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
  {'O', {0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e}}, {'P', {0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10}},
  {'Q', {0x0e, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0d}}, {'R', {0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11}},
  {'S', {0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e}}, {'T', {0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
  {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04}},
  {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0a}}, {'X', {0x11, 0x11, 0x0a, 0x04, 0x0a, 0x11, 0x11}},
  {'Y', {0x11, 0x11, 0x0a, 0x04, 0x04, 0x04, 0x04}}, {'Z', {0x1f, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1f}},
  {'d', {0x01, 0x01, 0x0d, 0x13, 0x11, 0x11, 0x0f}}, {'e', {0x00, 0x00, 0x0e, 0x11, 0x1f, 0x10, 0x0e}},
  {'g', {0x00, 0x00, 0x0f, 0x11, 0x11, 0x11, 0x0f, 0x01, 0x0e}}, {'h', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}},
  {'i', {0x04, 0x00, 0x0c, 0x04, 0x04, 0x04, 0x0e}}, {'l', {0x0c, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e}},
  {'m', {0x00, 0x00, 0x1a, 0x15, 0x15, 0x15, 0x15}}, {'n', {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11}},
  {'o', {0x00, 0x00, 0x0e, 0x11, 0x11, 0x11, 0x0e}}, {'r', {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}},
  {'s', {0x00, 0x00, 0x0f, 0x10, 0x0e, 0x01, 0x1e}}, {'t', {0x08, 0x08, 0x1c, 0x08, 0x08, 0x09, 0x06}},
  {'u', {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0d}}, {'w', {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0a}},
  // (boomblox-meterzones-0102) the settings screen's letters, digits and marks
  {'a', {0x00, 0x00, 0x0e, 0x01, 0x0f, 0x11, 0x0f}}, {'b', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1e}},
  {'c', {0x00, 0x00, 0x0e, 0x10, 0x10, 0x11, 0x0e}}, {'f', {0x06, 0x09, 0x08, 0x1c, 0x08, 0x08, 0x08}},
  {'k', {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}}, {'p', {0x00, 0x00, 0x1e, 0x11, 0x11, 0x11, 0x1e, 0x10, 0x10}},
  {'v', {0x00, 0x00, 0x11, 0x11, 0x11, 0x0a, 0x04}}, {'x', {0x00, 0x00, 0x11, 0x0a, 0x04, 0x0a, 0x11}},
  {'y', {0x00, 0x00, 0x11, 0x11, 0x11, 0x11, 0x0f, 0x01, 0x0e}},
  {'0', {0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e}}, {'1', {0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e}},
  {'2', {0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f}}, {'3', {0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e}},
  {'4', {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02}}, {'5', {0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e}},
  {'6', {0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e}}, {'7', {0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
  {'8', {0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e}}, {'9', {0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c}},
  {':', {0x00, 0x04, 0x00, 0x00, 0x00, 0x04, 0x00}}, {'-', {0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00}},
  {'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}}, {'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
};

static const uint8_t *glyph(char letter) {
  for (size_t i = 0; i < sizeof glyphs / sizeof *glyphs; i++) if (glyphs[i].letter == letter) return glyphs[i].rows;
  return 0;  // A space, or anything else: nothing drawn.
}

static int text_width(const char *text, int size) {
  int count = (int)strlen(text);
  return count ? count * GLYPH_ADVANCE * size - size : 0;
}

// ---- Drawing on a canvas ----

static void rectangle(HudCanvas *canvas, int x, int y, int width, int height, uint32_t rgba) {
  int right = x + width, bottom = y + height;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (right > canvas->width) right = canvas->width;
  if (bottom > canvas->height) bottom = canvas->height;
  for (int row = y; row < bottom; row++) {
    for (int column = x; column < right; column++) canvas->rgba[row * canvas->width + column] = rgba;
  }
}

static void text(HudCanvas *canvas, int x, int y, const char *line, int size, uint32_t rgba) {
  for (; *line; line++, x += GLYPH_ADVANCE * size) {
    const uint8_t *rows = glyph(*line);
    if (!rows) continue;
    for (int row = 0; row < GLYPH_ROWS; row++) {
      for (int column = 0; column < GLYPH_WIDTH; column++) {
        if (rows[row] & (0x10 >> column)) rectangle(canvas, x + column * size, y + row * size, size, size, rgba);
      }
    }
  }
}

// The canvas's size and place; 0 if it doesn't fit the picture or the canvas.
static int place(HudCanvas *canvas, const GxRectangle *area, int width, int height, int x, int y) {
  if (width <= 0 || height <= 0 || width > area->width || height > area->height || width * height > HUD_CANVAS_MOST) return 0;
  canvas->x = x, canvas->y = y, canvas->width = width, canvas->height = height;
  memset(canvas->rgba, 0, (size_t)width * height * sizeof *canvas->rgba);
  return 1;
}

// The part of `from` inside the picture buffer.
static GxRectangle visible(const GxRectangle *from) {
  int left = from->x > 0 ? from->x : 0, top = from->y > 0 ? from->y : 0;
  int right = from->x + from->width < EFB_WIDTH ? from->x + from->width : EFB_WIDTH;
  int bottom = from->y + from->height < EFB_HEIGHT ? from->y + from->height : EFB_HEIGHT;
  return (GxRectangle){left, top, right - left, bottom - top};
}

// The view's zone starts, or the default parts' for a view made without them (both 0).
static int zone_of(const ThrowMeterView *view, float strength) {
  float medium_from = view->medium_from, strong_from = view->strong_from;
  if (!(medium_from > 0 && strong_from > medium_from)) throw_meter_zone_starts(0, view->curve, &medium_from, &strong_from);
  return throw_meter_zone(strength, medium_from, strong_from);
}

const char *hud_strength_name(const ThrowMeterView *view, float strength) {
  static const char *const names[] = {"Light", "Medium", "Strong"};
  return names[zone_of(view, strength)];
}

static uint32_t strength_color(const ThrowMeterView *view, float strength) {
  static const uint32_t colors[] = {LIGHT, MEDIUM, STRONG};
  return colors[zone_of(view, strength)];
}

// Sizes in the game's pixels, for a picture `height` tall: the bar's unit and the text's.
static int unit_of(int height) { return height / 224 > 1 ? height / 224 : 1; }
static int text_size_of(int height) { return height / 448 > 1 ? height / 448 : 1; }

int hud_meter_canvas(const ThrowMeterView *view, const GxRectangle *from, HudCanvas *canvas) {
  if (!view->visible) return 0;
  GxRectangle area = visible(from);
  if (area.width < 64 || area.height < 96) return 0;
  int unit = unit_of(area.height), size = text_size_of(area.height);
  int bar_width = 5 * unit, bar_height = area.height * 11 / 20;
  int marker_width = bar_width + 4 * unit, marker_height = 2 * unit;
  int label_width = text_width("Medium", size) + 4 * size, label_height = GLYPH_ROWS * size + 2 * size;
  int width = label_width > marker_width + 2 ? label_width : marker_width + 2;
  // Room above and below the bar for the marker at either end, then the label.
  int over = marker_height / 2 + 1, gap = 3 * unit;
  int height = over + bar_height + 2 + over + gap + label_height;
  int x = area.x + area.width - area.width / 40 - width, y = area.y + (area.height - height) / 2;
  if (!place(canvas, &area, width, height, x, y)) return 0;
  // The bar: a dark edge, then each row colored by the strength there, strong in the middle.
  int bar_left = (width - bar_width - 2) / 2, bar_top = over;
  rectangle(canvas, bar_left, bar_top, bar_width + 2, bar_height + 2, EDGE);
  for (int row = 0; row < bar_height; row++) {
    float position = 1 - 2 * (row + 0.5f) / bar_height;  // 1 at the top, -1 at the bottom.
    rectangle(canvas, bar_left + 1, bar_top + 1 + row, bar_width, 1, strength_color(view, throw_meter_strength(position, view->curve)));
  }
  // The marker: -1 (where it starts) at the bottom, 1 at the top.
  float position = view->position < -1 ? -1 : view->position > 1 ? 1 : view->position;
  int middle = bar_top + 1 + (int)((1 - position) / 2 * (bar_height - 1) + 0.5f);
  int marker_left = (width - marker_width) / 2, marker_top = middle - marker_height / 2;
  rectangle(canvas, marker_left - 1, marker_top - 1, marker_width + 2, marker_height + 2, EDGE);
  rectangle(canvas, marker_left, marker_top, marker_width, marker_height, view->held ? MARKER : MARKER_LET_GO);
  // The label: the strength the marker is on, which is the throw's once let go.
  int label_top = height - label_height, label_left = (width - label_width) / 2;
  rectangle(canvas, label_left, label_top, label_width, label_height, EDGE);
  const char *name = hud_strength_name(view, view->strength);
  text(canvas, (width - text_width(name, size)) / 2, label_top + size, name, size, strength_color(view, view->strength));
  return 1;
}

int hud_hint_canvas(const ThrowMeterView *view, const GxRectangle *from, HudCanvas *canvas) {
  if (!view->hint || view->visible || !view->button[0]) return 0;
  GxRectangle area = visible(from);
  if (area.width < 64 || area.height < 96) return 0;
  // "Hold R" over "to throw", in a dark box where the meter will be, in the bar's unit: larger
  // than the label, as it's read once.
  char first[32];
  int length = snprintf(first, sizeof first, "Hold ");
  for (const char *c = view->button; *c && length < (int)sizeof first - 1; c++) first[length++] = (char)toupper((unsigned char)*c);
  first[length] = 0;
  const char *second = "to throw";
  int size = unit_of(area.height), line = GLYPH_ROWS * size + size;
  int first_width = text_width(first, size), second_width = text_width(second, size);
  int width = (first_width > second_width ? first_width : second_width) + 6 * size, height = 2 * line + 3 * size;
  int x = area.x + area.width - area.width / 40 - width, y = area.y + (area.height - height) / 2;
  if (!place(canvas, &area, width, height, x, y)) return 0;
  rectangle(canvas, 0, 0, width, height, EDGE);
  text(canvas, (width - first_width) / 2, 2 * size, first, size, TEXT);
  text(canvas, (width - second_width) / 2, 2 * size + line, second, size, TEXT);
  return 1;
}

int hud_canvas_fills(const HudCanvas *canvas, const GxRectangle *from, GxFill *fills, int most) {
  GxRectangle area = visible(from);
  int count = 0, row_began = 0;  // Fills from row_began on end at the row before this one, at most.
  for (int row = 0; row < canvas->height; row++) {
    int y = canvas->y + row, this_row = count;
    if (y < area.y || y >= area.y + area.height) continue;
    const uint32_t *pixels = canvas->rgba + row * canvas->width;
    for (int column = 0; column < canvas->width;) {
      uint32_t rgba = pixels[column];
      int end = column + 1;
      while (end < canvas->width && pixels[end] == rgba) end++;
      int x = canvas->x + column, width = end - column;
      column = end;
      if (!(rgba >> 24)) continue;  // Transparent.
      if (x < area.x) width -= area.x - x, x = area.x;
      if (x + width > area.x + area.width) width = area.x + area.width - x;
      if (width <= 0) continue;
      // The same run on the row above makes that fill taller.
      int grown = 0;
      for (int i = row_began; i < this_row && !grown; i++) {
        GxFill *above = &fills[i];
        if (above->x == x && above->width == width && above->rgba == rgba && above->y + above->height == y) above->height++, grown = 1;
      }
      if (grown) continue;
      if (count >= most) return count;
      fills[count++] = (GxFill){x, y, width, 1, rgba};
    }
    // Fills that didn't grow this row are finished; keep only those that did (or are new)
    // in the search, by moving the finished ones before row_began.
    for (int i = row_began; i < count; i++) {
      if (fills[i].y + fills[i].height != y + 1) {
        GxFill finished = fills[i];
        memmove(&fills[row_began + 1], &fills[row_began], (size_t)(i - row_began) * sizeof *fills);
        fills[row_began++] = finished;
      }
    }
  }
  return count;
}

enum { FILLS_MOST = 2048 };  // the settings screen's text takes ~1050 (boomblox-meterzones-0102)

static void draw(const HudCanvas *canvas, const GxRectangle *from) {
  static GxFill fills[FILLS_MOST];
  int count = hud_canvas_fills(canvas, from, fills, FILLS_MOST);
  if (gx_backend->fill) {
    gx_backend->fill(fills, count);
    return;
  }
  for (int i = 0; i < count; i++) {
    for (int row = 0; row < fills[i].height; row++) gx_backend->poke(0, fills[i].x, fills[i].y + row, fills[i].width, fills[i].rgba, 0);
  }
}

// ---- The settings screen (settings_menu.h) and its title hint ----

static const uint32_t PANEL = 0xff202020u, CHOSEN = 0xff30d0f0u, DIM = 0xff909090u, OFF_CELL = 0xff505050u;

int hud_menu_canvas(const SettingsMenuView *view, const GxRectangle *from, HudCanvas *canvas) {
  if (!view->open) return 0;
  GxRectangle area = visible(from);
  if (area.width < 200 || area.height < 160) return 0;
  int size = unit_of(area.height), line = GLYPH_ROWS * size + 2 * size, pad = 4 * size;
  int label_x = pad + GLYPH_ADVANCE * size * 2, value_x = label_x + GLYPH_ADVANCE * size * 10;
  int width = pad * 2 + text_width("No gyro: R stick aims", size) + GLYPH_ADVANCE * size, height = pad * 2 + line * 9;
  int x = area.x + (area.width - width) / 2, y = area.y + (area.height - height) / 2;
  if (!place(canvas, &area, width, height, x, y)) return 0;
  rectangle(canvas, 0, 0, width, height, EDGE);
  rectangle(canvas, size, size, width - 2 * size, height - 2 * size, PANEL);
  text(canvas, (width - text_width("GYRO SETTINGS", size)) / 2, pad, "GYRO SETTINGS", size, TEXT);
  const GyroPref *p = &view->pref;
  char player[8], speed[4];
  snprintf(player, sizeof player, "< %d >", view->player + 1);
  snprintf(speed, sizeof speed, "%d", p->sensitivity);
  const char *labels[MENU_ROWS] = {"Player", "Gyro", "Speed", "Invert X", "Invert Y", "Done"};
  const char *values[MENU_ROWS] = {player, p->on ? "On" : "Off", speed, p->invert_x ? "Yes" : "No", p->invert_y ? "Yes" : "No", ""};
  for (int row = 0; row < MENU_ROWS; row++) {
    int top = pad + line * (row + 1);
    uint32_t color = row == view->row ? CHOSEN : TEXT;
    if (row == view->row) text(canvas, pad, top, ">", size, CHOSEN);
    text(canvas, label_x, top, labels[row], size, color);
    text(canvas, value_x, top, values[row], size, row == MENU_ROW_GYRO && !p->on ? DIM : color);
    if (row == MENU_ROW_SPEED) {  // ten cells, lit up to the step
      int cell = 2 * size, left = value_x + GLYPH_ADVANCE * size * 3;
      for (int i = 0; i < GYRO_SENSITIVITY_MAX; i++)
        rectangle(canvas, left + i * (cell + size), top + size, cell, GLYPH_ROWS * size - 3 * size, i < p->sensitivity ? color : OFF_CELL);
    }
  }
  text(canvas, pad, pad + line * 7, view->has_gyro ? "R stick: recentre" : "No gyro: R stick aims", size, DIM);
  text(canvas, pad, pad + line * 8, "A change  B close", size, DIM);
  return 1;
}

int hud_menu_hint_canvas(const SettingsMenuView *view, const GxRectangle *from, HudCanvas *canvas) {
  if (!view->hint || view->open || !view->button[0]) return 0;
  GxRectangle area = visible(from);
  if (area.width < 128 || area.height < 96) return 0;
  char first[32];
  int length = snprintf(first, sizeof first, "Hold ");
  for (const char *c = view->button; *c && length < (int)sizeof first - 1; c++) first[length++] = (char)toupper((unsigned char)*c);
  first[length] = 0;
  const char *second = "gyro settings";
  int size = unit_of(area.height), line = GLYPH_ROWS * size + size;
  int first_width = text_width(first, size), second_width = text_width(second, size);
  int width = (first_width > second_width ? first_width : second_width) + 6 * size, height = 2 * line + 3 * size;
  int x = area.x + (area.width - width) / 2, y = area.y + area.height - area.height / 12 - height;  // low in the middle
  if (!place(canvas, &area, width, height, x, y)) return 0;
  rectangle(canvas, 0, 0, width, height, EDGE);
  text(canvas, (width - first_width) / 2, 2 * size, first, size, TEXT);
  text(canvas, (width - second_width) / 2, 2 * size + line, second, size, TEXT);
  return 1;
}

void hud_draw(const GxRectangle *from) {
  if (!gx_backend || (!gx_backend->poke && !gx_backend->fill)) return;
  static HudCanvas canvas;  // Only the thread that presents draws.
  SettingsMenuView menu = settings_menu_view();
  if (menu.open) {  // the screen covers the meter: nothing is thrown while it is open
    if (hud_menu_canvas(&menu, from, &canvas)) draw(&canvas, from);
    return;
  }
  ThrowMeterView view = throw_meter_view();
  if ((view.visible || view.hint) && (hud_meter_canvas(&view, from, &canvas) || hud_hint_canvas(&view, from, &canvas))) draw(&canvas, from);
  if (menu.hint && hud_menu_hint_canvas(&menu, from, &canvas)) draw(&canvas, from);
}
