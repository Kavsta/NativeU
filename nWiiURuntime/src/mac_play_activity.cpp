#include "runtime/mac_play_activity.h"

#import <AppKit/AppKit.h>

#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime {

bool MacPlayActivity::show_on_desktop(void* cocoa_window) {
    @autoreleasepool {
        NSWindow* window = (__bridge NSWindow*)cocoa_window;
        if (!window || ![NSThread isMainThread]) return false;
        // Order the initially hidden window only after it is below desktop
        // icons. Never activate the application or join a full-screen Space.
        const NSWindowLevel level = CGWindowLevelForKey(kCGDesktopIconWindowLevelKey) - 1;
        if (level >= NSNormalWindowLevel || level <= CGWindowLevelForKey(kCGDesktopWindowLevelKey))
            return false;
        window.level = level;
        window.ignoresMouseEvents = YES;
        window.collectionBehavior = NSWindowCollectionBehaviorStationary |
                                    NSWindowCollectionBehaviorIgnoresCycle |
                                    NSWindowCollectionBehaviorFullScreenNone;
        if (window.level != level) return false;
        [window orderBack:nil];
        std::fprintf(stderr, "DESKTOP-WINDOW level=%ld key=%d active=%d visible=%d\n",
                     (long)window.level, (int)window.isKeyWindow, (int)NSApp.active,
                     (int)window.visible);
        if (window.level != level || window.isKeyWindow || NSApp.active) {
            [window orderOut:nil];
            return false;
        }
        return true;
    }
}

void MacPlayActivity::begin() {
    if (token_) return;
    const char* setting = std::getenv("NWIIU_PLAY_ACTIVITY");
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
    if (std::getenv("NWIIU_FRAME_TIMES")) {
        std::fprintf(stderr, "PLAY-ACTIVITY %s\n", token_ ? "active" : "off");
    }
}

MacPlayActivity::~MacPlayActivity() {
    if (!token_) return;
    @autoreleasepool {
        [NSProcessInfo.processInfo endActivity:(__bridge_transfer id)token_];
    }
}

} // namespace nwii::runtime
