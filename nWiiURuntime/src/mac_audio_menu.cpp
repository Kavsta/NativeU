#include "runtime/mac_audio_menu.h"

#import <AppKit/AppKit.h>

// Adapted from the Color Splash native Audio menu (0aa0ee5).
using nwii::runtime::MacAudioMenu;

@interface NwiiuAudioMenu : NSObject
@property(nonatomic, strong) NSMenuItem* root;
@property(nonatomic, assign) void* context;
@property(nonatomic, assign) MacAudioMenu::SetMuted setMuted;
- (void)toggleMute:(NSMenuItem*)item;
@end

@implementation NwiiuAudioMenu
- (void)toggleMute:(NSMenuItem*)item {
    const bool muted = item.state != NSControlStateValueOn;
    if (self.setMuted && self.setMuted(self.context, muted)) {
        item.state = muted ? NSControlStateValueOn : NSControlStateValueOff;
    }
}
@end

namespace nwii::runtime {

MacAudioMenu::~MacAudioMenu() { detach(); }

void MacAudioMenu::attach(void* context, SetMuted set_muted) {
    NSMenu* bar = NSApp.mainMenu;
    if (!bar || controls_) return;
    @autoreleasepool {
        auto* controls = [[NwiiuAudioMenu alloc] init];
        controls.context = context;
        controls.setMuted = set_muted;

        auto* root = [[NSMenuItem alloc] initWithTitle:@"Audio" action:nil keyEquivalent:@""];
        auto* menu = [[NSMenu alloc] initWithTitle:@"Audio"];
        menu.autoenablesItems = NO;
        auto* mute = [[NSMenuItem alloc] initWithTitle:@"Mute"
                                               action:@selector(toggleMute:)
                                        keyEquivalent:@""];
        mute.target = controls;
        [menu addItem:mute];
        root.submenu = menu;
        controls.root = root;

        [bar addItem:root];
        controls_ = (__bridge_retained void*)controls;
    }
}

void MacAudioMenu::detach() {
    if (!controls_) return;
    auto* controls = (__bridge_transfer NwiiuAudioMenu*)controls_;
    controls_ = nullptr;
    controls.setMuted = nullptr;
    [controls.root.menu removeItem:controls.root];
}

} // namespace nwii::runtime
