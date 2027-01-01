// The output route (audio_route.h), the ring's cushion (audio.c) and, on a Mac, the two
// wired together (audio_output_mac.c) with made-up devices.
#include "../../recomp/runtime/audio.c"
#ifdef __APPLE__
#include "../../recomp/runtime/audio_output_mac.c"
#else
#include "../../recomp/runtime/audio_route.h"
int audio_output_open(void) { return 1; }
#endif
#include <unistd.h>

#include "../harness.h"

uint64_t time_base(void) { return 0; }
uint32_t hw_peek(uint32_t address, int bytes) { return 0x40; }
void audio_dma_interrupt(void) {}
int audio_dma_interrupt_unanswered(void) { return 0; }
void gap_hit(const char *id, uint32_t detail) {}
void dsp_finish_work(void) {}  // audio.c calls it where the mix has a worker of its own.
uint32_t hw_read(uint32_t address, int bytes) { return 0; }
void hw_write(uint32_t address, uint32_t value, int bytes) {}

static RouteDevice device(RouteTransport transport) {
  RouteDevice d = {1, 77, "Fake TV", transport, 48000, 512, 14, 4096, 480};
  return d;
}

static void reset_ring(void) {
  atomic_store(&written, 0);
  atomic_store(&played, 0);
  atomic_store(&cushion, START_TARGET_SAMPLES);
  atomic_store(&dry_total, 0);
  atomic_store(&silence_total, 0);
  target = cushion_taken = START_TARGET_SAMPLES;
  rises[0] = rises[1] = 0;
  refilling = 1;
  sound_began = 0;
}

