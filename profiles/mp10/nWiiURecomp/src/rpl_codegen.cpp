#include "nwiiu/analyzer/hash.h"
#include "nwiiu/analyzer/rpx.h"
#include "nwiiu/recomp/native_generator.h"
#include "nwiiu/recomp/straight_line.h"

#include "runtime/dynamic_rpl.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
// Replay the board's usual module order using the runtime linker. This is
// only a prediction. The installer and the thunk still compare every byte
// against the actual link, and never compile host-routed branch sites.
std::vector<uint8_t> linked_text(const std::filesystem::path& code,
                                 const nwiiu::analyzer::RpxImage& board) {
    using namespace nwii::runtime;
    using namespace nwiiu::analyzer;
    const auto main = load_rpx(code / "tenst.rpx", kAnyTitle);
    RplProviderMap providers;
    providers.emplace("tenst", parse_rpl_exports(main));
    for (const auto& module : main.imports) {
        if (module.name != "coreinit") continue;
        for (const auto i : module.data_symbols) {
            const auto& sym = main.symbols.at(i);
            if ((sym.info & 15) == 1)
                providers["coreinit"].data.emplace(sym.name, sym.value);
        }
    }
    RplLoadLayout layout{0x04000000, 0x08000000, 0x08000000, 0x0C000000,
                         0x0C000000, 0x10000000, {}};
    for (const auto* name : {"boot", "menu"}) {
        auto linked = load_rpl_module({code, name, layout}, providers);
        layout = std::move(linked.next_layout);
        providers.emplace(name, std::move(linked.exports));
    }
    auto linked = link_rpl_image(board, "bd001", providers, layout);
    RplMappedSegment* text = nullptr;
    for (auto& seg : linked.segments)
        if (seg.permissions.executable && (!text || seg.address < text->address))
            text = &seg;
    if (!text) throw std::runtime_error("missing linked board text");
    return std::move(text->initial_data);
}
} // namespace

// The profile contains only a digest, text offsets and instruction counts.
// Generate the implementation from the local title, never from a runtime dump.
int main(int argc, char** argv) try {
    if (argc != 4 && argc != 5) throw std::runtime_error("expected module, profile, output");
    const std::filesystem::path path(argv[1]);
    std::ifstream profile(argv[2]);
    std::string hash;
    if (!(profile >> hash)) throw std::runtime_error("missing RPL profile digest");
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(argv[3]);
    if (nwiiu::analyzer::sha256_file(path) != hash) {
        std::cerr << "No matching RPL profile. Using the interpreter.\n";
        out << "// No matching module.\n";
        return 0;
    }
    const auto image = nwiiu::analyzer::load_rpx(path, nwiiu::analyzer::kAnyTitle);
    if (image.sha256 != hash) throw std::runtime_error("module changed during build");
    const nwiiu::analyzer::Section* text = nullptr;
    for (const auto& s : image.sections) {
        if (s.analyzable_code() && (!text || s.address < text->address)) text = &s;
    }
    if (!text) throw std::runtime_error("module has no executable code");
    out << "#include \"runtime/rpl_blocks.h\"\nusing namespace nwii::runtime;\n";
    std::ostringstream entries;
    std::map<uint32_t, uint32_t> blocks;
    const auto read_ranges = [&](std::istream& ranges, const std::vector<uint8_t>& bytes) {
        uint32_t offset, count;
        while (ranges >> std::ws && !ranges.eof()) {
            if (!(ranges >> std::hex >> offset >> std::dec >> count) ||
                (offset & 3) || !count || count > 64 ||
                uint64_t{offset} + count * 4 > bytes.size() ||
                !blocks.emplace(offset, count).second) {
                throw std::runtime_error("invalid RPL profile range");
            }
        }
    };
    read_ranges(profile, text->data);
    std::vector<uint8_t> linked;
    if (argc == 5) {
        try {
            linked = linked_text(path.parent_path(), image);
        } catch (const std::runtime_error& error) {
            std::cerr << "Board link prediction unavailable: " << error.what()
                      << ". Using the unrelocated profile only.\n";
        }
        if (!linked.empty()) {
            std::ifstream extra(argv[4]);
            if (!extra) throw std::runtime_error("missing linked RPL profile");
            read_ranges(extra, linked);
        }
    }
    const auto& bytes = linked.empty() ? text->data : linked;
    size_t accepted = 0, extended = 0;
    for (const auto& [offset, initial] : blocks) {
        if (uint64_t{offset} + initial * 4 > bytes.size()) continue;
        auto count = nwiiu::recomp::straight_line_count(bytes, blocks, offset, initial);
        std::vector<uint32_t> words;
        for (uint32_t i = 0; i < count; ++i) {
            const auto* p = bytes.data() + offset + i * 4;
            words.push_back((uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) |
                            (uint32_t{p[2]} << 8) | p[3]);
        }
        const auto name = "rpl_block_" + std::to_string(offset);
        try {
            out << nwiiu::recomp::generate_rpl_block(name, words);
        } catch (const std::invalid_argument&) {
            // An unsupported successor must not disable a valid prefix.
            if (count == initial) continue;
            count = initial;
            words.resize(count);
            try {
                out << nwiiu::recomp::generate_rpl_block(name, words);
            } catch (const std::invalid_argument&) {
                continue;
            }
        }
        extended += count > initial;
        out << "static constexpr uint8_t " << name << "_text[]{";
        for (uint32_t i = 0; i < count * 4; ++i)
            out << unsigned(bytes[offset + i]) << ',';
        out << "};\nstatic void " << name << "_guard(CPUContext& c, GuestMemory& m) {\n"
            << "    guard_rpl_block(c, m, " << name << "_text);\n"
            << "    RplHistory trace{c, " << name << "_text};\n"
            << "    " << name << "(c, m);\n}\n";
        entries << "    {" << offset << ", " << name << "_text, " << name << "_guard},\n";
        ++accepted;
    }
    std::cerr << "Extended " << extended << " straight-line entries\n";
    if (!accepted) throw std::runtime_error("no supported RPL blocks");
    const auto module = path.stem().string();
    if (module.empty() || module.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
        throw std::runtime_error("invalid RPL module name");
    out << "namespace {\nconstexpr RplBlock blocks[]{\n" << entries.str()
        << "};\nconst bool registered = []{\n"
        << "    player_rpl_catalog() = {\"" << module << "\", \"" << hash
        << "\", blocks};\n    return true;\n}();\n}\n";
    out.close();
    std::cout << "Compiled " << accepted << " RPL blocks for " << module << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
