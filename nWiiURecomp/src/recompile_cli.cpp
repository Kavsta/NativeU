#include "nwiiu/recomp/profile_extension.h"
#include "nwiiu/recomp/recompile_cli.h"

#include "nwiiu/analyzer/analysis.h"
#include "nwiiu/analyzer/rpx.h"
#include "nwiiu/recomp/project_generator.h"
#include "nwiiu/recomp/shader_container.h"
#include "nwiiu/recomp/shader_corpus.h"
#include "nwiiu/recomp/shader_identity.h"

#include <charconv>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <iomanip>
#include <locale>
#include <ostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace nwiiu::recomp {
namespace {
// --only-functions: one guest address per line (hex, optional 0x), the first
// token of the line; blank lines and '#' comments are skipped. An
// NWIIU_EXEC_PROFILE file ("PC COUNT" lines) is accepted as it is.
// --hot-order: "PC [anything]" lines (hex PC first), kept in file order.
// tiers != nullptr (--hot-tiers): the third column of each line (decimal
// 0..255, wiiu_hot_order.py "PC ppm tier") goes to *tiers; a line without it
// is an error.
std::vector<uint32_t> read_ordered_addresses(const std::filesystem::path& path,
                                             const std::string& option,
                                             std::vector<uint8_t>* tiers = nullptr) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("cannot read " + option + " file: " + path.string());
    }
    std::vector<uint32_t> addresses;
    std::string line;
    size_t number = 0;
    while (std::getline(input, line)) {
        ++number;
        const size_t first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '#') continue;
        const size_t end = line.find_first_of(" \t\r#", first);
        const std::string token =
            line.substr(first, end == std::string::npos ? std::string::npos : end - first);
        size_t used = 0;
        unsigned long value = 0;
        try {
            value = std::stoul(token, &used, 16);
        } catch (const std::exception&) {
            used = 0;
        }
        if (used != token.size() || value > 0xFFFFFFFFul) {
            throw std::runtime_error(option + " " + path.string() + ":" +
                                     std::to_string(number) + ": not a hex address: " + token);
        }
        addresses.push_back(static_cast<uint32_t>(value));
        if (tiers != nullptr) {
            std::istringstream fields(line);
            std::string pc, share, tier;
            fields >> pc >> share >> tier;
            unsigned long parsed = 256;
            size_t tier_used = 0;
            try {
                parsed = std::stoul(tier, &tier_used, 10);
            } catch (const std::exception&) {
                tier_used = 0;
            }
            if (tier.empty() || tier_used != tier.size() || parsed > 255) {
                throw std::runtime_error(option + " " + path.string() + ":" +
                                         std::to_string(number) +
                                         ": --hot-tiers needs \"PC share tier\" lines");
            }
            tiers->push_back(static_cast<uint8_t>(parsed));
        }
    }
    return addresses;
}

std::set<uint32_t> read_address_list(const std::filesystem::path& path,
                                     std::string option = "--only-functions") {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("cannot read " + option + " file: " + path.string());
    }
    std::set<uint32_t> addresses;
    std::string line;
    size_t number = 0;
    while (std::getline(input, line)) {
        ++number;
        const size_t first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '#') {
            continue;
        }
        const size_t end = line.find_first_of(" \t\r#", first);
        const std::string token = line.substr(first, end == std::string::npos ? std::string::npos : end - first);
        size_t used = 0;
        unsigned long value = 0;
        try {
            value = std::stoul(token, &used, 16);
        } catch (const std::exception&) {
            used = 0;
        }
        if (used != token.size() || value > 0xFFFFFFFFul) {
            throw std::runtime_error(option + " " + path.string() + ":" +
                                     std::to_string(number) + ": not a hex address: " + token);
        }
        addresses.insert(static_cast<uint32_t>(value));
    }
    return addresses;
}

