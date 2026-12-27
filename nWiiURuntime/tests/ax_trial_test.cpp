#include "runtime/ax_trial.h"
#include "runtime/live_words.h"
#include "test_support.h"

int main() {
    using namespace nwii::runtime;
    using namespace axtrial;
    test::require(parse("budget") == Policy::budget && parse("adaptive") == Policy::adaptive &&
                  parse("cap12") == Policy::cap12 && parse("swap") == Policy::swap &&
                  parse(nullptr) == Policy::boot && parse("invalid") == Policy::boot, "trial modes");
    for (unsigned interval = 1; interval <= 4; ++interval) {
        Budget b;
        const unsigned reserve = 64 * 48 + 2 * interval * 800;
        // Leave one quantum of queue space for a rounded-up group. At reserve
        // itself the headroom clamp deliberately rounds down each swap.
        test::require(Budget{}.request(interval, reserve) == interval * 800 / audiopace::kAxFrameSamples,
                      "headroom only admits whole groups");
        unsigned groups = 0;
        for (int i = 0; i < 9; ++i) groups += b.request(interval, reserve - audiopace::kAxFrameSamples);
        test::require(groups * audiopace::kAxFrameSamples == 9 * interval * 800, "carry fractional samples");
        test::require(b.request(interval, UINT32_MAX) == 0, "saturated queue");
        test::require(b.request(interval, 0) <= 1 + (800 * interval + 143) / 144, "bounded recovery");
    }
    test::require(Budget{}.request(0, 0) == Budget{}.request(1, 0) &&
                  Budget{}.request(999, 0) == Budget{}.request(4, 0), "clamp swap interval");
    auto& registry = livew::registry();
    livew::Watch owner;
    const int id = livew::find("NWIIU_NX_AUDIO_TRIAL");
    test::require(id >= 0 && livew::kSpecs[id].dom == livew::Dom::audio, "audio owner");
    test::require(!registry.set(id, "unbounded", nullptr), "reject unknown policy");
    const auto change = registry.set(id, "cap12", nullptr);
    unsigned applied = 0;
    auto ack = [&] { if (registry.value(id) == "cap12") ++applied; };
    test::require(change && owner.poll(livew::Dom::audio, ack) && !owner.poll(livew::Dom::audio, ack) &&
                  applied == 1 && registry.applied(livew::Dom::audio) == change, "one acknowledgement per change");
}
