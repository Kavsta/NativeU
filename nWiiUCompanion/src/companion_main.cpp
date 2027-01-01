// nwiiu-companion: block lists and recompiled blocks for the modules a title mounts through
// NWIIU_CAFE_LIBS (runtime/companion_blocks.h). The modules are the *.rpl files beside the RPX.
//
//   nwiiu-companion layout   <game.rpx>
//   nwiiu-companion plan     <game.rpx> <fallback-profile> <blocks-out> [--min-hits N]
//   nwiiu-companion generate <game.rpx> <blocks> <source-out>
//
// plan: <fallback-profile> is a NWIIU_FALLBACK_PROFILE file ("HEXPC HITS" lines) from a run of
// this title. generate: <source-out> is added to the title's native build (NWIIU_COMPANION_SOURCE).
#include "nwiiu/analyzer/hash.h"
#include "nwiiu/analyzer/rpx.h"
#include "nwiiu/companion/generate.h"
#include "runtime/cafe_coreinit.h"
#include "runtime/execution_image.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string_view>

namespace {
using namespace nwiiu::companion;

std::map<std::string, LinkedText> link_texts(const std::filesystem::path& rpx) {
    const auto image = nwiiu::analyzer::load_rpx(rpx, nwiiu::analyzer::kAnyTitle);
    const auto execution = nwii::runtime::make_execution_image(image);
    const auto directory = rpx.parent_path();
    std::map<std::string, LinkedText> texts;
    for (auto& module : nwii::runtime::link_cafe_libs(directory, execution)) {
        const auto* text = text_segment(module);
        if (text == nullptr || (text->address & 3u) != 0 || text->permissions.writable) continue;
        LinkedText linked;
        linked.name = module.name;
        linked.sha256 = nwiiu::analyzer::sha256_file(directory / (module.name + ".rpl"));
        linked.address = text->address;
        linked.bytes = text->initial_data;
        linked.bytes.resize(text->size & ~uint32_t{3});
        linked.branch_overrides = module.branch_overrides;
        texts.emplace(module.name, std::move(linked));
    }
    return texts;
}

int usage() {
    std::cerr << "usage: nwiiu-companion layout <game.rpx>\n"
                 "       nwiiu-companion plan <game.rpx> <fallback-profile> <blocks-out> [--min-hits N]\n"
                 "       nwiiu-companion generate <game.rpx> <blocks> <source-out>\n";
    return 2;
}
}

int main(int argc, char** argv) try {
    if (argc < 3) return usage();
    const std::string_view command = argv[1];
    const auto texts = link_texts(argv[2]);
    if (command == "layout" && argc == 3) {
        for (const auto& [name, text] : texts) {
            std::printf("%s %s %08X %zu\n", name.c_str(), text.sha256.c_str(), text.address, text.bytes.size());
        }
        return 0;
    }
    if (command == "plan" && (argc == 5 || argc == 7)) {
        uint64_t min_hits = 1;
        if (argc == 7) {
            if (std::string_view(argv[5]) != "--min-hits") return usage();
            min_hits = std::stoull(argv[6]);
        }
        std::ifstream profile(argv[3]);
        if (!profile) throw std::runtime_error("cannot open the fallback profile");
        std::map<std::string, std::map<uint32_t, uint64_t>> hits;
        std::string pc_text;
        uint64_t count = 0, outside = 0, total = 0;
        while (profile >> pc_text >> count) {
            const uint32_t pc = static_cast<uint32_t>(std::stoul(pc_text, nullptr, 16));
            total += count;
            bool placed = false;
            for (const auto& [name, text] : texts) {
                if (pc >= text.address && pc - text.address < text.bytes.size()) {
                    hits[name][pc - text.address] += count;
                    placed = true;
                    break;
                }
            }
            if (!placed) outside += count;
        }
        std::vector<ModuleBlocks> list;
        uint64_t covered = 0;
        size_t blocks = 0, instructions = 0;
        for (const auto& [name, text] : texts) {
            const auto found = hits.find(name);
            if (found == hits.end()) continue;
            ModuleBlocks module{name, text.sha256, static_cast<uint32_t>(text.bytes.size()),
                                plan_blocks(text.bytes, found->second, min_hits)};
            for (const auto& block : module.blocks) {
                instructions += block.count;
                for (uint32_t i = 0; i < block.count; ++i) {
                    const auto hit = found->second.find(block.offset + i * 4);
                    if (hit != found->second.end()) covered += hit->second;
                }
            }
            blocks += module.blocks.size();
            if (!module.blocks.empty()) list.push_back(std::move(module));
        }
        std::ofstream out(argv[4]);
        if (!out) throw std::runtime_error("cannot create the block list");
        write_blocks(out, list);
        out.close();
        std::printf("companion plan: modules=%zu blocks=%zu instructions=%zu hits=%llu covered=%llu outside-modules=%llu\n",
                    list.size(), blocks, instructions, static_cast<unsigned long long>(total),
                    static_cast<unsigned long long>(covered), static_cast<unsigned long long>(outside));
        return 0;
    }
    if (command == "generate" && argc == 5) {
        std::ifstream in(argv[3]);
        if (!in) throw std::runtime_error("cannot open the block list");
        const auto list = read_blocks(in);
        GenerateSummary summary;
        const std::string source = generate_source(list, texts, summary);
        const std::filesystem::path target(argv[4]);
        const std::filesystem::path temporary = target.string() + ".tmp";
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("cannot create the source file");
            out << source;
            out.close();
            if (!out) throw std::runtime_error("cannot write the source file");
        }
        std::filesystem::rename(temporary, target);
        std::printf("companion generate: modules=%zu stale=%zu missing=%zu blocks=%zu instructions=%zu "
                    "invalid=%zu routed=%zu unsupported=%zu\n",
                    summary.modules, summary.stale_modules, summary.missing_modules, summary.blocks,
                    summary.instructions, summary.invalid, summary.routed, summary.unsupported);
        return 0;
    }
    return usage();
} catch (const std::exception& error) {
    std::cerr << "nwiiu-companion: " << error.what() << '\n';
    return 1;
}
