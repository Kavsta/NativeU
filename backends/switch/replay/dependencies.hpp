#pragma once

#include <algorithm>
#include <cstdint>
#include <unordered_map>

namespace nativeu::replay {

// Supply one ordered trace to this offline observer. Count a conflict for
// each touched 64-byte line containing an overlapping byte. A bit means
// "ever accessed in this window", including writes since overwritten.
class Dependencies {
public:
    enum class Role { main, event };
    enum class Access { read, write };
    struct Counts {
        std::uint64_t accesses{}, raw{}, war{}, waw{}, first_conflict{};
    };

    void reset() {
        lines_.clear();
        counts_ = {};
    }

    Counts counts() const { return counts_; }

    void observe(Role role, Access access, std::uint32_t address, std::uint32_t bytes) {
        if (!bytes) return;
        const unsigned i = role == Role::main ? 0 : 1;
        const unsigned j = 1 - i;
        const bool writing = access == Access::write;
        ++counts_.accesses;
        while (bytes) {
            const unsigned offset = address % 64;
            const unsigned n = std::min<unsigned>(bytes, 64 - offset);
            const auto mask = (~std::uint64_t{0} >> (64 - n)) << offset;
            auto& line = lines_[address / 64];
            const bool raw = !writing && (mask & line.written[j]);
            const bool war = writing && (mask & line.read[j]);
            const bool waw = writing && (mask & line.written[j]);
            counts_.raw += raw;
            counts_.war += war;
            counts_.waw += waw;
            if (!counts_.first_conflict && (raw || war || waw))
                counts_.first_conflict = counts_.accesses;
            (writing ? line.written[i] : line.read[i]) |= mask;
            address += n; // 32-bit guest wrap
            bytes -= n;
        }
    }

private:
    struct Line {
        std::uint64_t read[2]{}, written[2]{};
    };
    std::unordered_map<std::uint32_t, Line> lines_;
    Counts counts_{};
};

} // namespace nativeu::replay
