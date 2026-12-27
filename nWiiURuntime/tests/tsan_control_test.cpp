// Deliberate data race, a sanitizer control under NWIIU_TSAN: no TSan report means the tree is not instrumented.
#include <thread>

int main() {
    static volatile int shared = 0;
    auto bump = [] {
        for (int i = 0; i < 10000; ++i) shared = shared + 1;
    };
    std::thread other(bump);
    bump();
    other.join();
    return 0;
}
