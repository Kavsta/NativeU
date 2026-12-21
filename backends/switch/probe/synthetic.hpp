#pragma once
#include <array>
#include <cstdint>

namespace nativeu::probe {
// A synthetic big-endian memory workload. The two paths have identical
// address order, arithmetic and stores. Only the range proof differs.
class Synthetic {
    std::array<std::uint8_t, 8192> bytes{};
    using Word = std::uint32_t;

    [[gnu::noinline]] std::uint8_t* span(Word address, Word length) {
        if (address >= bytes.size() || length > 4096u - (address & 4095u)) return nullptr;
        return bytes.data() + address;
    }
    static Word load(const std::uint8_t* p) {
        return Word(p[0]) << 24 | Word(p[1]) << 16 | Word(p[2]) << 8 | Word(p[3]);
    }
    static void store(std::uint8_t* p, Word v) {
        for (unsigned i = 0; i < 4; ++i) p[i] = std::uint8_t(v >> (24 - 8*i));
    }
public:
    bool reset() {
        for (Word i = 0; i < bytes.size(); ++i) bytes[i] = std::uint8_t(17*i + (i >> 7));
        return true;
    }
    bool run(bool grouped) {
        for (Word i = 0; i < 262144; ++i) {
            const Word base = ((i & 1u) << 12) + ((i * 83u) % 4085u);
            auto* first = span(base, grouped ? 12 : 4);
            if (!first) return false;
            auto* second = grouped ? first + 8 : span(base + 8, 4);
            auto* dest = grouped ? first + 4 : span(base + 4, 4);
            if (!second || !dest) return false;
            store(dest, load(first) + (load(second) ^ i));
        }
        return true;
    }
    std::uint64_t fingerprint() const {
        std::uint64_t value = 14695981039346656037ull;
        for (auto b : bytes) value = (value ^ b) * 1099511628211ull;
        return value;
    }
};
} // namespace nativeu::probe
