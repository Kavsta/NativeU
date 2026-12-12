#include "runtime/mac_play_activity.h"

#import <AppKit/AppKit.h>

#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime {

void MacPlayActivity::prepare_window(void* native) {
    // The SDL window has no restorable document or game state.
    NSWindow* window = (__bridge NSWindow*)native;
    window.restorable = NO;
    [window disableSnapshotRestoration];
}

void MacPlayActivity::begin() {
    if (token_) return;
    const char* setting = std::getenv("NWIIU_MP10_ACTIVITY");
    if (!setting || std::string_view(setting) != "0") {
        @autoreleasepool {
            // Keep simulation and audio eligible for responsive scheduling
            // without blocking idle sleep or taking focus from another app.
            id activity = [NSProcessInfo.processInfo
                beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep
                                  reason:@"Running a Wii U game with real-time audio and video"];
            token_ = (__bridge_retained void*)activity;
        }
    }
    if (std::getenv("NWIIU_SWAP_TIMINGS")) {
        std::fprintf(stderr, "MP10-ACTIVITY %s\n", token_ ? "active" : "off");
    }
}

MacPlayActivity::~MacPlayActivity() {
    if (!token_) return;
    @autoreleasepool {
        [NSProcessInfo.processInfo endActivity:(__bridge_transfer id)token_];
    }
}

} // namespace nwii::runtime
