#pragma once
#include <cstdint>

// A bounded request to use the engine's existing asset worker. The calling
// main loop and worker both run on guest core 1. No extra guest/host thread.
namespace pmcs_assets {
enum Action { keep, enable, restore };
struct Lease {
    bool owned=false, declined=false;
    Action poll(bool movie, bool running, bool busy, bool enabled, bool main) {
        if (!movie) declined=false;
        if (!running) { owned=false; return keep; }
        if (owned && !enabled) { owned=false; declined=movie; }
        if (busy) return keep;
        if (!movie && owned) { owned=false; return restore; }
        if (main && movie && !enabled && !declined) { owned=true; return enable; }
        return keep;
    }
    void guest_request(bool movie) { owned=false; declined=movie; }
};
}
