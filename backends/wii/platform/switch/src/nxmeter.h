// SPDX-License-Identifier: MPL-2.0
// nxmeter: [motion] throw = meter (swing.h) for the Switch's controllers, one per player (boomblox-nxmeter-1231). The
// Mac's pads.c runs the same steps in its pass_to_player; the Switch reads its controllers through libnx (nx_pads.c), so
// those steps live here, C99, no libnx, tested on the host (test/c/test_nxmeter.c).
//
// Holding throw_button (r) runs the meter and holds throw_hold (a) on the remote; letting go swings the remote
// (input_swing) at the strength the marker was on. The throw button is then nothing else: not one of the remote's
// buttons and no shake. The bar and the first-time hint ("Hold R / to throw") are drawn by hud.c at the copy to the
// screen, through the backend's fill (gx_deko.c: scissored clears). A Classic Controller has no meter.
//
// Per poll, for each player with a controller: nxmeter_poll (it gives the remote's buttons), then once a poll, after
// every player, throw_meter_hint_tick. A controller gone: nxmeter_leave, so its bar does not stay up.
#pragma once
#include <stdint.h>
#include <stdio.h>

#include "../../../recomp/runtime/controllers.h"

#ifndef NXMETER_LOG
#define NXMETER_LOG(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#endif

typedef struct {
  ThrowMeter meter;
  uint32_t last_wii;  // the remote's buttons at the last poll: a fresh press of throw_hold brings the hint back
} NxMeter;

// The controller button that runs the meter for this layout (PAD_*), 0 when there is none.
static inline uint32_t nxmeter_throw_button(const MotionSettings *motion, PadLayout layout) {
  if (!motion || motion->throw_mode != THROW_METER || layout == PAD_AS_CLASSIC) return 0;
  return pad_button_named(motion->throw_button);
}

// One poll of a player's controller: the remote's buttons from `state` through the player's map, with the meter run by
// the throw button (`seconds` since the last poll). *throw_button (may be null) gets the button the meter took this poll,
// so the caller keeps it from shaking the remote.
static inline uint32_t nxmeter_poll(NxMeter *m, int player, const MotionSettings *motion, const PadInput *state,
                                    PadLayout layout, const PadButtonMap *map, float seconds, uint32_t *throw_button) {
  uint32_t button = nxmeter_throw_button(motion, layout);
  if (throw_button) *throw_button = button;
  PadInput mapped = *state;
  mapped.buttons &= ~button;
  if (button == PAD_ZL) mapped.triggers[0] = 0;
  if (button == PAD_ZR) mapped.triggers[1] = 0;
  uint32_t wii = pad_wii_buttons_mapped(&mapped, layout, map);
  if (button) {
    float peak_g;
    int down = (state->buttons & button) != 0 && (m->meter.held || !input_swinging(player));
    if (throw_meter_step(&m->meter, motion, down, seconds, &peak_g)) {
      static float swing[SWING_SAMPLES_MOST][3];  // the controllers' thread only
      int release, count = throw_swing(motion, peak_g, swing, SWING_SAMPLES_MOST, &release);
      input_swing(player, (const float (*)[3])swing, count, release, motion->throw_hold);
      NXMETER_LOG("controllers: player %d throws with the meter at %.2f, strength %.2f, a %.1f g swing", player + 1,
                  (double)m->meter.position, (double)m->meter.strength, (double)peak_g);
    }
    throw_meter_offer(motion->throw_button, (wii & ~m->last_wii & motion->throw_hold) != 0);
    m->last_wii = wii;
    if (m->meter.held) wii |= motion->throw_hold;
    throw_meter_publish(player, &m->meter, motion->meter_curve);
  } else if (m->meter.held || m->meter.shown_for > 0) {
    m->meter = (ThrowMeter){0};  // no meter any more (a Classic Controller plugged in): none shows
    m->last_wii = 0;
    throw_meter_publish(player, &m->meter, motion ? motion->meter_curve : 1);
  }
  return wii;
}

// The player's controller is gone (or blocked by the controller applet): its meter stops and its bar goes.
static inline void nxmeter_leave(NxMeter *m, int player) {
  m->meter = (ThrowMeter){0};
  m->last_wii = 0;
  throw_meter_publish(player, &m->meter, 1);
}

// The join line, as pads.c logs it, when the meter is on.
static inline void nxmeter_join_log(int player, const MotionSettings *motion) {
  if (motion && motion->throw_mode == THROW_METER)
    NXMETER_LOG("controllers: player %d throws with the meter: hold %s, let go at the strength wanted", player + 1,
                motion->throw_button);
}
