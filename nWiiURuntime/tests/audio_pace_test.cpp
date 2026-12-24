// nxbest3: device-paced AX production (runtime/audio_pace.h).
#include "runtime/audio_pace.h"
#include "test_support.h"

int main() {
    using namespace nwii::runtime::audiopace;
    const Config off = parse(nullptr, nullptr, nullptr);
    test::require(!off.on && off.target_samples == 64 * 48 && off.cap_frames == 8, "defaults: off, 64 ms, 8 frames");
    const Config c = parse("1", "30", "4");
    test::require(c.on && c.target_samples == 30 * 48 && c.cap_frames == 4, "words parsed");
    test::require(parse("1", "1", "0").target_samples == 16 * 48 && parse("1", "1", "0").cap_frames == 1 &&
                      parse("1", "999", "999").target_samples == 250 * 48 && parse("1", "999", "999").cap_frames == 64,
                  "clamps");
    test::require(frames_to_queue(c, 30 * 48) == 0 && frames_to_queue(c, 5000) == 0, "full queue: nothing");
    test::require(frames_to_queue(c, 30 * 48 - 1) == 1 && frames_to_queue(c, 30 * 48 - 145) == 2, "refill rounds up");
    test::require(frames_to_queue(c, 0) == 4, "starved: capped, the rest is dropped (no catch-up)");
    // A slow game (100 ms frames) at the default config: bounded work per swap, the queue settles at the target
    // when the game is fast enough, never more than cap frames per swap otherwise.
    const Config d = parse("1", nullptr, nullptr);
    uint32_t queued = 0, total = 0;
    for (int swap = 0; swap < 10; ++swap) {
        const uint32_t n = frames_to_queue(d, queued);
        test::require(n <= 8, "never more than the cap per swap");
        total += n;
        queued += n * kAxFrameSamples;
        queued = queued > 100 * 48 ? queued - 100 * 48 : 0;  // the device played 100 ms
    }
    test::require(total == 80, "100 ms frames: 8 AX frames (24 ms) per swap, the rest dropped");
    queued = 0;
    for (int swap = 0; swap < 100; ++swap) {
        queued += frames_to_queue(d, queued) * kAxFrameSamples;
        queued = queued > 800 ? queued - 800 : 0;  // 60 fps: 800 samples played per swap
    }
    test::require(queued >= 64 * 48 - 800 && queued <= 64 * 48 + kAxFrameSamples, "60 fps: queue holds the target");
    return 0;
}
