// macyoshi-tvaudio (12-30): CoreAudio side of runtime/audio_route.h (APPLE builds only). Probe the default output
// device, set this process's HAL IO buffer on it, and count default-output changes. Kept out of the headers so the
// CoreAudio / MacTypes names never reach the renderer TU.
#include "runtime/audio_route.h"

#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>

#include <mutex>
#include <vector>

namespace nwii::runtime::audioroute {
namespace {

template <typename T>
bool get(AudioObjectID obj, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope, T& out) {
    const AudioObjectPropertyAddress addr{sel, scope, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(T);
    return AudioObjectGetPropertyData(obj, &addr, 0, nullptr, &size, &out) == noErr && size == sizeof(T);
}

std::string device_name(AudioDeviceID dev) {
    CFStringRef name = nullptr;
    if (!get(dev, kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, name) || name == nullptr) return "?";
    char buf[256] = {};
    if (!CFStringGetCString(name, buf, sizeof buf, kCFStringEncodingUTF8)) std::snprintf(buf, sizeof buf, "?");
    CFRelease(name);
    for (char* c = buf; *c; ++c) {
        if (*c == '"') *c = '\'';  // keep the log line's quoting intact
    }
    return buf;
}

uint32_t first_stream_latency(AudioDeviceID dev) {
    const AudioObjectPropertyAddress addr{kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput,
                                          kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(dev, &addr, 0, nullptr, &size) != noErr || size < sizeof(AudioStreamID)) return 0;
    std::vector<AudioStreamID> streams(size / sizeof(AudioStreamID));
    if (AudioObjectGetPropertyData(dev, &addr, 0, nullptr, &size, streams.data()) != noErr) return 0;
    UInt32 latency = 0;
    return get(streams[0], kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal, latency) ? latency : 0;
}

OSStatus on_default_output(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void*) {
    default_output_generation().fetch_add(1, std::memory_order_release);
    return noErr;
}

OSStatus on_overload(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void*) {
    overload_count().fetch_add(1, std::memory_order_relaxed);
    return noErr;
}

constexpr AudioObjectPropertyAddress kOverloadAddr{kAudioDeviceProcessorOverload, kAudioObjectPropertyScopeGlobal,
                                                   kAudioObjectPropertyElementMain};

}  // namespace

std::atomic<uint32_t>& overload_count() {
    static std::atomic<uint32_t> n{0};
    return n;
}

void watch_overloads(uint32_t device_id) {
    static std::mutex mu;
    static AudioObjectID watched = kAudioObjectUnknown;
    std::lock_guard<std::mutex> lock(mu);
    if (device_id == watched) return;
    if (watched != kAudioObjectUnknown) AudioObjectRemovePropertyListener(watched, &kOverloadAddr, on_overload, nullptr);
    watched = kAudioObjectUnknown;
    if (device_id != kAudioObjectUnknown &&
        AudioObjectAddPropertyListener(device_id, &kOverloadAddr, on_overload, nullptr) == noErr) {
        watched = device_id;
    }
}

DeviceInfo probe_default_output() {
    DeviceInfo d;
    AudioDeviceID dev = kAudioObjectUnknown;
    if (!get(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, dev) ||
        dev == kAudioObjectUnknown) {
        return d;
    }
    d.valid = true;
    d.id = dev;
    d.name = device_name(dev);
    UInt32 transport = 0;
    if (get(dev, kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, transport)) {
        d.transport = transport_from_code(transport);
    }
    Float64 rate = 0;
    if (get(dev, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, rate)) d.nominal_rate = rate;
    UInt32 frames = 0;
    if (get(dev, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, frames)) d.io_frames = frames;
    AudioValueRange range{};
    if (get(dev, kAudioDevicePropertyBufferFrameSizeRange, kAudioObjectPropertyScopeGlobal, range)) {
        d.io_min = static_cast<uint32_t>(range.mMinimum);
        d.io_max = static_cast<uint32_t>(range.mMaximum);
    }
    UInt32 latency = 0, safety = 0;
    get(dev, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput, latency);
    get(dev, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput, safety);
    d.latency_frames = latency + safety + first_stream_latency(dev);
    return d;
}

uint32_t set_io_frames(uint32_t device_id, uint32_t frames) {
    if (device_id == kAudioObjectUnknown || frames == 0) return 0;
    const AudioObjectPropertyAddress addr{kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal,
                                          kAudioObjectPropertyElementMain};
    UInt32 value = frames;
    if (AudioObjectSetPropertyData(device_id, &addr, 0, nullptr, sizeof value, &value) != noErr) return 0;
    UInt32 after = 0;
    return get(device_id, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, after) ? after : 0;
}

std::atomic<uint32_t>& default_output_generation() {
    static std::atomic<uint32_t> generation{0};
    return generation;
}

bool watch_default_output() {
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [] {
        const AudioObjectPropertyAddress addr{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal,
                                              kAudioObjectPropertyElementMain};
        ok = AudioObjectAddPropertyListener(kAudioObjectSystemObject, &addr, on_default_output, nullptr) == noErr;
    });
    return ok;
}

}  // namespace nwii::runtime::audioroute