static void test_decisions(void) {
  CHECK_EQ(route_transport(ROUTE_CODE('h', 'd', 'm', 'i')), ROUTE_HDMI);
  CHECK_EQ(route_transport(ROUTE_CODE('d', 'p', 'r', 't')), ROUTE_DISPLAYPORT);
  CHECK_EQ(route_transport(ROUTE_CODE('a', 'i', 'r', 'p')), ROUTE_AIRPLAY);
  CHECK_EQ(route_transport(ROUTE_CODE('b', 'l', 'u', 'e')), ROUTE_BLUETOOTH);
  CHECK_EQ(route_transport(ROUTE_CODE('b', 'l', 'e', 'a')), ROUTE_BLUETOOTH);
  CHECK_EQ(route_transport(ROUTE_CODE('b', 'l', 't', 'n')), ROUTE_BUILTIN);
  CHECK_EQ(route_transport(ROUTE_CODE('u', 's', 'b', ' ')), ROUTE_USB);
  CHECK_EQ(route_transport(ROUTE_CODE('g', 'r', 'u', 'p')), ROUTE_AGGREGATE);
  CHECK_EQ(route_transport(ROUTE_CODE('f', 'g', 'r', 'p')), ROUTE_AGGREGATE);
  CHECK_EQ(route_transport(0), ROUTE_UNKNOWN);
  CHECK_EQ(route_transport(ROUTE_CODE('z', 'z', 'z', 'z')), ROUTE_OTHER);
  CHECK(!strcmp(route_transport_name(ROUTE_HDMI), "hdmi") && !strcmp(route_transport_name(ROUTE_OTHER), "other"));
  for (int t = ROUTE_UNKNOWN; t <= ROUTE_OTHER; t++) {
    CHECK_EQ(route_external(t), t == ROUTE_HDMI || t == ROUTE_DISPLAYPORT || t == ROUTE_AIRPLAY || t == ROUTE_BLUETOOTH);
  }

  RouteConfig c = route_parse(0, 0);
  CHECK(c.mode == ROUTE_AUTO && c.ms == 100 && !c.io_frames);  // On by default.
  CHECK_EQ(route_parse("", 0).mode, ROUTE_AUTO);
  CHECK_EQ(route_parse("auto", 0).mode, ROUTE_AUTO);
  CHECK_EQ(route_parse("off", 0).mode, ROUTE_OFF);
  CHECK_EQ(route_parse("0", 0).mode, ROUTE_OFF);
  CHECK_EQ(route_parse("12ms", 0).mode, ROUTE_OFF);
  CHECK_EQ(route_parse("-5", 0).mode, ROUTE_OFF);
  CHECK_EQ(route_parse("auto:", 0).mode, ROUTE_OFF);
  c = route_parse("auto:160", 0);
  CHECK(c.mode == ROUTE_AUTO && c.ms == 160);
  CHECK_EQ(route_parse("auto:5", 0).ms, 20);
  CHECK_EQ(route_parse("auto:900", 0).ms, 200);
  c = route_parse("80", 0);
  CHECK(c.mode == ROUTE_FIXED && c.ms == 80);
  CHECK_EQ(route_parse("9", 0).ms, 20);
  CHECK_EQ(route_parse("900", 0).ms, 200);
  CHECK_EQ(route_parse(0, "64").io_frames, 64);
  CHECK_EQ(route_parse(0, "4096").io_frames, 4096);
  CHECK_EQ(route_parse(0, "63").io_frames, 0);
  CHECK_EQ(route_parse(0, "4097").io_frames, 0);
  CHECK_EQ(route_parse(0, "1k").io_frames, 0);

  RouteConfig automatic = route_parse(0, 0), off = route_parse("off", "2048");
  RouteDevice d = device(ROUTE_HDMI);
  RoutePlan p = route_plan(&automatic, &d);
  CHECK(p.cushion_ms == 100 && p.io_frames == 1024 && !p.rate_note);
  p = route_plan(&off, &d);
  CHECK(p.cushion_ms == 0 && p.io_frames == 0);
  for (int t = ROUTE_UNKNOWN; t <= ROUTE_OTHER; t++) {
    d = device(t);
    p = route_plan(&automatic, &d);
    CHECK_EQ(p.cushion_ms, route_external(t) ? 100 : 0);
    CHECK_EQ(p.io_frames, route_external(t) ? 1024 : 0);
  }
  d = device(ROUTE_HDMI);
  c = route_parse("auto:40", 0);
  CHECK_EQ(route_plan(&c, &d).cushion_ms, 75);  // Never below the ring's own.
  d.io_frames = 2048;
  CHECK_EQ(route_plan(&automatic, &d).io_frames, 0);  // Never lowered.
  d.io_frames = 1024;
  CHECK_EQ(route_plan(&automatic, &d).io_frames, 0);
  d.io_frames = 512;
  d.io_max = 768;
  CHECK_EQ(route_plan(&automatic, &d).io_frames, 768);
  d = device(ROUTE_HDMI);
  c = route_parse(0, "256");
  CHECK_EQ(route_plan(&c, &d).io_frames, 256);
  c = route_parse(0, "512");
  CHECK_EQ(route_plan(&c, &d).io_frames, 0);
  d = device(ROUTE_BUILTIN);
  c = route_parse(0, "2048");
  CHECK_EQ(route_plan(&c, &d).io_frames, 0);
  c = route_parse("120", "2048");
  p = route_plan(&c, &d);
  CHECK(p.cushion_ms == 120 && p.io_frames == 2048);
  d.valid = 0;
  p = route_plan(&automatic, &d);
  CHECK(p.cushion_ms == 0 && p.io_frames == 0 && !p.rate_note);
  d = device(ROUTE_HDMI);
  d.rate = 44100;
  CHECK(route_plan(&automatic, &d).rate_note && route_plan(&off, &d).rate_note);
  d.rate = 0;
  CHECK(!route_plan(&automatic, &d).rate_note);

  char line[512];
  d = device(ROUTE_HDMI);
  p = route_plan(&automatic, &d);
  route_describe(line, sizeof line, "open", ROUTE_AUTO, &d, &p, 1024);
  CHECK(!strcmp(line, "AUDIO-ROUTE open device=\"Fake TV\" transport=hdmi rate=48000 io_frames=512->1024 (range 14..4096) "
                      "device_latency_ms=10.0 mode=auto cushion_ms=100"));
  d.valid = 0;
  p = route_plan(&automatic, &d);
  route_describe(line, sizeof line, "change", ROUTE_AUTO, &d, &p, 0);
  CHECK(!strcmp(line, "AUDIO-ROUTE change device=? mode=auto cushion_ms=75"));

  RouteReport report = {0, 0, 0};
  CHECK(!route_underrun_line(&report, 0, 0, 1000, 0, "hdmi", line, sizeof line));
  CHECK(route_underrun_line(&report, 1, 320, 1000, 0, "hdmi", line, sizeof line));
  CHECK(!strcmp(line, "AUDIO-UNDERRUN total=1 (+1) silence_ms=10.0 (+10.0) route=hdmi"));
  CHECK(!route_underrun_line(&report, 2, 640, 10999, 0, "hdmi", line, sizeof line));
  CHECK(route_underrun_line(&report, 3, 960, 11000, 0, "hdmi", line, sizeof line));
  CHECK(!strcmp(line, "AUDIO-UNDERRUN total=3 (+2) silence_ms=30.0 (+20.0) route=hdmi"));
  CHECK(route_underrun_line(&report, 4, 1280, 11001, 1, "builtin", line, sizeof line));
}

static void fill_ring(uint32_t samples) {
  static int16_t block[800 * AUDIO_CHANNELS];
  while (samples) {
    uint32_t n = samples < 800 ? samples : 800;
    push_samples(block, n);
    samples -= n;
  }
}

