#pragma once
// asa-unityperf: block lists for companion modules (runtime/companion_blocks.h).
//
// A block list names, per module (name + SHA-256 of the .rpl file + text size), the straight-line
// ranges of its text to recompile: byte offset from the start of the module's first executable
// segment and an instruction count. It holds no code and no addresses of a particular link, so it
// can live with a title profile; the generator turns it into blocks from the local files.
//
// plan_blocks derives the ranges from interpreter hit counts (NWIIU_FALLBACK_PROFILE). Pure
// functions over bytes and maps: no files, no runtime.

#include <cstdint>
#include <istream>
#include <map>
#include <ostream>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace nwiiu::companion {

inline constexpr uint32_t kMaxBlockInstructions = 64;  // = runtime kCompanionMaxInstructions
inline constexpr char kBlocksMagic[] = "nwiiu-companion-blocks";
inline constexpr uint32_t kBlocksVersion = 1;

struct Block {
    uint32_t offset{};  // bytes from the start of the text segment
    uint32_t count{};   // instructions
    bool operator==(const Block&) const = default;
};

struct ModuleBlocks {
    std::string name;
    std::string sha256;     // of the .rpl file
    uint32_t text_size{};   // bytes of the first executable segment
    std::vector<Block> blocks;
};

inline uint32_t word_at(std::span<const uint8_t> text, uint32_t offset) {
    const uint8_t* p = text.data() + offset;
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
}

// b / bc / bclr / bcctr: the instructions after which the next pc is not simply pc + 4.
inline bool is_control_transfer(uint32_t word) {
    const uint32_t op = word >> 26;
    const uint32_t xo = (word >> 1) & 0x3FFu;
    return op == 16 || op == 18 || (op == 19 && (xo == 16 || xo == 528));
}

// The taken target of a relative b / bc at `offset`, as a text offset (may be outside the text).
inline bool relative_target(uint32_t word, uint32_t offset, int64_t& target) {
    const uint32_t op = word >> 26;
    if ((op != 16 && op != 18) || (word & 2u) != 0) return false;  // AA: absolute
    const int32_t displacement = op == 18
        ? (static_cast<int32_t>((word & 0x03FFFFFCu) << 6) >> 6)
        : static_cast<int16_t>(word & 0xFFFCu);
    target = int64_t{offset} + displacement;
    return true;
}

// A range the generator accepts: aligned, inside the text, 1..64 instructions, and straight-line
// (no control transfer before its last instruction).
inline bool valid_block(std::span<const uint8_t> text, const Block& block) {
    if (block.count == 0 || block.count > kMaxBlockInstructions || (block.offset & 3u) != 0) return false;
    const uint64_t end = uint64_t{block.offset} + uint64_t{block.count} * 4;
    if (end > text.size()) return false;
    for (uint32_t i = 0; i + 1 < block.count; ++i) {
        if (is_control_transfer(word_at(text, block.offset + i * 4))) return false;
    }
    return true;
}

