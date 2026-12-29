// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (swhd-base shared1) Audio meter: counters of the PCM the game pushes and the output pulls, and of the AX DSP-ADPCM
// decode calls (from Kavsta's NativeU switch-pmcs backend, where they lived in title_pmcs/lab_frames.h). A title reads
// them in its own report (Color Splash: labframes::health, "[sound]" / "[health]" every 10 s).
// The per-sample scans in audio_out.cpp's push / pull run only when the title's build asks for them
// (CMakeLists.txt YEXP_TITLE_AUDIO_METER=1); otherwise kOn is false and they compile to nothing.
#pragma once
#include <atomic>
#include <cstdint>

namespace audio_meter {
#if defined(YEXP_TITLE_AUDIO_METER) && YEXP_TITLE_AUDIO_METER
inline constexpr bool kOn = true;
#else
inline constexpr bool kOn = false;
#endif
// pcm: frames pushed; active: pushes with a non-zero sample; pulled: frames the device took (no underrun padding);
// audible: pulls with a sample beyond +-2; decoded / unsupported: AXDecodeAdpcmData calls done / refused
inline std::atomic<uint64_t> pcm{0}, active{0}, pulled{0}, audible{0}, decoded{0}, unsupported{0};
}  // namespace audio_meter