static uint32_t waiting_now(void) { return atomic_load(&written) - atomic_load(&played); }

static void test_cushion(void) {
  static int16_t out[4096 * AUDIO_CHANNELS];
  uint32_t times, silence;
  reset_ring();
  fill_ring(2400);
  audio_pull(out, 100);
  CHECK(!refilling && target == 2400);  // As before: 75 ms.
  audio_set_cushion_ms(100);
  audio_pull(out, 100);
  CHECK_EQ(target, 3200);
  CHECK(refilling);  // One gap, to fill up.
  CHECK_EQ(waiting_now(), 2300);
  fill_ring(900);
  audio_pull(out, 100);
  CHECK(!refilling);
  audio_dry_totals(&times, &silence);
  CHECK(times == 0 && silence == 100);  // The gap is counted as silence, not as running dry.
  fill_ring(1000);
  CHECK_EQ(waiting_now(), 4100);
  audio_set_cushion_ms(0);  // Back to the speakers: the surplus goes at once.
  audio_pull(out, 100);
  CHECK(!refilling && target == 2400);
  CHECK_EQ(waiting_now(), 2300);
  // Running dry raises the target, for the kind of output it ran dry on only.
  audio_set_cushion_ms(100);
  fill_ring(900);
  audio_pull(out, 100);
  CHECK(!refilling && target == 3200);
  audio_pull(out, 4096);
  CHECK(target == 4000 && rises[1] == 1 && rises[0] == 0);
  audio_dry_totals(&times, &silence);
  CHECK(times == 1 && silence > 100);
  audio_set_cushion_ms(0);
  audio_pull(out, 100);
  CHECK_EQ(target, 2400);  // The speakers are as they were.
  audio_set_cushion_ms(100);
  audio_pull(out, 100);
  CHECK_EQ(target, 4000);  // And the outside link remembers.
  audio_set_cushion_ms(0);
  audio_pull(out, 100);
  CHECK_EQ(target, 2400);
  fill_ring(2400);
  audio_pull(out, 100);
  audio_pull(out, 4096);
  CHECK(target == 3200 && rises[0] == 1);
  audio_set_cushion_ms(100);
  audio_pull(out, 100);
  CHECK_EQ(target, 4000);
  audio_set_cushion_ms(0);
  audio_pull(out, 100);
  CHECK_EQ(target, 3200);
  audio_set_cushion_ms(9000);
  audio_pull(out, 100);
  CHECK_EQ(target, 6400);  // 200 ms is the most.
  // The output shrinks while the ring is filling up, with more in it than the new target.
  reset_ring();
  audio_set_cushion_ms(200);
  fill_ring(6000);
  audio_pull(out, 100);
  CHECK(refilling);
  audio_set_cushion_ms(0);
  audio_pull(out, 100);
  CHECK(!refilling && waiting_now() == 2300);
  // It grows with more in the ring than it asks for: no gap, and the excess goes.
  fill_ring(5000);
  audio_set_cushion_ms(100);
  audio_pull(out, 100);
  CHECK(!refilling && target == 3200 && waiting_now() == 3100);
  // Running dry again and again: the same steps as ever, ending at the most.
  reset_ring();
  for (int i = 0; i < 7; i++) {
    fill_ring(target);
    audio_pull(out, 100);
    while (!refilling) audio_pull(out, 4096);
  }
  CHECK(target == 6400 && rises[0] == 5);
  reset_ring();
  audio_set_cushion_ms(180);
  for (int i = 0; i < 3; i++) {
    fill_ring(target);
    audio_pull(out, 100);
    while (!refilling) audio_pull(out, 4096);
  }
  CHECK_EQ(target, 6400);
}

// A made-up output: the game makes 32 kHz sound on the host's clock and every two
// seconds is `late_ms` late, then catches up; the device runs `ppm` fast or slow and
// asks for `pull` samples at a time. Returns how often the ring ran dry.
static uint32_t late_frames(uint32_t cushion_ms, double ppm, uint32_t pull, int late_ms) {
  static int16_t out[4096 * AUDIO_CHANNELS];
  reset_ring();
  audio_set_cushion_ms(cushion_ms);
  double made = 0, pulled = 0, held_until = 0, next_late = 2000;
  for (double ms = 0; ms < 60000; ms += 0.25) {
    if (ms >= next_late) {
      held_until = ms + late_ms;
      next_late += 2000;
    }
    if (ms >= held_until) {
      double due = ms * 32 - made;
      if (due >= 8) {
        fill_ring((uint32_t)due);
        made += (uint32_t)due;
      }
    }
    if (ms * 32 * (1 + ppm * 1e-6) - pulled >= pull) {
      audio_pull(out, pull);
      pulled += pull;
    }
  }
  uint32_t times, silence;
  audio_dry_totals(&times, &silence);
  return times;
}

