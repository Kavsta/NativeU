// How a host controller stands in for a Wii Remote (pad_map.c), with made-up samples:
// each layout's buttons, motion turned into the remote's axes, the remote's roll, the
// gyro pointer, and the gyro's drift taken out while the controller is still. Compiled
// with pad_map.c.
#include <math.h>
#include <stdlib.h>
#include "harness.h"
#include "pad_map.h"

static int near(float got, float want, float within) { return fabsf(got - want) <= within; }

// Seconds of the same reading at 200 samples a second.
static void hold(PadPointer *pointer, const float accel[3], const float gyro[3], float seconds, int sideways) {
  for (int i = 0; i < (int)(seconds * 200 + 0.5f); i++) pad_pointer_update(pointer, accel, gyro, 0.005f, 1, sideways);
}

int main(void) {
  CHECK_EQ(pad_button_named("zr"), PAD_ZR);
  CHECK_EQ(pad_button_named("right_stick"), PAD_RIGHT_STICK);
  CHECK_EQ(pad_button_named("none"), 0);
  CHECK_EQ(pad_layout(ATTACHMENT_CLASSIC, 1), PAD_AS_CLASSIC);
  CHECK_EQ(pad_layout(ATTACHMENT_NUNCHUK, 0), PAD_AS_REMOTE);
  CHECK_EQ(pad_layout(ATTACHMENT_NONE, 1), PAD_AS_SIDEWAYS);

  // Upright: A on the right, B under ZR (and on b), 1 and 2 on y and x, C and Z on the
  // left shoulders.
  PadInput pad = {.buttons = PAD_A | PAD_ZR | PAD_Y | PAD_L | PAD_ZL | PAD_UP | PAD_HOME};
  CHECK_EQ(pad_wii_buttons(&pad, PAD_AS_REMOTE), BUTTON_A | BUTTON_B | BUTTON_ONE | BUTTON_NUNCHUK_C | BUTTON_NUNCHUK_Z | BUTTON_UP | BUTTON_HOME);
  pad = (PadInput){.buttons = PAD_X | PAD_B | PAD_PLUS};
  CHECK_EQ(pad_wii_buttons(&pad, PAD_AS_REMOTE), BUTTON_TWO | BUTTON_B | BUTTON_PLUS);
  // The Classic Controller where a Nintendo controller has them; its x and y are 1 and 2.
  pad = (PadInput){.buttons = PAD_X | PAD_Y | PAD_L | PAD_R | PAD_ZL | PAD_ZR | PAD_MINUS | PAD_LEFT};
  CHECK_EQ(pad_wii_buttons(&pad, PAD_AS_CLASSIC), BUTTON_ONE | BUTTON_TWO | BUTTON_CLASSIC_L | BUTTON_CLASSIC_R |
                                                  BUTTON_CLASSIC_ZL | BUTTON_CLASSIC_ZR | BUTTON_MINUS | BUTTON_LEFT);
  // Sideways, a quarter turn: the way up in the hand is the remote's right, and the stick works the D-pad.
  pad = (PadInput){.buttons = PAD_UP | PAD_B | PAD_A};
  CHECK_EQ(pad_wii_buttons(&pad, PAD_AS_SIDEWAYS), BUTTON_RIGHT | BUTTON_ONE | BUTTON_TWO);
  pad = (PadInput){.left = {-0.9f, 0}, .stick = pad_stick_dpad(-0.9f, 0, 0)};
  CHECK_EQ(pad_wii_buttons(&pad, PAD_AS_SIDEWAYS), BUTTON_UP);
  pad = (PadInput){.left = {0.2f, -0.8f}, .stick = pad_stick_dpad(0.2f, -0.8f, 0)};
  CHECK_EQ(pad_wii_buttons(&pad, PAD_AS_SIDEWAYS), BUTTON_LEFT);
  CHECK_EQ(pad_wii_buttons(&pad, PAD_AS_REMOTE), 0);  // Upright, the stick is the Nunchuk's.

  // Motion into the remote's axes: flat, pointing up, turned clockwise.
  float remote[3];
  pad_remote_axes((float[3]){0, 1, 0}, 0, remote);
  CHECK(near(remote[0], 0, 1e-6f) && near(remote[1], 0, 1e-6f) && near(remote[2], 1, 1e-6f));
  pad_remote_axes((float[3]){0, 0, -1}, 0, remote);  // Gravity's pull along the controller's far side: pointing up.
  CHECK(near(remote[1], 1, 1e-6f));
  float turn = 0.5f;
  pad_remote_axes((float[3]){-sinf(turn), cosf(turn), 0}, 0, remote);
  CHECK(near(remote[0], -sinf(turn), 1e-6f) && near(remote[2], cosf(turn), 1e-6f));  // As the pipe's roll gives.
  pad_remote_axes((float[3]){1, 0, 0}, 1, remote);  // Sideways, the far end is the controller's right.
  CHECK(near(remote[1], 1, 1e-6f));

  // The Switch's six-axis sensor into SDL's axes (kirbyplay1230): flat and face up nn::hid reads (0, 0, -1),
  // SDL (0, 1, 0).
  float sdl[3], sdl_gyro[3];
  pad_from_nx_sixaxis((float[3]){0, 0, -1}, (float[3]){0, 0, 0}, sdl, sdl_gyro);
  CHECK(near(sdl[0], 0, 1e-6f) && near(sdl[1], 1, 1e-6f) && near(sdl[2], 0, 1e-6f));
  pad_from_nx_sixaxis((float[3]){0.25f, 0.5f, -0.75f}, (float[3]){0.5f, -0.25f, 1}, sdl, sdl_gyro);
  CHECK(near(sdl[0], -0.25f, 1e-6f) && near(sdl[1], 0.75f, 1e-6f) && near(sdl[2], 0.5f, 1e-6f));
  CHECK(near(sdl_gyro[0], 180, 1e-4f) && near(sdl_gyro[1], 360, 1e-4f) && near(sdl_gyro[2], 90, 1e-4f));
  // Round trip against yuzu's SDL -> nn::hid (accel_x = -d0, accel_y = d2, accel_z = -d1; gyro_x = d0,
  // gyro_y = -d2, gyro_z = d1, in turns): every axis lands back.
  for (int axis = 0; axis < 3; axis++) {
    float nx[3] = {0, 0, 0}, nt[3] = {0, 0, 0};
    nx[axis] = 0.6f, nt[axis] = 0.3f;
    pad_from_nx_sixaxis(nx, nt, sdl, sdl_gyro);
    float back[3] = {-sdl[0], sdl[2], -sdl[1]}, back_turns[3] = {sdl_gyro[0] / 360, -sdl_gyro[2] / 360, sdl_gyro[1] / 360};
    for (int i = 0; i < 3; i++) CHECK(near(back[i], nx[i], 1e-6f) && near(back_turns[i], nt[i], 1e-6f));
  }
  // A flat Switch at rest is a flat remote. Held sideways with the remote's front at the left (as the D-pad
  // turns above: the stick's left is the remote's up), dipping the left side points the remote's front down,
  // which a remote reads as y < 0 (pointing up reads +1, above).
  pad_from_nx_sixaxis((float[3]){0, 0, -1}, (float[3]){0, 0, 0}, sdl, sdl_gyro);
  pad_remote_axes_front_left(sdl, 1, 1, remote);
  CHECK(near(remote[0], 0, 1e-6f) && near(remote[1], 0, 1e-6f) && near(remote[2], 1, 1e-6f));
  float lean = 0.4f;  // Left side down by `lean`: SDL's reading (the push against gravity) leans towards the right.
  pad_remote_axes_front_left((float[3]){sinf(lean), cosf(lean), 0}, 1, 1, remote);
  CHECK(near(remote[1], -sinf(lean), 1e-6f) && near(remote[2], cosf(lean), 1e-6f));
  pad_remote_axes_front_left((float[3]){sinf(lean), cosf(lean), 0}, 1, 0, remote);  // Front at the right: the old turn.
  CHECK(near(remote[1], sinf(lean), 1e-6f));
  pad_remote_axes_front_left((float[3]){0, 0, -1}, 1, 1, remote);  // Pushed towards the far side: the remote's right.
  CHECK(near(remote[0], 1, 1e-6f));
  pad_remote_axes_front_left((float[3]){0.3f, 0.2f, 0.1f}, 0, 1, remote);  // Upright: front_left changes nothing.
  float plain[3];
  pad_remote_axes((float[3]){0.3f, 0.2f, 0.1f}, 0, plain);
  for (int i = 0; i < 3; i++) CHECK(near(remote[i], plain[i], 1e-6f));

  // Roll from gravity, turned clockwise as its holder sees it.
  PadPointer pointer;
  pad_pointer_reset(&pointer);
  hold(&pointer, (float[3]){-sinf(turn), cosf(turn), 0}, (float[3]){0, 0, 0}, 0.5f, 0);
  CHECK(near(pad_roll(&pointer, 0), turn, 0.01f));
  hold(&pointer, (float[3]){0, 1, 0}, (float[3]){0, 0, 0}, 0.5f, 0);
  CHECK(near(pad_roll(&pointer, 0), 0, 0.01f));

  // Turning right by the screen's reach moves the pointer to its right side; tipping the
  // front up moves it up. SDL counts turns counter-clockwise, so right is negative.
  pad_pointer_reset(&pointer);
  hold(&pointer, (float[3]){0, 1, 0}, (float[3]){0, -20, 0}, 1, 0);
  CHECK(near(pointer.x, 1, 0.01f));
  CHECK(near(pointer.y, 0, 0.01f));
  hold(&pointer, (float[3]){0, 1, 0}, (float[3]){15, 0, 0}, 1, 0);
  CHECK(near(pointer.y, -1, 0.01f));
  pad_pointer_centre(&pointer);
  CHECK(pointer.x == 0 && pointer.y == 0);
  // Far past the edge, it stops where pointing back brings it in again soon.
  hold(&pointer, (float[3]){0, 1, 0}, (float[3]){0, 90, 0}, 2, 0);
  CHECK(near(pointer.x, -1.6f, 0.001f));
  // Held on its side, turning right is still about the way up: the controller's x.
  pad_pointer_reset(&pointer);
  hold(&pointer, (float[3]){-1, 0, 0}, (float[3]){0, 0, 0}, 0.3f, 0);
  pad_pointer_centre(&pointer);
  hold(&pointer, (float[3]){-1, 0, 0}, (float[3]){20, 0, 0}, 1, 0);
  CHECK(near(pointer.x, 1, 0.03f));

  // Drift: a gyro reading half a degree a second or so when still, with noise. After a
  // second of stillness that's taken as zero, and a minute later the pointer has moved
  // less than one percent of the screen.
  pad_pointer_reset(&pointer);
  srand(7);
  const float bias[3] = {0.5f, -0.8f, 0.3f};
  for (int second = 0; second < 62; second++) {
    if (second == 2) pad_pointer_centre(&pointer);
    for (int i = 0; i < 200; i++) {
      float gyro[3];
      for (int axis = 0; axis < 3; axis++) gyro[axis] = bias[axis] + ((float)rand() / RAND_MAX - 0.5f) * 0.6f;
      pad_pointer_update(&pointer, (float[3]){0, 1, 0}, gyro, 0.005f, 1, 0);
    }
  }
  CHECK(fabsf(pointer.x) < 0.02f);
  CHECK(fabsf(pointer.y) < 0.02f);
  CHECK(near(pointer.bias[1], -0.8f, 0.05f));
  // A real turn isn't taken for drift.
  hold(&pointer, (float[3]){0, 1, 0}, (float[3]){0, -10, 0}, 1.5f, 0);
  CHECK(near(pointer.bias[1], -0.8f, 0.05f));

  // A player's own buttons: a remote held sideways on a full controller (Kirby's preset).
  {
    PadButtonMap map;
    char why[160];
    CHECK(pad_button_map_parse("a:two, b:one, x:two, y:one, l:a, zl:b, r:shake, zr:shake", &map, why, sizeof why));
    PadInput in = {0};
    in.buttons = PAD_A;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == BUTTON_TWO);
    in.buttons = PAD_B;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == BUTTON_ONE);
    in.buttons = PAD_X | PAD_Y;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == (BUTTON_TWO | BUTTON_ONE));
    in.buttons = PAD_L | PAD_ZL;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == (BUTTON_A | BUTTON_B));
    in.buttons = PAD_R | PAD_ZR;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == 0);  // Shake only.
    CHECK(pad_shake_buttons(PAD_AS_SIDEWAYS, &map) == (PAD_R | PAD_ZR));
    in.buttons = PAD_PLUS | PAD_MINUS;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == (BUTTON_PLUS | BUTTON_MINUS));
    in.buttons = PAD_HOME;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == BUTTON_HOME);
    // The D-pad turns a quarter: right on the controller is the remote's down, which is right
    // on the screen with the remote's D-pad in the left hand.
    in.buttons = PAD_RIGHT;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == BUTTON_DOWN);
    in.buttons = PAD_LEFT;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == BUTTON_UP);
    in.buttons = PAD_UP;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == BUTTON_RIGHT);
    in.buttons = PAD_DOWN;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == BUTTON_LEFT);
    // The stick, the same way; upright it isn't the D-pad.
    in.buttons = 0;
    in.stick = pad_stick_dpad(1, 0, 0);
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == BUTTON_DOWN);
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_REMOTE, &map) == 0);
    in.stick = pad_stick_dpad(0.7f, 0.7f, 0);
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, &map) == (BUTTON_DOWN | BUTTON_RIGHT));  // Right and up: a jump right.
    // Without a map: the layout's, and R shakes only upright.
    in = (PadInput){0};
    in.buttons = PAD_X;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_SIDEWAYS, 0) == BUTTON_A);
    CHECK(pad_shake_buttons(PAD_AS_REMOTE, 0) == PAD_R && pad_shake_buttons(PAD_AS_SIDEWAYS, 0) == 0);
    CHECK(pad_shake_buttons(PAD_AS_CLASSIC, &map) == 0);
    // A map that doesn't list R keeps R's shake upright; one that lists it takes it.
    CHECK(pad_button_map_parse("a:two", &map, why, sizeof why) && pad_shake_buttons(PAD_AS_REMOTE, &map) == PAD_R);
    CHECK(pad_button_map_parse("r:c", &map, why, sizeof why) && pad_shake_buttons(PAD_AS_REMOTE, &map) == 0);
    in.buttons = PAD_R;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_REMOTE, &map) == BUTTON_NUNCHUK_C);
    // One button, two Wii buttons; unlisted buttons keep the layout.
    CHECK(pad_button_map_parse("a:one,a:two", &map, why, sizeof why));
    in.buttons = PAD_A | PAD_B;
    CHECK(pad_wii_buttons_mapped(&in, PAD_AS_REMOTE, &map) == (BUTTON_ONE | BUTTON_TWO | BUTTON_B));
    // Mistakes, and none.
    CHECK(!pad_button_map_parse("a", &map, why, sizeof why) && strstr(why, "controller:wii"));
    CHECK(!pad_button_map_parse("q:two", &map, why, sizeof why) && strstr(why, "q isn't"));
    CHECK(!pad_button_map_parse("a:three", &map, why, sizeof why) && strstr(why, "three isn't"));
    CHECK(pad_button_map_parse("none", &map, why, sizeof why) && map.from == 0);
    CHECK(pad_button_map_parse("  dpad_up:up ,", &map, why, sizeof why) && map.from == PAD_UP && map.to[14] == BUTTON_UP);
  }

  // The stick as eight directions: a table of angles, the dead zone, and the margins.
  {
    static const struct { float degrees; uint32_t want; } table[] = {
      {0, PAD_RIGHT}, {22, PAD_RIGHT}, {23, PAD_RIGHT | PAD_UP}, {45, PAD_RIGHT | PAD_UP}, {67, PAD_RIGHT | PAD_UP},
      {68, PAD_UP}, {90, PAD_UP}, {135, PAD_UP | PAD_LEFT}, {180, PAD_LEFT}, {225, PAD_LEFT | PAD_DOWN},
      {270, PAD_DOWN}, {315, PAD_DOWN | PAD_RIGHT}, {338, PAD_RIGHT}, {359, PAD_RIGHT}, {-90, PAD_DOWN},
    };
    for (size_t i = 0; i < sizeof table / sizeof *table; i++) {
      float r = table[i].degrees / 57.29578f;
      CHECK(pad_stick_dpad(cosf(r), sinf(r), 0) == table[i].want);
      CHECK(pad_stick_dpad(0.35f * cosf(r), 0.35f * sinf(r), 0) == table[i].want);  // Just past the dead zone.
    }
    CHECK(pad_stick_dpad(0, 0, 0) == 0);
    CHECK(pad_stick_dpad(0.29f, 0, 0) == 0);                    // Inside the dead zone.
    CHECK(pad_stick_dpad(0.31f, 0, 0) == PAD_RIGHT);
    CHECK(pad_stick_dpad(0.25f, 0, PAD_RIGHT) == PAD_RIGHT);     // Held: lets go only further in.
    CHECK(pad_stick_dpad(0.2f, 0, PAD_RIGHT) == 0);
    CHECK(pad_stick_dpad(0.25f, 0, 0) == 0);
    float r = 25 / 57.29578f;                                    // Just past 22.5 while right is held: stays right.
    CHECK(pad_stick_dpad(cosf(r), sinf(r), PAD_RIGHT) == PAD_RIGHT);
    r = 30 / 57.29578f;                                          // Past the margin: turns.
    CHECK(pad_stick_dpad(cosf(r), sinf(r), PAD_RIGHT) == (PAD_RIGHT | PAD_UP));
    r = 20 / 57.29578f;                                          // The diagonal held, back under 22.5: stays.
    CHECK(pad_stick_dpad(cosf(r), sinf(r), PAD_RIGHT | PAD_UP) == (PAD_RIGHT | PAD_UP));
    r = -25 / 57.29578f;                                         // Across 0 degrees: right held stays.
    CHECK(pad_stick_dpad(cosf(r), sinf(r), PAD_RIGHT) == PAD_RIGHT);
    r = 340 / 57.29578f;                                         // Down-right held near 337.5, from the other side.
    CHECK(pad_stick_dpad(cosf(r), sinf(r), PAD_DOWN | PAD_RIGHT) == (PAD_DOWN | PAD_RIGHT));
    r = 180 / 57.29578f;                                         // Far from what's held: the new way at once.
    CHECK(pad_stick_dpad(cosf(r), sinf(r), PAD_RIGHT) == PAD_LEFT);
  }

  // A stick moves the pointer as a mouse would, and stays on the screen.
  pad_pointer_reset(&pointer);
  for (int i = 0; i < 100; i++) pad_pointer_stick(&pointer, (float[2]){1, 1}, 0.01f, 1);
  CHECK(near(pointer.x, 1, 0.001f) && near(pointer.y, -1, 0.001f));
  // (boomblox-meterzones-0102) inverted axes (the settings screen): the same turn the other way, size kept.
  {
    PadPointer plain, flipped;
    pad_pointer_reset(&plain), pad_pointer_reset(&flipped);
    flipped.invert_x = 1;
    for (int i = 0; i < 40; i++) {
      pad_pointer_update(&plain, (float[3]){0, 1, 0}, (float[3]){20, 30, 0}, 0.005f, 1, 0);
      pad_pointer_update(&flipped, (float[3]){0, 1, 0}, (float[3]){20, 30, 0}, 0.005f, 1, 0);
    }
    CHECK(plain.x != 0 && fabsf(flipped.x + plain.x) < 1e-6f && fabsf(flipped.y - plain.y) < 1e-6f);
    pad_pointer_reset(&flipped);
    flipped.invert_y = 1;
    for (int i = 0; i < 40; i++) pad_pointer_update(&flipped, (float[3]){0, 1, 0}, (float[3]){20, 30, 0}, 0.005f, 1, 0);
    CHECK(plain.y != 0 && fabsf(flipped.y + plain.y) < 1e-6f && fabsf(flipped.x - plain.x) < 1e-6f);
    pad_pointer_reset(&flipped);
    CHECK(!flipped.invert_x && !flipped.invert_y);  // a reset is upright again
  }
  return finish();
}
