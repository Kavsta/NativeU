#pragma once

namespace nwii::runtime {

class MacAudioMenu {
public:
    using SetMuted = bool (*)(void*, bool);

    MacAudioMenu() = default;
    MacAudioMenu(const MacAudioMenu&) = delete;
    MacAudioMenu& operator=(const MacAudioMenu&) = delete;
#if defined(__APPLE__)
    ~MacAudioMenu();
    void attach(void* context, SetMuted set_muted);
    void detach();
#else
    void attach(void*, SetMuted) {}
    void detach() {}
#endif

private:
    void* controls_{};
};

} // namespace nwii::runtime
