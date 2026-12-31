// Which output the sound goes to, and the latency that suits it. Pure decisions,
// no host calls (audio_output_mac.c asks CoreAudio), so they can be tested anywhere.
//
// HDMI, DisplayPort, AirPlay and Bluetooth outputs run on their own clock behind a
// display or radio link, so a late frame that the built-in speakers ride out is heard
// there as crackle. On those, the ring holds at least 100 ms and the device's IO
// buffer at least 1024 frames. Built-in, USB and unknown outputs are left alone.
// The same rules as the Wii U runtime's NWIIU_AUDIO_LATENCY_MS, on by default here.
//
// WII_RECOMP_AUDIO_LATENCY_MS:
//   unset, auto  as above, followed live when the default output changes.
//   auto:<ms>    as auto, with <ms> (20..200) for those outputs, never below 75.
//   <ms>         the ring holds <ms> (20..200) on every output.
//   off, 0       nothing is changed, only the route is logged (as is anything unreadable).
// WII_RECOMP_AUDIO_IO_FRAMES=<64..4096>: the IO buffer to ask for instead of 1024
// (auto, on those outputs), or on every output (<ms>).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"

typedef enum {
  ROUTE_UNKNOWN, ROUTE_BUILTIN, ROUTE_USB, ROUTE_HDMI, ROUTE_DISPLAYPORT, ROUTE_AIRPLAY, ROUTE_BLUETOOTH,
  ROUTE_THUNDERBOLT, ROUTE_PCI, ROUTE_VIRTUAL, ROUTE_AGGREGATE, ROUTE_OTHER
} RouteTransport;

typedef struct {
  int valid;
  uint32_t id;
  char name[128];
  RouteTransport transport;
  double rate;  // Hz, 0 if unknown.
  uint32_t io_frames, io_min, io_max;  // This process's IO buffer and its range, 0 if unknown.
  uint32_t latency_frames;  // Device, safety offset and stream.
} RouteDevice;

typedef enum { ROUTE_OFF, ROUTE_AUTO, ROUTE_FIXED } RouteMode;

typedef struct {
  RouteMode mode;
  uint32_t ms;  // auto: for outside links; fixed: for every output.
  uint32_t io_frames;  // 0 if not given.
} RouteConfig;

typedef struct {
  uint32_t cushion_ms;  // What the ring holds, 0 for its own choice.
  uint32_t io_frames;  // 0 to leave the device's IO buffer alone.
  int rate_note;  // The device isn't at 48 kHz.
} RoutePlan;

#define ROUTE_AUTO_MS 100u
#define ROUTE_AUTO_IO_FRAMES 1024u
#define ROUTE_MIN_MS 20u
#define ROUTE_MAX_MS 200u  // The most the ring ever aims to hold (audio.c).
#define ROUTE_REPORT_MS 10000u

#define ROUTE_CODE(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

// kAudioDeviceTransportType* without the CoreAudio headers.
static inline RouteTransport route_transport(uint32_t code) {
  switch (code) {
    case 0: return ROUTE_UNKNOWN;
    case ROUTE_CODE('b', 'l', 't', 'n'): return ROUTE_BUILTIN;
    case ROUTE_CODE('u', 's', 'b', ' '): return ROUTE_USB;
    case ROUTE_CODE('h', 'd', 'm', 'i'): return ROUTE_HDMI;
    case ROUTE_CODE('d', 'p', 'r', 't'): return ROUTE_DISPLAYPORT;
    case ROUTE_CODE('a', 'i', 'r', 'p'): return ROUTE_AIRPLAY;
    case ROUTE_CODE('b', 'l', 'u', 'e'):
    case ROUTE_CODE('b', 'l', 'e', 'a'): return ROUTE_BLUETOOTH;
    case ROUTE_CODE('t', 'h', 'u', 'n'): return ROUTE_THUNDERBOLT;
    case ROUTE_CODE('p', 'c', 'i', ' '): return ROUTE_PCI;
    case ROUTE_CODE('v', 'i', 'r', 't'): return ROUTE_VIRTUAL;
    case ROUTE_CODE('g', 'r', 'u', 'p'):
    case ROUTE_CODE('f', 'g', 'r', 'p'): return ROUTE_AGGREGATE;
    default: return ROUTE_OTHER;
  }
}

static inline const char *route_transport_name(RouteTransport transport) {
  static const char *const names[] = {"unknown", "builtin", "usb", "hdmi", "displayport", "airplay", "bluetooth",
                                      "thunderbolt", "pci", "virtual", "aggregate", "other"};
  return (unsigned)transport <= ROUTE_OTHER ? names[transport] : "unknown";
}

static inline const char *route_mode_name(RouteMode mode) {
  return mode == ROUTE_AUTO ? "auto" : mode == ROUTE_FIXED ? "fixed" : "off";
}