static void test_drift(void) {
  // A clean clock 300 ppm off either way is held at both cushions.
  CHECK_EQ(late_frames(0, 300, 683, 0), 0);
  CHECK_EQ(late_frames(100, -300, 683, 0), 0);
  // A frame late by more than the speakers' cushion holds starves it; 100 ms rides it out.
  uint32_t speakers = late_frames(0, 300, 683, 70), tv = late_frames(100, 300, 683, 70);
  printf("made-up output, 70 ms late frame every 2 s: ran dry %u times at 75 ms, %u at 100 ms\n", speakers, tv);
  CHECK(speakers > 0);
  CHECK_EQ(tv, 0);
  CHECK_EQ(late_frames(100, -300, 683, 70), 0);
  CHECK_EQ(late_frames(100, 300, 1366, 50), 0);
}

#ifdef __APPLE__
static RouteDevice fake;
static uint32_t io_asked, io_answers = 1;
static void fake_probe(RouteDevice *d) { *d = fake; }
static uint32_t fake_set_io(uint32_t id, uint32_t frames) {
  io_asked = frames;
  if (!io_answers) return 0;
  fake.io_frames = frames;
  return frames;
}

// The wiring: a change of output reaches the ring and the device.
static void test_wiring(void) {
  probe_device = fake_probe;
  set_io_frames = fake_set_io;
  reset_ring();
  config = route_parse(0, 0);
  fake = device(ROUTE_BUILTIN);
  fake.id = 0;  // No listener on a made-up device.
  apply_route("open");
  CHECK_EQ(atomic_load(&cushion), 2400);
  CHECK_EQ(io_asked, 0);
  CHECK_EQ(check_in, 5);
  fake = device(ROUTE_HDMI);
  fake.id = 0;
  route_changed(0);
  CHECK_EQ(atomic_load(&cushion), 3200);
  CHECK_EQ(io_asked, 1024);
  for (int i = 0; i < 5; i++) route_tick();
  CHECK_EQ(check_in, 0);
  fake = device(ROUTE_BUILTIN);
  fake.id = 0;
  route_changed(0);
  CHECK_EQ(atomic_load(&cushion), 2400);
  // What ran dry is said under the route it ran dry on, before the next one is applied.
  atomic_store(&dry_total, 2);
  fake = device(ROUTE_HDMI);
  fake.id = 0;
  io_answers = 0;
  route_changed(0);
  CHECK_EQ(dry_report.times, 2);
  CHECK_EQ(atomic_load(&cushion), 3200);
  atomic_store(&overloads, 3);
  route_tick();
  CHECK_EQ(overloads_said, 3);
  atomic_store(&overloads, 4);
  route_tick();
  CHECK_EQ(overloads_said, 3);  // At most every ten seconds.
  // A buffer put back by the device is asked for once more.
  io_answers = 1;
  fake = device(ROUTE_HDMI);
  fake.id = 0;
  route_changed(0);
  fake.io_frames = 512;
  io_asked = 0;
  for (int i = 0; i < 5; i++) route_tick();
  CHECK_EQ(io_asked, 1024);
  // CoreAudio's own notice reaches the queue.
  route_queue = dispatch_queue_create("test", 0);
  fake = device(ROUTE_BUILTIN);
  fake.id = 0;
  on_default_output(0, 0, 0, 0);
  dispatch_sync_f(route_queue, 0, nothing);
  CHECK_EQ(atomic_load(&cushion), 2400);
  dispatch_release(route_queue);
  // Every code asked of this Mac's real device is sane, whatever it is, if there is one.
  RouteDevice real;
  probe_default(&real);
  CHECK(!real.valid || (real.io_min <= real.io_max && real.rate >= 0 && real.rate < 1e6 && real.name[0]));
  probe_device = probe_default;
  set_io_frames = write_io;
}

// With "open": the real device, as the console opens it, playing the silence of an empty ring.
static void open_for_real(void) {
  reset_ring();
  CHECK(audio_output_open());
  CHECK(listening);
  for (int i = 0; i < 70; i++) {  // Silence, which the unit must take.
    fill_ring(3200);
    usleep(100000);
  }
  CHECK(atomic_load(&played) > 100000);
}
#endif

int main(int argc, char **argv) {
  test_decisions();
  test_cushion();
  test_drift();
#ifdef __APPLE__
  test_wiring();
  if (argc > 1) open_for_real();
#endif
  return finish();
}
