// Sound output on the Mac, through the system's default device. CoreAudio converts
// from the game's sample rate and calls back on a thread of its own. The device's
// transport decides the latency (audio_route.h), again whenever the default changes.
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "audio.h"
#include "audio_route.h"

#define MOST_FRAMES_PER_CALL 4096u  // The largest IO buffer that can be asked for.
#define CHECK_SECONDS 5

static const AudioObjectPropertyAddress default_output = {kAudioHardwarePropertyDefaultOutputDevice,
                                                          kAudioObjectPropertyScopeGlobal,
                                                          kAudioObjectPropertyElementMain};
static const AudioObjectPropertyAddress overload_address = {kAudioDeviceProcessorOverload,
                                                            kAudioObjectPropertyScopeGlobal,
                                                            kAudioObjectPropertyElementMain};

// Everything below is the route queue's, once audio_output_open has set it going.
static dispatch_queue_t route_queue;
static RouteConfig config;
static RouteDevice route;  // The device last planned for.
static RouteReport dry_report;
static AudioObjectID overload_watched;
static uint32_t overloads_said;
static uint64_t overload_said_ms;
static int check_in;  // Seconds until the IO buffer is read back, 0 when done.
static uint32_t io_planned;  // What was asked of it, 0 if nothing.
static int listening;  // Changes of the default output are heard.
static _Atomic uint32_t overloads;

static int property(AudioObjectID object, AudioObjectPropertySelector selector, AudioObjectPropertyScope scope,
                    void *value, UInt32 size) {
  AudioObjectPropertyAddress address = {selector, scope, kAudioObjectPropertyElementMain};
  UInt32 got = size;
  return !AudioObjectGetPropertyData(object, &address, 0, 0, &got, value) && got == size;
}

static void probe_default(RouteDevice *device) {
  *device = (RouteDevice){0};
  AudioDeviceID id = kAudioObjectUnknown;
  if (!property(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal,
                &id, sizeof id) || id == kAudioObjectUnknown) {
    return;
  }
  device->valid = 1;
  device->id = id;
  CFStringRef name = 0;
  if (!property(id, kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, &name, sizeof name) || !name ||
      !CFStringGetCString(name, device->name, sizeof device->name, kCFStringEncodingUTF8)) {
    snprintf(device->name, sizeof device->name, "?");
  }
  if (name) CFRelease(name);
  for (char *c = device->name; *c; c++) {
    if (*c == '"') *c = '\'';  // The log line quotes it.
  }
  UInt32 transport = 0, frames = 0, latency = 0, safety = 0;
  if (property(id, kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, &transport, sizeof transport)) {
    device->transport = route_transport(transport);
  }
  Float64 rate = 0;
  if (property(id, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, &rate, sizeof rate)) {
    device->rate = rate;
  }
  if (property(id, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, &frames, sizeof frames)) {
    device->io_frames = frames;
  }
  AudioValueRange range = {0, 0};
  if (property(id, kAudioDevicePropertyBufferFrameSizeRange, kAudioObjectPropertyScopeGlobal, &range, sizeof range)) {
    device->io_min = (uint32_t)range.mMinimum;
    device->io_max = (uint32_t)range.mMaximum;
  }
  property(id, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput, &latency, sizeof latency);
  property(id, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput, &safety, sizeof safety);
  device->latency_frames = latency + safety;
  AudioObjectPropertyAddress streams_address = {kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput,
                                                kAudioObjectPropertyElementMain};
  AudioStreamID streams[16];
  UInt32 size = sizeof streams, stream_latency = 0;
  if (!AudioObjectGetPropertyData(id, &streams_address, 0, 0, &size, streams) && size >= sizeof streams[0] &&
      property(streams[0], kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal, &stream_latency,
               sizeof stream_latency)) {
    device->latency_frames += stream_latency;
  }
}

// This process's IO buffer on the device. Returns what it reads back, 0 if refused.
static uint32_t write_io(uint32_t id, uint32_t frames) {
  AudioObjectPropertyAddress address = {kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal,
                                        kAudioObjectPropertyElementMain};
  UInt32 value = frames, after = 0;
  if (AudioObjectSetPropertyData(id, &address, 0, 0, sizeof value, &value)) return 0;
  return property(id, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, &after, sizeof after)
             ? after
             : 0;
}

// The host calls, which the tests replace with a made-up device.
static void (*probe_device)(RouteDevice *) = probe_default;
static uint32_t (*set_io_frames)(uint32_t, uint32_t) = write_io;

static uint64_t now_ms(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000u; }

// Missed IO deadlines on the device, which the ring can't see.
static OSStatus on_overload(AudioObjectID object, UInt32 count, const AudioObjectPropertyAddress *addresses,
                            void *context) {
  (void)object; (void)count; (void)addresses; (void)context;
  atomic_fetch_add_explicit(&overloads, 1, memory_order_relaxed);
  return noErr;
}

static void watch_overloads(AudioObjectID id) {
  if (id == overload_watched) return;
  if (overload_watched) AudioObjectRemovePropertyListener(overload_watched, &overload_address, on_overload, 0);
  overload_watched = 0;
  if (id && !AudioObjectAddPropertyListener(id, &overload_address, on_overload, 0)) overload_watched = id;
}

