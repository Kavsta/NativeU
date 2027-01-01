// What the console draws over the game's picture, just before it's shown: for now, the
// power meter of [motion] throw = meter (swing.h) and its first-time hint. Drawn into the
// picture the game has finished (which the game clears for its next frame), after all of
// it, so it stays on top of the game's own cards and menus.
//
// The meter is a vertical bar at the picture's right-hand edge: light (green) at both ends,
// medium (yellow) either side of the middle, strong (red) in the middle, each as long as
// [motion] meter_zones says (the bar itself is the same size whatever the parts), a white marker where
// the meter is, and under it the strength the marker is on (the throw's, once let go). It is
// laid out in the game's pixels, so it grows with the window and the scale like the picture.
#pragma once
#include "gx_backend.h"
#include "swing.h"
#include "settings_menu.h"

// Draws over `from`, the part of the picture about to be shown, in the game's pixels.
void hud_draw(const GxRectangle *from);

// A small picture of the overlay's, in the game's pixels: `width` by `height` at x, y, one
// rgba each (red in the low byte); alpha 0 leaves the game's pixel as it is.
enum { HUD_CANVAS_MOST = 320 * 240 };  // the settings screen's panel is the biggest
typedef struct {
  int x, y, width, height;
  uint32_t rgba[HUD_CANVAS_MOST];
} HudCanvas;

// The meter's canvas for `view` over `from`, and the hint's. 0 when there's nothing to draw
// (the view hides it, or the picture is too small for it).
int hud_meter_canvas(const ThrowMeterView *view, const GxRectangle *from, HudCanvas *canvas);
int hud_hint_canvas(const ThrowMeterView *view, const GxRectangle *from, HudCanvas *canvas);

// (boomblox-meterzones-0102) The settings screen: a dark panel in the middle of the picture (title, the six rows with
// the chosen one marked, the speed's ten cells, a recentre / no-gyro line and the keys); and the title's hint
// "Hold MINUS / gyro settings" low in the middle. 0 when there's nothing to draw. Laid out in the game's pixels.
int hud_menu_canvas(const SettingsMenuView *view, const GxRectangle *from, HudCanvas *canvas);
int hud_menu_hint_canvas(const SettingsMenuView *view, const GxRectangle *from, HudCanvas *canvas);

// The meter's strength as a word: "Light", "Medium" or "Strong", by the view's parts (meter_zones).
const char *hud_strength_name(const ThrowMeterView *view, float strength);

// A canvas as rectangles of one color (GxFill), the transparent pixels left out, clipped
// to `from` and the picture buffer: up to `most`. Returns how many.
int hud_canvas_fills(const HudCanvas *canvas, const GxRectangle *from, GxFill *fills, int most);