// A plan from tools/native_edges.py belongs to one exact execution image.
// Raw edge dumps, stale plans and conflicting choices must fail closed.
std::map<uint32_t, uint32_t> read_successors(const std::filesystem::path& path,
                                             const std::string& sha256) {
    std::ifstream input(path);
    std::string line;
    if (!std::getline(input, line) || sha256.size() != 64 ||
        line != "# RPX-SHA256 " + sha256)
        throw std::runtime_error("--hot-successors missing or mismatched RPX digest");
    std::map<uint32_t, uint32_t> result;
    const auto parse = [](std::string_view token, uint32_t& pc) {
        const char* end = token.data() + token.size();
        const auto parsed = std::from_chars(token.data(), end, pc, 16);
        return token.size() == 8 && parsed.ec == std::errc{} && parsed.ptr == end && !(pc & 3);
    };
    size_t number = 1;
    while (std::getline(input, line)) {
        ++number;
        std::istringstream row(line);
        std::string from, to, extra;
        uint32_t source = 0, target = 0;
        if (!(row >> from >> to) || (row >> extra) || !parse(from, source) ||
            !parse(to, target) || !result.emplace(source, target).second ||
            result.size() > 4096)
            throw std::runtime_error("--hot-successors invalid or duplicate edge, or "
                                     "plan too large, line " + std::to_string(number));
    }
    if (!input.eof() || result.empty())
        throw std::runtime_error("--hot-successors empty or unreadable plan");
    return result;
}

const char* shader_stage_name(Stage stage) {
    switch (stage) {
        case Stage::Vertex: return "VS";
        case Stage::Geometry: return "GS";
        case Stage::Pixel: return "PS";
        case Stage::Fetch: return "FS";
    }
    return "??";
}

std::string shader_option(std::span<const std::string_view> arguments,
                          std::string_view name) {
    for (size_t i = 1; i + 1 < arguments.size(); ++i) {
        if (arguments[i] == name) return std::string(arguments[i + 1]);
    }
    return {};
}

int run_shader_extract(std::span<const std::string_view> arguments,
                       std::ostream& output, std::ostream& error) {
    const std::string content = shader_option(arguments, "--content");
    const std::string out_path = shader_option(arguments, "--out");
    if (content.empty() || out_path.empty()) {
        error << "usage: nwiiu-recompile shader-extract --content <dir> "
                 "--out <file.raw>\n";
        return 2;
    }
    std::vector<RawShader> shaders;
    const WalkStats stats = walk_content(
        content, [&](RawShader&& s) { shaders.push_back(std::move(s)); });

    size_t vertex = 0;
    size_t pixel = 0;
    for (const auto& shader : shaders) {
        if (shader.stage == Stage::Vertex) ++vertex;
        if (shader.stage == Stage::Pixel) ++pixel;
    }
    output << "files=" << stats.files << " containers=" << stats.containers
           << " shaders=" << shaders.size() << " VS=" << vertex
           << " PS=" << pixel << " skipped=" << stats.skipped
           << " errors=" << stats.errors << '\n';
    if (!store_corpus(out_path, shaders)) {
        error << "error: cannot write " << out_path << '\n';
        return 1;
    }
    return shaders.empty() ? 1 : 0;
}

int run_shader_inspect(std::span<const std::string_view> arguments,
                       std::ostream& output, std::ostream& error) {
    const std::string in_path = shader_option(arguments, "--in");
    const std::string wanted = shader_option(arguments, "--id");
    if (in_path.empty()) {
        error << "usage: nwiiu-recompile shader-inspect --in <file.raw> "
                 "[--id <hex>]\n";
        return 2;
    }
    std::vector<RawShader> shaders;
    if (!load_corpus(in_path, shaders)) {
        error << "error: cannot read " << in_path << '\n';
        return 1;
    }
    for (const auto& shader : shaders) {
        const std::string hex =
            compute_program_id(shader.stage, shader.regs, shader.program).hex();
        if (!wanted.empty() && hex != wanted) continue;
        output << hex << "  " << shader_stage_name(shader.stage) << "  "
               << shader.program.size()
               << "B  vars=" << shader.reflection.vars.size();
        if (!shader.reflection.samplers.empty()) {
            output << "  samplers=[";
            for (size_t i = 0; i < shader.reflection.samplers.size(); ++i) {
                if (i != 0) output << ',';
                output << shader.reflection.samplers[i].name;
            }
            output << ']';
        }
        output << "  " << shader.origin << '\n';
    }
    return 0;
}

}  // namespace

