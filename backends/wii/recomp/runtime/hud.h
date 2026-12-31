// What the console draws over the game's picture, just before it's shown: for now, the
// power meter of [motion] throw = meter (swing.h). Drawn with the backend's pokes, into the
// picture the game has finished, which the game clears for its next frame.
#pragma once
#include "gx_backend.h"
#include "swing.h"

// Draws over `from`, the part of the picture about to be shown, in the game's pixels.
void hud_draw(const GxRectangle *from);

// The bar's runs of one color: light, medium and strong where the meter's strength is under
// a third, under two thirds, and above (throw_peak_g's parts), for drawing and for tests: up to `most`, each a row's x, y,
// width and color (red in the low byte). Returns how many.
typedef struct { int x, y, width; uint32_t rgba; } HudRun;
int hud_meter_runs(const ThrowMeterView *view, const GxRectangle *from, HudRun *runs, int most);
