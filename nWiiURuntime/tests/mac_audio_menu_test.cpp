#include "runtime/mac_audio_menu.h"
#include "test_support.h"

#import <AppKit/AppKit.h>

#include <SDL3/SDL.h>

int main() {
    if (!SDL_Init(SDL_INIT_VIDEO)) return 77;
    SDL_Window* window = SDL_CreateWindow("Audio menu check", 420, 300, SDL_WINDOW_HIDDEN);
    if (!window || !NSApp.mainMenu) {
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 77;
    }

    const SDL_AudioSpec format{SDL_AUDIO_S16, 2, 48000};
    struct TestAudio {
        SDL_AudioStream* stream;
        bool reject{};
    } audio{SDL_CreateAudioStream(&format, &format)};
    test::require(audio.stream != nullptr, "SDL audio stream created");
    nwii::runtime::MacAudioMenu controls;
    controls.attach(&audio, [](void* context, bool muted) {
        auto& audio = *static_cast<TestAudio*>(context);
        return !audio.reject && SDL_SetAudioStreamGain(audio.stream, muted ? 0.0f : 1.0f);
    });

    NSMenuItem* audio_item = [NSApp.mainMenu itemWithTitle:@"Audio"];
    test::require(audio_item != nil, "Audio menu added to the application menu bar");
    NSMenu* menu = audio_item.submenu;
    NSMenuItem* mute = [menu itemWithTitle:@"Mute"];
    test::require(mute != nil && mute.state == NSControlStateValueOff, "mute starts unchecked");
    [menu performActionForItemAtIndex:[menu indexOfItem:mute]];
    test::require(mute.state == NSControlStateValueOn && SDL_GetAudioStreamGain(audio.stream) == 0.0f,
                  "mute checks the menu and silences the stream");
    audio.reject = true;
    [menu performActionForItemAtIndex:[menu indexOfItem:mute]];
    test::require(mute.state == NSControlStateValueOn && SDL_GetAudioStreamGain(audio.stream) == 0.0f,
                  "a failed gain change leaves mute checked");
    audio.reject = false;
    [menu performActionForItemAtIndex:[menu indexOfItem:mute]];
    test::require(mute.state == NSControlStateValueOff && SDL_GetAudioStreamGain(audio.stream) == 1.0f,
                  "unmute unchecks the menu and restores the stream");

    controls.detach();
    test::require([NSApp.mainMenu itemWithTitle:@"Audio"] == nil, "teardown removes the Audio menu");
    SDL_DestroyAudioStream(audio.stream);
    SDL_DestroyWindow(window);
    SDL_Quit();
}