const analyzer::GameConfig& builtin_profile() {
    static const analyzer::GameConfig profile = [] {
        analyzer::GameConfig config;
        config.project_name = "Wind Waker HD";
        config.target_prefix_override = "wwhd";
        config.target = analyzer::kWwhdEuV0;
        // Mirrors configs/wwhd-eu-v0.toml; nwii::runtime::default_hle_hooks()
        // is the runtime-side copy of the same table.
        config.hle_hooks = {{0x0275F480u, "Yaz0Decode"}};
        return config;
    }();
    return profile;
}

int run_recompile_cli(std::span<const std::string_view> arguments,
                      const analyzer::GameConfig& fallback,
                      std::ostream& output, std::ostream& error) {
    // Shader AOT subcommands run before the recompile argument check, which
    // requires exactly two positional arguments.
    if (!arguments.empty() && arguments.front() == "shader-extract") {
        return run_shader_extract(arguments, output, error);
    }
    if (!arguments.empty() && arguments.front() == "shader-inspect") {
        return run_shader_inspect(arguments, output, error);
    }

    std::vector<std::string_view> positional;
    std::string_view config_path;
    // Unset = take the profile's [generator] default; the flags force on/off.
    std::optional<bool> chain_blocks;
    std::optional<bool> batch_accounting;
    std::optional<bool> lean_guard;
    std::optional<bool> fast_guard;
    std::optional<bool> indirect_chain;
    std::optional<bool> lean_pc;
    std::optional<bool> lean_pc2;
    std::optional<bool> bail_miss;
    std::optional<bool> psq_gqr0;
    std::optional<bool> hot_layout;
    std::string_view hot_order_path;
    bool hot_tiers = false;
    bool pinned_args = false;
    bool fault_access = false;
    bool leaf_blocks = false;
    bool lean_chain = false;
    bool so_static = false;
    bool reloc_static = false;
    bool fpr_local = false;
    bool bswap_elide = false;
    bool multiword_pairs = false;
    bool direct_imports = false;
    std::string tar_path;
    bool interpreter_only = false;
    std::string_view only_functions_path, edge_path, successor_path, extra_roots_path, extension;
    size_t extra_blocks = 0;
    for (size_t index = 0; index < arguments.size(); ++index) {
        if (arguments[index] == "--config") {
            if (++index == arguments.size()) {
                positional.clear();
                break;
            }
            config_path = arguments[index];
        } else if (arguments[index] == "--chain-blocks") {
            chain_blocks = true;
        } else if (arguments[index] == "--no-chain-blocks") {
            chain_blocks = false;
        } else if (arguments[index] == "--batch-accounting") {
            batch_accounting = true;
        } else if (arguments[index] == "--no-batch-accounting") {
            batch_accounting = false;
        } else if (arguments[index] == "--lean-guard") {
            lean_guard = true;
        } else if (arguments[index] == "--no-lean-guard") {
            lean_guard = false;
        } else if (arguments[index] == "--fast-guard") {
            fast_guard = true;
        } else if (arguments[index] == "--no-fast-guard") {
            fast_guard = false;
        } else if (arguments[index] == "--indirect-chain") {
            indirect_chain = true;
        } else if (arguments[index] == "--no-indirect-chain") {
            indirect_chain = false;
        } else if (arguments[index] == "--lean-pc") {
            lean_pc = true;
        } else if (arguments[index] == "--no-lean-pc") {
            lean_pc = false;
        } else if (arguments[index] == "--lean-pc2") {
            lean_pc2 = true;
        } else if (arguments[index] == "--no-lean-pc2") {
            lean_pc2 = false;
        } else if (arguments[index] == "--bail-miss") {
            bail_miss = true;
        } else if (arguments[index] == "--no-bail-miss") {
            bail_miss = false;
        } else if (arguments[index] == "--psq-gqr0") {
            psq_gqr0 = true;
        } else if (arguments[index] == "--no-psq-gqr0") {
            psq_gqr0 = false;
        } else if (arguments[index] == "--hot-layout") {
            hot_layout = true;
        } else if (arguments[index] == "--no-hot-layout") {
            hot_layout = false;
        } else if (arguments[index] == "--hot-tiers") {
            hot_tiers = true;
        } else if (arguments[index] == "--hot-order") {
            if (++index == arguments.size() || arguments[index].empty() ||
                !hot_order_path.empty()) {
                positional.clear();
                break;
            }
            hot_order_path = arguments[index];
        } else if (arguments[index] == "--pinned-args") {
            pinned_args = true;
        } else if (arguments[index] == "--fault-access") {
            fault_access = true;
        } else if (arguments[index] == "--leaf-blocks") {
            leaf_blocks = true;
        } else if (arguments[index] == "--lean-chain") {
            lean_chain = true;
        } else if (arguments[index] == "--so-static") {
            so_static = true;
        } else if (arguments[index] == "--reloc-static") {
            reloc_static = true;
        } else if (arguments[index] == "--fpr-local") {
            fpr_local = true;
        } else if (arguments[index] == "--bswap-elide") {
            bswap_elide = true;
        } else if (arguments[index] == "--direct-imports") {
            direct_imports = true;
        } else if (arguments[index] == "--multiword-pairs") {
            multiword_pairs = true;
        } else if (arguments[index] == "--tar") {
            if (++index == arguments.size()) {
                positional.clear();
                break;
            }
            tar_path = std::string(arguments[index]);
        } else if (arguments[index] == "--interpreter-only") {
            interpreter_only = true;
        } else if (arguments[index] == "--edge-sources" ||
                   arguments[index] == "--hot-successors") {
            auto& path = arguments[index] == "--edge-sources" ? edge_path : successor_path;
            if (++index == arguments.size() || arguments[index].empty() || !path.empty()) {
                positional.clear();
                break;
            }
            path = arguments[index];
        } else if (arguments[index] == "--extra-roots") {
            if (++index == arguments.size() || arguments[index].empty() || !extra_roots_path.empty()) {
                positional.clear();
                break;
            }
            extra_roots_path = arguments[index];
        } else if (arguments[index] == "--extend-profile") {
            if (index + 2 >= arguments.size() || !extension.empty() || arguments[index + 1].empty()) {
                positional.clear();
                break;
            }
            extension = arguments[++index];
            const auto text = arguments[++index];
            const auto* end = text.data() + text.size();
            const auto result = std::from_chars(text.data(), end, extra_blocks);
            if (result.ec != std::errc{} || result.ptr != end || !extra_blocks) {
                positional.clear();
                break;
            }
        } else if (arguments[index] == "--only-functions") {
            if (++index == arguments.size()) {
                positional.clear();
                break;
            }
            only_functions_path = arguments[index];
        } else {
            positional.push_back(arguments[index]);
        }
    }

    if (positional.size() != 2 || (!extension.empty() && (only_functions_path.empty() || interpreter_only))) {
        error << "usage: nwiiu-recompile [--config <profile.toml>] "
                 "[--[no-]chain-blocks] [--[no-]batch-accounting] "
                 "[--[no-]lean-guard] [--[no-]fast-guard] [--[no-]indirect-chain] [--[no-]lean-pc] [--[no-]lean-pc2] [--[no-]bail-miss] [--[no-]psq-gqr0] [--pinned-args] [--fault-access] [--leaf-blocks] [--lean-chain] [--so-static] [--reloc-static] [--fpr-local] [--bswap-elide] [--direct-imports] [--multiword-pairs] "
                 "[--tar <file|->] [--interpreter-only] "
                 "[--only-functions <pcs.txt> [--extend-profile <counts.txt> <blocks>]] [--extra-roots <seeds.txt>] "
                 "[--[no-]hot-layout] [--hot-order <pcs.txt>] [--hot-tiers] "
                 "[--edge-sources <pcs.txt> | --hot-successors <plan.txt>] "
                 "<game.rpx> <output-directory>\n"
              << "       nwiiu-recompile shader-extract --content <dir> "
                 "--out <file.raw>\n"
              << "       nwiiu-recompile shader-inspect --in <file.raw> "
                 "[--id <hex>]\n";
        return 2;
    }

    try {
        const analyzer::GameConfig config =
            config_path.empty() ? fallback
                                : analyzer::load_game_config(config_path);
        ProjectOptions project_options;
        project_options.chain_blocks =
            chain_blocks.value_or(config.generator_chain_blocks);
        project_options.batch_accounting =
            batch_accounting.value_or(config.generator_batch_accounting);
        project_options.lean_guard =
            lean_guard.value_or(config.generator_lean_guard);
        project_options.fast_guard =
            fast_guard.value_or(config.generator_fast_guard);
        project_options.indirect_chain =
            indirect_chain.value_or(config.generator_indirect_chain);
        project_options.lean_pc = lean_pc.value_or(config.generator_lean_pc);
        project_options.lean_pc2 = lean_pc2.value_or(config.generator_lean_pc2);
        project_options.bail_miss = bail_miss.value_or(config.generator_bail_miss);
        project_options.psq_gqr0 = psq_gqr0.value_or(config.generator_psq_gqr0);
        project_options.hot_layout =
            hot_layout.value_or(config.generator_hot_layout);
        if (!hot_order_path.empty()) {
            project_options.hot_order = read_ordered_addresses(
                std::filesystem::path(hot_order_path), "--hot-order",
                hot_tiers ? &project_options.hot_order_tiers : nullptr);
            if (project_options.hot_order.empty())
                throw std::runtime_error("--hot-order requires a nonempty PC list");
        } else if (hot_tiers) {
            throw std::runtime_error("--hot-tiers needs --hot-order");
        }
        project_options.pinned_args = pinned_args;
        project_options.fault_access = fault_access;
        project_options.leaf_blocks = leaf_blocks;
        project_options.lean_chain = lean_chain;
        project_options.so_static = so_static;
        project_options.reloc_static = reloc_static;
        project_options.fpr_local = fpr_local;
        project_options.bswap_elide = bswap_elide;
        project_options.direct_imports = direct_imports;
        project_options.multiword_pairs = multiword_pairs;
        project_options.tar_path = tar_path;
        project_options.interpreter_only = interpreter_only;
        if (!only_functions_path.empty()) {
            project_options.only_functions =
                read_address_list(std::filesystem::path(only_functions_path));
        }
        if (project_options.lean_guard && !project_options.chain_blocks) {
            std::fprintf(stderr,
                         "warning: --lean-guard has no effect without "
                         "--chain-blocks\n");
        }
        if ((project_options.fast_guard && !project_options.chain_blocks) ||
            (project_options.indirect_chain && !project_options.fast_guard)) {
            std::fprintf(stderr,
                         "warning: --fast-guard needs --chain-blocks and "
                         "--indirect-chain needs --fast-guard\n");
        }
        const auto image = analyzer::load_rpx(positional[0], config.target);
        if (!edge_path.empty()) {
            project_options.edge_sources = read_address_list(std::filesystem::path(edge_path), "--edge-sources");
            if (project_options.edge_sources.empty())
                throw std::runtime_error("--edge-sources requires a nonempty PC list");
        }
        if (!successor_path.empty())
            project_options.hot_successors = read_successors(
                std::filesystem::path(successor_path), image.sha256);
        std::set<uint32_t> extra_roots;
        if (!extra_roots_path.empty())
            extra_roots = read_address_list(std::filesystem::path(extra_roots_path), "--extra-roots");
        const auto analysis = analyzer::analyze(image, extra_roots);
        if (!extension.empty()) {
            std::ifstream counts{std::filesystem::path(extension)};
            if (!counts) throw std::runtime_error("cannot open --extend-profile input");
            extend_profile(analysis, counts, extra_blocks, *project_options.only_functions);
        }
        const auto summary =
            generate_native_project(image, analysis, positional[1], config,
                                    project_options);

        std::ostringstream text;
        text.imbue(std::locale::classic());
        text << "Title: "
             << (image.target.name.empty() ? "unidentified" : image.target.name)
             << '\n'
             << "RPX: " << image.sha256 << '\n'
             << "Targets: " << config.target_prefix() << "-native, "
             << config.target_prefix() << "-module\n"
             << "Blocks: " << summary.block_count << '\n'
             << "Instructions: " << summary.instruction_count << '\n'
             << "Shards: " << summary.shard_count << '\n'
             << "Options: chain-blocks="
             << (project_options.chain_blocks ? "on" : "off")
             << " batch-accounting="
             << (project_options.batch_accounting ? "on" : "off")
             << (project_options.lean_guard
                    ? (project_options.chain_blocks ? " lean-guard=on"
                                                    : " lean-guard=on (inactive)")
                    : "")
             << (project_options.fast_guard && project_options.chain_blocks
                     ? " fast-guard=on" : "")
             << (project_options.indirect_chain && project_options.fast_guard &&
                         project_options.chain_blocks
                     ? " indirect-chain=on" : "")
             << (project_options.lean_pc && project_options.batch_accounting
                     ? " lean-pc=on" : "")
             << (project_options.lean_pc2 && project_options.batch_accounting
                     ? " lean-pc2=on" : "")
             << (project_options.bail_miss && project_options.batch_accounting
                     ? " bail-miss=on" : "")
             << (project_options.psq_gqr0 ? " psq-gqr0=on" : "")
             << (project_options.hot_layout ? " hot-layout=on" : "")
             << (project_options.pinned_args ? " pinned-args=on" : "")
             << (project_options.fault_access ? " fault-access=on" : "")
             << (project_options.leaf_blocks ? " leaf-blocks=on" : "")
             << (project_options.lean_chain ? " lean-chain=on" : "")
             << (project_options.so_static ? " so-static=on" : "")
             << (project_options.reloc_static ? " reloc-static=on" : "")
             << (project_options.fpr_local ? " fpr-local=on" : "")
             << (project_options.bswap_elide ? " bswap-elide=on" : "")
             << (project_options.multiword_pairs ? " multiword-pairs=on" : "")
             << (project_options.direct_imports
                     ? " direct-imports=" + std::to_string(summary.direct_import_sites) + " sites"
                     : std::string{})
             << (project_options.interpreter_only
                     ? " interpreter-only=on (no recompiled blocks)"
                     : "");
        if (!hot_order_path.empty())
            text << " hot-order=" << summary.hot_blocks << '/'
                 << project_options.hot_order.size()
                 << (hot_tiers ? " hot-tiers=on" : "");
        if (!edge_path.empty())
            text << " edge-sources=" << summary.instrumented_entries << '/'
                 << project_options.edge_sources.size();
        if (!successor_path.empty())
            text << " fused-entries=" << summary.fused_entries << '/'
                 << project_options.hot_successors.size();
        if (project_options.only_functions) {
            text << " only-functions=" << summary.functions_kept << '/'
                 << summary.functions_total;
        }
        text << '\n';
        for (const uint32_t hook : summary.uncovered_hooks) {
            text << "WARNING: hook " << std::hex << std::uppercase
                 << std::setw(8) << std::setfill('0') << hook << std::dec
                 << std::nouppercase
                 << " is inside a recompiled block; the runtime will refuse "
                    "it (hooks must sit at a block start)\n";
        }
        // --tar -: stdout carries the archive, the summary goes to stderr.
        (tar_path == "-" ? error : output) << text.str();
        return 0;
    } catch (const std::exception& exception) {
        error << "nwiiu-recompile: " << exception.what() << '\n';
        return 2;
    }
}
} // namespace nwiiu::recomp