static inline int route_external(RouteTransport transport) {
  return transport == ROUTE_HDMI || transport == ROUTE_DISPLAYPORT || transport == ROUTE_AIRPLAY ||
         transport == ROUTE_BLUETOOTH;
}

static inline int route_number(const char *text, uint32_t *value) {
  if (!text || *text < '0' || *text > '9') return 0;
  char *end;
  unsigned long number = strtoul(text, &end, 10);
  if (*end) return 0;
  *value = number > 1000000ul ? 1000000u : (uint32_t)number;
  return 1;
}

static inline uint32_t route_clamp(uint32_t value, uint32_t low, uint32_t high) {
  return value < low ? low : value > high ? high : value;
}

static inline RouteConfig route_parse(const char *latency, const char *io_frames) {
  RouteConfig config = {ROUTE_AUTO, ROUTE_AUTO_MS, 0};
  uint32_t number;
  if (route_number(io_frames, &number) && number >= 64 && number <= 4096) config.io_frames = number;
  if (!latency || !*latency || !strcmp(latency, "auto")) return config;
  if (!strncmp(latency, "auto:", 5) && route_number(latency + 5, &number)) {
    config.ms = route_clamp(number, ROUTE_MIN_MS, ROUTE_MAX_MS);
  } else if (route_number(latency, &number) && number) {
    config.mode = ROUTE_FIXED;
    config.ms = route_clamp(number, ROUTE_MIN_MS, ROUTE_MAX_MS);
  } else {
    config.mode = ROUTE_OFF;
    config.ms = 0;
  }
  return config;
}

static inline uint32_t route_clamp_io(uint32_t frames, const RouteDevice *device) {
  if (device->io_max && device->io_max >= device->io_min) {
    frames = route_clamp(frames, device->io_min ? device->io_min : 1, device->io_max);
  }
  return frames;
}

static inline RoutePlan route_plan(const RouteConfig *config, const RouteDevice *device) {
  RoutePlan plan = {0, 0, 0};
  plan.rate_note = device->valid && device->rate > 0 && (device->rate < 47999.0 || device->rate > 48001.0);
  if (config->mode == ROUTE_OFF) return plan;
  if (config->mode == ROUTE_FIXED) {
    plan.cushion_ms = config->ms;
    if (config->io_frames && device->valid) plan.io_frames = route_clamp_io(config->io_frames, device);
  } else if (device->valid && route_external(device->transport)) {
    plan.cushion_ms = config->ms > AUDIO_CUSHION_MS ? config->ms : AUDIO_CUSHION_MS;
    if (config->io_frames) plan.io_frames = route_clamp_io(config->io_frames, device);
    else if (device->io_frames < ROUTE_AUTO_IO_FRAMES) plan.io_frames = route_clamp_io(ROUTE_AUTO_IO_FRAMES, device);
  }
  if (plan.io_frames == device->io_frames) plan.io_frames = 0;  // Already there.
  return plan;
}

static inline void route_describe(char *line, size_t size, const char *tag, RouteMode mode, const RouteDevice *device,
                                  const RoutePlan *plan, uint32_t io_after) {
  uint32_t cushion = plan->cushion_ms ? plan->cushion_ms : AUDIO_CUSHION_MS;
  if (!device->valid) {
    snprintf(line, size, "AUDIO-ROUTE %s device=? mode=%s cushion_ms=%u", tag, route_mode_name(mode), cushion);
    return;
  }
  snprintf(line, size,
           "AUDIO-ROUTE %s device=\"%s\" transport=%s rate=%.0f io_frames=%u->%u (range %u..%u) "
           "device_latency_ms=%.1f mode=%s cushion_ms=%u",
           tag, device->name, route_transport_name(device->transport), device->rate, device->io_frames, io_after,
           device->io_min, device->io_max, device->latency_frames * 1000.0 / (device->rate > 0 ? device->rate : 48000.0),
           route_mode_name(mode), cushion);
}

// What has been said about the ring running dry.
typedef struct {
  uint32_t times, silence;
  uint64_t at_ms;
} RouteReport;

// Writes an AUDIO-UNDERRUN line if the ring ran dry since the last one and that was
// ROUTE_REPORT_MS ago (or `at_once`, or there was none). Returns whether it did.
static inline int route_underrun_line(RouteReport *report, uint32_t times, uint32_t silence, uint64_t now_ms,
                                      int at_once, const char *route, char *line, size_t size) {
  if (times == report->times) return 0;
  if (!at_once && report->at_ms && now_ms - report->at_ms < ROUTE_REPORT_MS) return 0;
  snprintf(line, size, "AUDIO-UNDERRUN total=%u (+%u) silence_ms=%.1f (+%.1f) route=%s", times, times - report->times,
           silence * 1000.0 / AUDIO_SAMPLE_RATE, (uint32_t)(silence - report->silence) * 1000.0 / AUDIO_SAMPLE_RATE,
           route);
  report->times = times;
  report->silence = silence;
  report->at_ms = now_ms;
  return 1;
}