// hits: text offset -> interpreter hits. A block starts where execution was seen to enter a run:
// after a cold or control-transfer instruction, at a relative branch target of hot code, and where
// the hit count differs from the instruction before (an entry the code does not show: an indirect
// branch, a return, a resumed exception). It ends at a control transfer, before the next start,
// before cold code and at 64 instructions. Blocks are disjoint and sorted.
inline std::vector<Block> plan_blocks(std::span<const uint8_t> text,
                                      const std::map<uint32_t, uint64_t>& hits, uint64_t min_hits) {
    if (min_hits == 0) min_hits = 1;
    const auto hot = [&](uint64_t offset) {
        if (offset + 4 > text.size() || (offset & 3u) != 0) return false;
        const auto found = hits.find(static_cast<uint32_t>(offset));
        return found != hits.end() && found->second >= min_hits;
    };
    std::set<uint32_t> starts;
    for (const auto& [offset, count] : hits) {
        if (!hot(offset)) continue;
        const bool first = offset < 4 || !hot(offset - 4) ||
                           is_control_transfer(word_at(text, offset - 4)) ||
                           hits.at(offset - 4) != count;
        if (first) starts.insert(offset);
        int64_t target = 0;
        if (relative_target(word_at(text, offset), offset, target) && target >= 0 && hot(static_cast<uint64_t>(target))) {
            starts.insert(static_cast<uint32_t>(target));
        }
    }
    std::vector<Block> blocks;
    blocks.reserve(starts.size());
    for (const uint32_t start : starts) {
        // One run from this start; a run longer than 64 instructions continues in further blocks.
        uint32_t at = start;
        while (true) {
            uint32_t count = 1;
            bool ended = false;
            while (true) {
                const uint32_t last = at + (count - 1) * 4;
                const uint64_t next = uint64_t{last} + 4;
                if (is_control_transfer(word_at(text, last)) || !hot(next) ||
                    starts.contains(static_cast<uint32_t>(next))) {
                    ended = true;
                    break;
                }
                if (count == kMaxBlockInstructions) break;
                ++count;
            }
            blocks.push_back({at, count});
            if (ended) break;
            at += count * 4;
        }
    }
    return blocks;  // starts are sorted and no run crosses the next start: sorted, disjoint
}

inline void write_blocks(std::ostream& out, const std::vector<ModuleBlocks>& modules) {
    out << kBlocksMagic << ' ' << kBlocksVersion << '\n';
    for (const auto& module : modules) {
        out << "module " << module.name << ' ' << module.sha256 << ' ' << std::dec << module.text_size << '\n';
        for (const auto& block : module.blocks) {
            out << std::hex << block.offset << ' ' << std::dec << block.count << '\n';
        }
    }
}

inline bool plain_token(const std::string& value, bool hex_only) {
    if (value.empty() || value.size() > 128) return false;
    for (const char c : value) {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        const bool name = hex || (c >= 'g' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-' || c == '.';
        if (hex_only ? !hex : !name) return false;
    }
    return true;
}

// Strict: any malformed line, a block before a module line, a repeated module, an unsorted or
// overlapping block or one outside [0, text_size) is an error (std::runtime_error).
inline std::vector<ModuleBlocks> read_blocks(std::istream& in) {
    std::string magic;
    uint32_t version = 0;
    if (!(in >> magic >> version) || magic != kBlocksMagic || version != kBlocksVersion) {
        throw std::runtime_error("not a companion block list (or an unknown version)");
    }
    std::vector<ModuleBlocks> modules;
    std::set<std::string> names;
    std::string token;
    while (in >> token) {
        if (token == "module") {
            ModuleBlocks module;
            if (!(in >> module.name >> module.sha256 >> module.text_size) ||
                !plain_token(module.name, false) || module.sha256.size() != 64 ||
                !plain_token(module.sha256, true) || (module.text_size & 3u) != 0 ||
                !names.insert(module.name).second) {
                throw std::runtime_error("companion block list: bad module line");
            }
            modules.push_back(std::move(module));
            continue;
        }
        Block block;
        if (modules.empty() || token.size() > 8 || !plain_token(token, true)) {
            throw std::runtime_error("companion block list: bad block line");
        }
        block.offset = static_cast<uint32_t>(std::stoul(token, nullptr, 16));
        if (!(in >> block.count)) throw std::runtime_error("companion block list: missing count");
        auto& module = modules.back();
        const uint64_t end = uint64_t{block.offset} + uint64_t{block.count} * 4;
        const uint64_t floor = module.blocks.empty()
            ? 0 : uint64_t{module.blocks.back().offset} + uint64_t{module.blocks.back().count} * 4;
        if (block.count == 0 || block.count > kMaxBlockInstructions || (block.offset & 3u) != 0 ||
            end > module.text_size || block.offset < floor) {
            throw std::runtime_error("companion block list: block out of range or order");
        }
        module.blocks.push_back(block);
    }
    if (!in.eof()) throw std::runtime_error("companion block list: read error");
    return modules;
}

} // namespace nwiiu::companion