static void say_underruns(int at_once) {
  uint32_t times, silence;
  char line[256];
  audio_dry_totals(&times, &silence);
  if (route_underrun_line(&dry_report, times, silence, now_ms(), at_once,
                          route_transport_name(route.transport), line, sizeof line)) {
    fprintf(stderr, "%s\n", line);
  }
}

static void apply_route(const char *tag) {
  probe_device(&route);
  RoutePlan plan = route_plan(&config, &route);
  uint32_t io_after = route.io_frames, got = 0;
  if (plan.io_frames && route.valid) {
    got = set_io_frames(route.id, plan.io_frames);
    if (got) io_after = got;
  }
  audio_set_cushion_ms(plan.cushion_ms);
  watch_overloads(route.valid ? route.id : 0);
  check_in = route.valid ? CHECK_SECONDS : 0;
  io_planned = plan.io_frames;
  char line[512];
  route_describe(line, sizeof line, tag, config.mode, &route, &plan, io_after);
  fprintf(stderr, "%s%s\n", line, plan.io_frames && !got ? " io_set=failed" : "");
  if (plan.rate_note) {
    fprintf(stderr, "AUDIO-ROUTE note: the device runs at %.0f Hz, so macOS resamples. If it crackles: "
                    "Audio MIDI Setup > this device > Format 48,000 Hz\n", route.rate);
  }
}

static void route_changed(void *context) {
  (void)context;
  say_underruns(1);  // What ran dry so far was on the old route.
  apply_route("change");
}

static void route_tick(void) {
  say_underruns(0);
  uint32_t count = atomic_load_explicit(&overloads, memory_order_relaxed);
  if (count != overloads_said && (!overload_said_ms || now_ms() - overload_said_ms >= ROUTE_REPORT_MS)) {
    fprintf(stderr, "AUDIO-OVERLOAD total=%u (+%u) route=%s\n", count, count - overloads_said,
            route_transport_name(route.transport));
    overloads_said = count;
    overload_said_ms = now_ms();
  }
  if (check_in && !--check_in) {  // The device may have taken the IO buffer late, or not at all.
    RouteDevice device;
    probe_device(&device);
    if (device.valid) {
      fprintf(stderr, "AUDIO-ROUTE check device=\"%s\" transport=%s io_frames=%u asked=%u overloads=%u\n", device.name,
              route_transport_name(device.transport), device.io_frames, io_planned, count);
      // Starting the unit on a new device may have put the buffer back: ask once more.
      if (device.id == route.id && device.io_frames < io_planned) set_io_frames(device.id, io_planned);
    }
  }
}

static void every_second(void *context) {
  route_tick();
  dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), route_queue, context, every_second);
}

static OSStatus on_default_output(AudioObjectID object, UInt32 count, const AudioObjectPropertyAddress *addresses,
                                  void *context) {
  (void)object; (void)count; (void)addresses; (void)context;
  dispatch_async_f(route_queue, 0, route_changed);
  return noErr;
}

static OSStatus fill(void *context, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus,
                     UInt32 samples, AudioBufferList *buffers) {
  (void)context; (void)flags; (void)time; (void)bus;
  audio_pull(buffers->mBuffers[0].mData, samples);
  return noErr;
}

static void open_route(void *context) {
  (void)context;
  apply_route("open");
}

static void nothing(void *context) { (void)context; }  // Waits for what's queued.

int audio_output_open(void) {
  AudioComponentDescription wanted = {kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput,
                                      kAudioUnitManufacturer_Apple, 0, 0};
  AudioComponent component = AudioComponentFindNext(0, &wanted);
  AudioUnit unit;
  if (!component || AudioComponentInstanceNew(component, &unit)) return 0;
  AudioStreamBasicDescription format = {
      .mSampleRate = AUDIO_SAMPLE_RATE,
      .mFormatID = kAudioFormatLinearPCM,
      .mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked,
      .mFramesPerPacket = 1,
      .mChannelsPerFrame = AUDIO_CHANNELS,
      .mBitsPerChannel = 16,
      .mBytesPerFrame = AUDIO_CHANNELS * sizeof(int16_t),
      .mBytesPerPacket = AUDIO_CHANNELS * sizeof(int16_t),
  };
  AURenderCallbackStruct callback = {fill, 0};
  config = route_parse(getenv("WII_RECOMP_AUDIO_LATENCY_MS"), getenv("WII_RECOMP_AUDIO_IO_FRAMES"));
  // A larger IO buffer than the unit expects would fail every render, so allow for it.
  UInt32 most = MOST_FRAMES_PER_CALL;
  if (config.mode != ROUTE_OFF &&
      AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &most,
                           sizeof most)) {
    config.mode = ROUTE_OFF;
  }
  if (AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, sizeof format) ||
      AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback,
                           sizeof callback) ||
      AudioUnitInitialize(unit)) {
    return 0;
  }
  // The route is set up before the unit starts, so the device starts with its IO buffer.
  // A change from here on is heard, and waits its turn behind the opening.
  route_queue = dispatch_queue_create("wii-recomp.audio-route", 0);
  dispatch_async_f(route_queue, 0, open_route);
  listening = !AudioObjectAddPropertyListener(kAudioObjectSystemObject, &default_output, on_default_output, 0);
  if (!listening) fprintf(stderr, "AUDIO-ROUTE note: changes of output won't be followed\n");
  dispatch_sync_f(route_queue, 0, nothing);
  if (AudioOutputUnitStart(unit)) return 0;
  dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), route_queue, 0, every_second);
  return 1;
}
