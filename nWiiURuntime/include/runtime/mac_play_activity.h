#pragma once

namespace nwii::runtime {

// Hold the activity for the lifetime of the interactive player, including
// focus changes. Headless tools and CPU-only tests never acquire it.
class MacPlayActivity {
public:
    MacPlayActivity() = default;
    MacPlayActivity(const MacPlayActivity&) = delete;
    MacPlayActivity& operator=(const MacPlayActivity&) = delete;
#if defined(__APPLE__)
    ~MacPlayActivity();
    static bool show_on_desktop(void* cocoa_window);
    void begin();
private:
    void* token_{};
#else
    void begin() {}
#endif
};

} // namespace nwii::runtime
