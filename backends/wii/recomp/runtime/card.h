// The compile card: shown while everything a title is known to draw with is built, before
// its first picture (gx_shader_prepare's progress), so a long build never looks like a hang.
// A line of text over a bar, white on black, drawn by the processor with a small built-in
// font, so any backend can show it by copying the pixels to the window.
#pragma once
#include <stdint.h>

// Fills `rgba` (width by height, four bytes a pixel: red, green, blue, alpha, top row first)
// with the card for `done` of `total`. `done` past `total` counts as all of it.
void card_draw(uint8_t *rgba, int width, int height, unsigned done, unsigned total);

// Adds the title (window_title.h) on a line of its own above the progress line.
void card_title(uint8_t *rgba, int width, int height, const char *title);

// Where the bar goes in such a picture, for drawing and for tests.
typedef struct { int left, top, width, height; } CardBar;
CardBar card_bar(int width, int height);
