#include "nwiiu/recomp/profile_extension.h"
#include "nwiiu/recomp/recompile_cli.h"

#include "nwiiu/analyzer/hash.h"
#include "nwiiu/analyzer/target.h"
#include "test_support.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
constexpr std::string_view kUsage =
    "usage: nwiiu-recompile [--config <profile.toml>] "
    "[--[no-]chain-blocks] [--[no-]batch-accounting] "
    "[--[no-]lean-guard] [--[no-]fast-guard] [--[no-]indirect-chain] [--[no-]lean-pc] [--[no-]lean-pc2] [--[no-]bail-miss] [--[no-]psq-gqr0] [--pinned-args] [--fault-access] [--leaf-blocks] [--lean-chain] [--so-static] [--reloc-static] [--fpr-local] [--bswap-elide] [--direct-imports] [--multiword-pairs] "
    "[--tar <file|->] [--interpreter-only] "
    "[--only-functions <pcs.txt> [--extend-profile <counts.txt> <blocks>]] [--extra-roots <seeds.txt>] "
    "[--[no-]hot-layout] [--hot-order <pcs.txt>] [--hot-tiers] "
    "[--edge-sources <pcs.txt> | --hot-successors <plan.txt>] "
    "<game.rpx> <output-directory>\n"
    "       nwiiu-recompile shader-extract --content <dir> --out <file.raw>\n"
    "       nwiiu-recompile shader-inspect --in <file.raw> [--id <hex>]\n";

std::string read_text(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

std::string quote(const std::filesystem::path& path) {
    return '"' + path.string() + '"';
}

int configure(const std::filesystem::path& build,
              std::string_view generated_program, std::string_view suffix,
              std::filesystem::path& log) {
    log = build.parent_path() / ("configure-" + std::string(suffix) + ".log");
    std::string command = quote(NWIIU_CMAKE_COMMAND) + " -S " +
                          quote(NWIIU_SOURCE_DIR) + " -B " + quote(build);
    if (!generated_program.empty()) {
        command += " -DNWIIU_GENERATED_PROGRAM=" +
                   quote(std::filesystem::path(generated_program));
    }
    command += " >" + quote(log) + " 2>&1";
    return std::system(command.c_str());
}

// Every regular file under `root`, by relative path, with its bytes.
std::map<std::string, std::string> tree_bytes(
    const std::filesystem::path& root) {
    std::map<std::string, std::string> files;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file()) {
            files[std::filesystem::relative(entry.path(), root).string()] =
                read_text(entry.path());
        }
    }
    return files;
}

void require_unchanged(const std::filesystem::path& output) {
    test::require(std::filesystem::is_directory(output),
                  "invalid input preserves output directory");
    test::require(read_text(output / "sentinel.txt") == "keep",
                  "invalid input preserves output contents");
    test::require(std::distance(std::filesystem::directory_iterator(output),
                               std::filesystem::directory_iterator{}) == 1,
                  "invalid input creates no output files");
}
} // namespace

int main() {
    test::TempDir temp;
    const auto fixture = temp.path() / "fixture.rpx";
    const auto bytes = test::build_test_rpx();
    test::write_bytes(fixture, bytes);
    const std::string fixture_argument = fixture.string();

    const auto protected_output = temp.path() / "protected";
    std::filesystem::create_directory(protected_output);
    std::ofstream(protected_output / "sentinel.txt") << "keep";
    const std::string protected_output_argument = protected_output.string();

    {
        std::ostringstream out;
        std::ostringstream error;
        const std::array<std::string_view, 0> arguments{};
        test::require(nwiiu::recomp::run_recompile_cli(
                          arguments, nwiiu::recomp::builtin_profile(), out, error) ==
                          2,
                      "no arguments returns usage error");
        test::require(out.str().empty(), "no arguments has no stdout");
        test::require(error.str() == kUsage, "no arguments exact usage");
        require_unchanged(protected_output);
    }

    {
        std::ostringstream out;
        std::ostringstream error;
        const std::array<std::string_view, 3> arguments{
            fixture_argument, protected_output_argument, "extra"};
        test::require(nwiiu::recomp::run_recompile_cli(
                          arguments, nwiiu::recomp::builtin_profile(), out, error) ==
                          2,
                      "extra arguments returns usage error");
        test::require(out.str().empty(), "extra arguments has no stdout");
        test::require(error.str() == kUsage, "extra arguments exact usage");
        require_unchanged(protected_output);
    }

    {
        const auto bad = temp.path() / "bad.rpx";
        const std::array<std::byte, 4> bad_bytes{};
        test::write_bytes(bad, bad_bytes);
        const std::string bad_argument = bad.string();
        std::ostringstream out;
        std::ostringstream error;
        const std::array<std::string_view, 2> arguments{
            bad_argument, protected_output_argument};
        test::require(nwiiu::recomp::run_recompile_cli(
                          arguments, nwiiu::recomp::builtin_profile(), out, error) ==
                          2,
                      "malformed RPX returns input error");
        test::require(out.str().empty(), "malformed RPX has no stdout");
        test::require(error.str() ==
                          "nwiiu-recompile: RPX validation error\n",
                      "malformed RPX exact diagnostic: " + error.str());
        require_unchanged(protected_output);
    }

    {
        std::ostringstream out;
        std::ostringstream error;
        const std::array<std::string_view, 2> arguments{
            fixture_argument, protected_output_argument};
        test::require(nwiiu::recomp::run_recompile_cli(
                          arguments, nwiiu::recomp::builtin_profile(), out, error) ==
                          2,
                      "production target rejects hash-mismatched RPX");
        test::require(out.str().empty(), "hash mismatch has no stdout");
        test::require(error.str() ==
                          "nwiiu-recompile: RPX validation error\n",
                      "hash mismatch exact diagnostic");
        require_unchanged(protected_output);
    }

    const std::string hash = nwiiu::analyzer::sha256_file(fixture);
    // A profile for the synthesized fixture: the same shape a real game gets,
    // pinned to this build so the loader still authenticates something.
    nwiiu::analyzer::GameConfig fixture_profile;
    fixture_profile.project_name = "Fixture";
    fixture_profile.target_prefix_override = "wwhd";
    fixture_profile.target = {"fixture", "fixture", 0, hash, 0x02000000,
                              "fixture title"};
    const auto generated = temp.path() / "generated";
    const std::string generated_argument = generated.string();
    {
        std::ostringstream out;
        std::ostringstream error;
        const std::array<std::string_view, 2> arguments{
            fixture_argument, generated_argument};
        test::require(nwiiu::recomp::run_recompile_cli(
                          arguments, fixture_profile, out, error) == 0,
                      "valid fixture recompiles");
        test::require(error.str().empty(), "valid fixture has no stderr");
        test::require(out.str() ==
                          "Title: fixture title\nRPX: " + hash +
                              "\nTargets: wwhd-native, wwhd-module"
                              "\nBlocks: 6\nInstructions: 6\nShards: 1\n"
                              "Options: chain-blocks=off batch-accounting=off\n",
                      "valid fixture deterministic summary: " + out.str());
        test::require(std::filesystem::is_regular_file(generated /
                                                       "program.cmake"),
                      "valid fixture emits project");
    }

    // tphd-perf --tar <file>: same summary on stdout, no output directory,
    // the archive holds the directory output's files under "<name>/".
    {
        const auto archive = temp.path() / "generated.tar";
        const auto never = temp.path() / "tar-only";
        const std::string archive_argument = archive.string();
        const std::string never_argument = never.string();
        std::ostringstream out;
        std::ostringstream error;
        const std::array<std::string_view, 4> arguments{
            "--tar", archive_argument, fixture_argument, never_argument};
        test::require(nwiiu::recomp::run_recompile_cli(
                          arguments, fixture_profile, out, error) == 0,
                      "--tar recompiles");
        test::require(out.str().find("Shards: 1\n") != std::string::npos,
                      "--tar <file> keeps the summary on stdout");
        test::require(!std::filesystem::exists(never), "--tar makes no output directory");
        const std::string tar = read_text(archive);
        for (const auto& [name, bytes] : tree_bytes(generated)) {
            const std::string member = "tar-only/" + name;
            const size_t at = tar.find(member);
            test::require(at != std::string::npos && at % 512 == 0,
                          "--tar member header for " + name);
            test::require(tar.compare(at + 512, bytes.size(), bytes) == 0,
                          "--tar member bytes for " + name);
        }
        std::ostringstream missing_out;
        std::ostringstream missing_error;
        const std::array<std::string_view, 1> missing{"--tar"};
        test::require(nwiiu::recomp::run_recompile_cli(missing, fixture_profile,
                                                       missing_out, missing_error) == 2 &&
                          missing_error.str() == kUsage,
                      "--tar without a value is a usage error");
    }

    // The profile's [generator] table sets the defaults of --chain-blocks /
    // --batch-accounting: the same bytes as the flags, and --no-* restores
    // the plain output.
    {
        const auto run = [&](const nwiiu::analyzer::GameConfig& profile,
                             std::vector<std::string_view> flags,
                             const std::filesystem::path& output) {
            const std::string output_argument = output.string();
            flags.push_back(fixture_argument);
            flags.push_back(output_argument);
            std::ostringstream out;
            std::ostringstream error;
            const int code =
                nwiiu::recomp::run_recompile_cli(flags, profile, out, error);
            return std::pair{code, out.str()};
        };
        nwiiu::analyzer::GameConfig chained_profile = fixture_profile;
        chained_profile.generator_chain_blocks = true;
        chained_profile.generator_batch_accounting = true;

        const auto by_flags = temp.path() / "by-flags";
        const auto [flags_code, flags_out] =
            run(fixture_profile, {"--chain-blocks", "--batch-accounting"},
                by_flags);
        test::require(flags_code == 0, "flags recompile");
        test::require(flags_out.find("Options: chain-blocks=on "
                                     "batch-accounting=on\n") !=
                          std::string::npos,
                      "flags reported: " + flags_out);

        const auto by_profile = temp.path() / "by-profile";
        const auto [profile_code, profile_out] =
            run(chained_profile, {}, by_profile);
        test::require(profile_code == 0, "profile defaults recompile");
        test::require(profile_out == flags_out,
                      "profile defaults report the same options");
        test::require(tree_bytes(by_profile) == tree_bytes(by_flags),
                      "profile defaults generate the flags' bytes");
        test::require(tree_bytes(by_profile) != tree_bytes(generated),
                      "chained output differs from the plain output");

        const auto forced_off = temp.path() / "forced-off";
        const auto [off_code, off_out] =
            run(chained_profile, {"--no-chain-blocks", "--no-batch-accounting"},
                forced_off);
        test::require(off_code == 0, "--no-* recompile");
        test::require(off_out.find("Options: chain-blocks=off "
                                   "batch-accounting=off\n") !=
                          std::string::npos,
                      "--no-* reported: " + off_out);
        test::require(tree_bytes(forced_off) == tree_bytes(generated),
                      "--no-* overrides the profile back to the plain output");

        // pm19 --lean-guard: reported only when on; the profile key and
        // --no-lean-guard follow the same override rules.
        const auto [lean_code, lean_out] =
            run(fixture_profile,
                {"--chain-blocks", "--batch-accounting", "--lean-guard"},
                temp.path() / "lean");
        test::require(lean_code == 0 &&
                          lean_out.find("Options: chain-blocks=on "
                                        "batch-accounting=on lean-guard=on\n") !=
                              std::string::npos,
                      "--lean-guard reported: " + lean_out);
        // pinregs --pinned-args: reported only when on; needs the three
        // flavour options (the generator refuses it otherwise).
        const auto [pin_code, pin_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard",
             "--pinned-args"},
            temp.path() / "pinned");
        test::require(pin_code == 0 &&
                          pin_out.find("lean-guard=on pinned-args=on\n") !=
                              std::string::npos &&
                          lean_out.find("pinned-args") == std::string::npos,
                      "--pinned-args reported: " + pin_out);
        // nxpc2 --lean-pc2: reported only when on (implies --lean-pc); the
        // registry names it for the NX boot log; off = the lean-pc bytes.
        const auto [pc2_code, pc2_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard", "--fast-guard",
             "--lean-pc", "--lean-pc2"},
            temp.path() / "pc2");
        const auto [pc1_code, pc1_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard", "--fast-guard",
             "--lean-pc", "--no-lean-pc2"},
            temp.path() / "pc1");
        test::require(pc2_code == 0 && pc1_code == 0 &&
                          pc2_out.find(" lean-pc=on lean-pc2=on") != std::string::npos &&
                          pc1_out.find("lean-pc2") == std::string::npos,
                      "--lean-pc2 reported: " + pc2_out);
        {
            std::ifstream reg(temp.path() / "pc2" / "registry.cpp");
            const std::string text{std::istreambuf_iterator<char>(reg), {}};
            std::ifstream reg1(temp.path() / "pc1" / "registry.cpp");
            const std::string text1{std::istreambuf_iterator<char>(reg1), {}};
            test::require(text.find("nwiiu_export_codegen() { return \"lean_pc2\"; }") != std::string::npos &&
                              text1.find("nwiiu_export_codegen") == std::string::npos,
                          "registry names lean_pc2 only when on");
        }
        const auto [pin_bad_code, pin_bad_out] = run(
            fixture_profile, {"--chain-blocks", "--pinned-args"},
            temp.path() / "pinned-bad");
        test::require(pin_bad_code != 0,
                      "--pinned-args alone is refused: " + pin_bad_out);
        // nxfault --fault-access: reported only when on; needs --pinned-args.
        const auto [fa_code, fa_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard",
             "--pinned-args", "--fault-access"},
            temp.path() / "fault");
        test::require(fa_code == 0 &&
                          fa_out.find("pinned-args=on fault-access=on\n") !=
                              std::string::npos &&
                          pin_out.find("fault-access") == std::string::npos,
                      "--fault-access reported: " + fa_out);
        const auto [fa_bad_code, fa_bad_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard",
             "--fault-access"},
            temp.path() / "fault-bad");
        test::require(fa_bad_code != 0,
                      "--fault-access without --pinned-args is refused: " + fa_bad_out);
        // nxleafblk --leaf-blocks (needs --fault-access) / --lean-chain (needs --pinned-args): reported only when on.
        const auto [lb_code, lb_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard",
             "--pinned-args", "--fault-access", "--leaf-blocks", "--lean-chain"},
            temp.path() / "leaf");
        test::require(lb_code == 0 &&
                          lb_out.find("fault-access=on leaf-blocks=on lean-chain=on\n") != std::string::npos &&
                          fa_out.find("leaf-blocks") == std::string::npos &&
                          fa_out.find("lean-chain") == std::string::npos,
                      "--leaf-blocks / --lean-chain reported: " + lb_out);
        const auto [lb_bad_code, lb_bad_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard",
             "--pinned-args", "--leaf-blocks"},
            temp.path() / "leaf-bad");
        test::require(lb_bad_code != 0,
                      "--leaf-blocks without --fault-access is refused: " + lb_bad_out);
        const auto [lc_bad_code, lc_bad_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard", "--lean-chain"},
            temp.path() / "lean-bad");
        test::require(lc_bad_code != 0,
                      "--lean-chain without --pinned-args is refused: " + lc_bad_out);
        // nxleafblk --so-static / --reloc-static: reported only when on.
        const auto [ss_code, ss_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard", "--pinned-args", "--so-static", "--reloc-static"},
            temp.path() / "so-static");
        test::require(ss_code == 0 && ss_out.find("pinned-args=on so-static=on reloc-static=on\n") != std::string::npos &&
                          lb_out.find("so-static") == std::string::npos,
                      "--so-static / --reloc-static reported: " + ss_out);
        // nxfpr --fpr-local (needs --leaf-blocks): reported only when on.
        const auto [fl_code, fl_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard",
             "--pinned-args", "--fault-access", "--leaf-blocks", "--fpr-local"},
            temp.path() / "fpr-local");
        test::require(fl_code == 0 && fl_out.find("leaf-blocks=on fpr-local=on\n") != std::string::npos &&
                          lb_out.find("fpr-local") == std::string::npos,
                      "--fpr-local reported: " + fl_out);
        const auto [fl_bad_code, fl_bad_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard",
             "--pinned-args", "--fault-access", "--fpr-local"},
            temp.path() / "fpr-local-bad");
        test::require(fl_bad_code != 0, "--fpr-local without --leaf-blocks is refused: " + fl_bad_out);
        // nxbswap --bswap-elide (needs --leaf-blocks): reported only when on.
        const auto [bs_code, bs_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard",
             "--pinned-args", "--fault-access", "--leaf-blocks", "--fpr-local", "--bswap-elide"},
            temp.path() / "bswap-elide");
        test::require(bs_code == 0 && bs_out.find("fpr-local=on bswap-elide=on\n") != std::string::npos &&
                          fl_out.find("bswap-elide") == std::string::npos,
                      "--bswap-elide reported: " + bs_out);
        const auto [bs_bad_code, bs_bad_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard", "--pinned-args", "--fault-access", "--bswap-elide"},
            temp.path() / "bswap-elide-bad");
        test::require(bs_bad_code != 0, "--bswap-elide without --leaf-blocks is refused: " + bs_bad_out);
        // nximport --direct-imports (needs --pinned-args): reported with the site count; off = same bytes.
        const auto [di_code, di_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard", "--pinned-args", "--direct-imports"},
            temp.path() / "dimport");
        test::require(di_code == 0 && di_out.find("pinned-args=on direct-imports=") != std::string::npos &&
                          di_out.find(" sites\n") != std::string::npos &&
                          ss_out.find("direct-imports") == std::string::npos,
                      "--direct-imports reported: " + di_out);
        const auto [di_bad_code, di_bad_out] = run(
            fixture_profile,
            {"--chain-blocks", "--batch-accounting", "--lean-guard", "--direct-imports"},
            temp.path() / "dimport-bad");
        test::require(di_bad_code != 0,
                      "--direct-imports without --pinned-args is refused: " + di_bad_out);
        nwiiu::analyzer::GameConfig lean_profile = chained_profile;
        lean_profile.generator_lean_guard = true;
        const auto [lp_code, lp_out] =
            run(lean_profile, {}, temp.path() / "lean-profile");
        test::require(lp_code == 0 &&
                          lp_out.find("lean-guard=on\n") != std::string::npos,
                      "profile lean_guard reported: " + lp_out);
        const auto [ln_code, ln_out] =
            run(lean_profile, {"--no-lean-guard"}, temp.path() / "lean-no");
        test::require(ln_code == 0 &&
                          ln_out.find("lean-guard") == std::string::npos,
                      "--no-lean-guard overrides the profile: " + ln_out);
        test::require(tree_bytes(temp.path() / "lean-no") ==
                          tree_bytes(by_flags),
                      "--no-lean-guard generates the unflagged bytes");

        // hotcold --hot-layout: only program.cmake changes (the shard objects
        // get NWII_HOT_LAYOUT=1); the profile key and --no-hot-layout follow
        // the override rules.
        {
            const auto hl = temp.path() / "hot-layout";
            const auto [hl_code, hl_out] =
                run(fixture_profile, {"--chain-blocks", "--batch-accounting", "--hot-layout"}, hl);
            test::require(hl_code == 0 &&
                              hl_out.find("batch-accounting=on hot-layout=on\n") != std::string::npos,
                          "--hot-layout reported: " + hl_out);
            auto hl_tree = tree_bytes(hl);
            auto plain_tree = tree_bytes(by_flags);
            const std::string hl_cmake = hl_tree.at("program.cmake");
            test::require(hl_cmake == plain_tree.at("program.cmake") +
                                          "target_compile_definitions(wwhd-recompiled PRIVATE "
                                          "NWII_HOT_LAYOUT=1)\n",
                          "--hot-layout adds one compile definition for the shard objects");
            hl_tree.erase("program.cmake");
            plain_tree.erase("program.cmake");
            test::require(hl_tree == plain_tree, "--hot-layout leaves every generated source alone");
            nwiiu::analyzer::GameConfig hl_profile = chained_profile;
            hl_profile.generator_hot_layout = true;
            const auto [hp_code, hp_out] = run(hl_profile, {}, temp.path() / "hl-profile");
            test::require(hp_code == 0 && tree_bytes(temp.path() / "hl-profile") == tree_bytes(hl),
                          "profile hot_layout generates the flag's bytes");
            const auto [hn_code, hn_out] =
                run(hl_profile, {"--no-hot-layout"}, temp.path() / "hl-no");
            test::require(hn_code == 0 && hn_out.find("hot-layout") == std::string::npos &&
                              tree_bytes(temp.path() / "hl-no") == tree_bytes(by_flags),
                          "--no-hot-layout overrides the profile back to the unflagged bytes");
        }
        // hotcold --hot-order: the listed order, reduced to recompiled block
        // starts (first mention wins), as Mach-O and ELF symbol lists; the
        // listed blocks carry NWII_HOT_BLOCK and program.cmake wires the
        // Mach-O order file. The fixture's blocks are 02000000..02000014.
        {
            const auto list = temp.path() / "hot.txt";
            {
                std::ofstream out(list);
                out << "# profile order\n0200000C 91\n02000000 7\n0200000C 3\n"
                       "02000002 1\n0FFFFFF0 5\n02000014\n";
            }
            const std::string list_argument = list.string();
            const auto ho = temp.path() / "hot-order";
            const auto [ho_code, ho_out] =
                run(fixture_profile,
                    {"--chain-blocks", "--batch-accounting", "--hot-order", list_argument}, ho);
            test::require(ho_code == 0 && ho_out.find(" hot-order=3/6\n") != std::string::npos,
                          "--hot-order reports blocks kept / PCs listed: " + ho_out);
            const auto ho_tree = tree_bytes(ho);
            test::require(ho_tree.at("hot_order.txt") ==
                              "_recomp_0200000C\n_recomp_02000000\n_recomp_02000014\n",
                          "Mach-O order file: listed order, blocks only, no repeats: " +
                              ho_tree.at("hot_order.txt"));
            test::require(ho_tree.at("hot_order.elf.txt") ==
                              "recomp_0200000C\nrecomp_02000000\nrecomp_02000014\n",
                          "ELF symbol list in the same order");
            const std::string& cmake = ho_tree.at("program.cmake");
            test::require(cmake.find("LINKER:-order_file,${CMAKE_CURRENT_LIST_DIR}/hot_order.txt") !=
                                  std::string::npos &&
                              cmake.find("if(APPLE)") != std::string::npos &&
                              cmake.find("NWII_HOT_LAYOUT") == std::string::npos,
                          "program.cmake links with the order file on Apple only");
            const std::string& shard = ho_tree.at("block_0000.cpp");
            size_t marks = 0;
            for (size_t at = shard.find("NWII_HOT_BLOCK void recomp_"); at != std::string::npos;
                 at = shard.find("NWII_HOT_BLOCK void recomp_", at + 1))
                ++marks;
            test::require(marks == 3 &&
                              shard.find("extern \"C\" NWII_HOT_BLOCK void recomp_0200000C(") !=
                                  std::string::npos &&
                              shard.find("extern \"C\" void recomp_02000004(") != std::string::npos &&
                              shard.find("#include \"runtime/hot_layout.h\"") != std::string::npos,
                          "exactly the listed blocks carry NWII_HOT_BLOCK");
            const auto none = temp.path() / "hot-none.txt";
            {
                std::ofstream out(none);
                out << "0FFFFFF0\n";
            }
            const std::string none_argument = none.string();
            const auto [hz_code, hz_out] =
                run(fixture_profile,
                    {"--chain-blocks", "--batch-accounting", "--hot-order", none_argument},
                    temp.path() / "hot-zero");
            test::require(hz_code == 0 && hz_out.find(" hot-order=0/1\n") != std::string::npos &&
                              tree_bytes(temp.path() / "hot-zero") == tree_bytes(by_flags),
                          "a list without recompiled blocks leaves the output unchanged");
            // nxcode --hot-tiers: the third column picks the mark (tiers 0/1
            // NWII_HOT_BLOCK, 2+ NWII_WARM_BLOCK) and hot_sections.ld lists
            // tiers 0/1 in file order; tier 2 stays out of it. Without the
            // flag the same file gives the untiered hotcold output.
            const auto tiered = temp.path() / "hot-tiers.txt";
            {
                std::ofstream out(tiered);
                out << "# PC ppm tier\n02000014 500000 0\n0FFFFFF0 1 0\n02000000 300000 1\n"
                       "0200000C 10 2\n02000014 9 2\n";
            }
            const std::string tiered_argument = tiered.string();
            const auto ht = temp.path() / "hot-tiered";
            const auto [ht_code, ht_out] =
                run(fixture_profile,
                    {"--chain-blocks", "--batch-accounting", "--hot-order", tiered_argument,
                     "--hot-tiers"},
                    ht);
            test::require(ht_code == 0 &&
                              ht_out.find(" hot-order=3/5 hot-tiers=on\n") != std::string::npos,
                          "--hot-tiers reported: " + ht_out);
            const auto ht_tree = tree_bytes(ht);
            test::require(ht_tree.at("hot_sections.ld") ==
                              "  *(SORT_BY_NAME(.text.hot.nwii_t0_*))\n"
                              "  *(SORT_BY_NAME(.text.hot.nwii_t1_*))\n",
                          "hot_sections.ld = one sorted statement per tier: " +
                              ht_tree.at("hot_sections.ld"));
            test::require(ht_tree.at("hot_order.elf.txt") ==
                              "recomp_02000014\nrecomp_02000000\nrecomp_0200000C\n",
                          "ELF order keeps every tier");
            const std::string& tshard = ht_tree.at("block_0000.cpp");
            test::require(
                tshard.find("extern \"C\" NWII_HOT_BLOCK void nwii_t0_recomp_02000014(") != std::string::npos &&
                    tshard.find("NWII_TIER_ALIAS(recomp_02000014, nwii_t0_recomp_02000014)") !=
                        std::string::npos &&
                    tshard.find("extern \"C\" NWII_HOT_BLOCK void nwii_t1_recomp_02000000(") !=
                        std::string::npos &&
                    tshard.find("NWII_TIER_ALIAS(recomp_02000000, nwii_t1_recomp_02000000)") !=
                        std::string::npos &&
                    tshard.find("NWII_TIER_ALIAS(recomp_0200000C") == std::string::npos &&
                    tshard.find("extern \"C\" NWII_WARM_BLOCK void recomp_0200000C(") !=
                        std::string::npos &&
                    tshard.find("extern \"C\" void recomp_02000004(") != std::string::npos,
                "tiers 0/1 hot, tier 2 warm, unlisted plain");
            const auto [hu_code, hu_out] =
                run(fixture_profile,
                    {"--chain-blocks", "--batch-accounting", "--hot-order", tiered_argument},
                    temp.path() / "hot-untiered");
            const auto hu_tree = tree_bytes(temp.path() / "hot-untiered");
            test::require(hu_code == 0 && hu_tree.count("hot_sections.ld") == 0 &&
                              hu_tree.at("block_0000.cpp").find("NWII_WARM_BLOCK") ==
                                  std::string::npos,
                          "without --hot-tiers the tier column is ignored");
            const auto bad = temp.path() / "hot-bad.txt";
            {
                std::ofstream out(bad);
                out << "02000000\n";
            }
            const std::string bad_argument = bad.string();
            const auto [hb_code, hb_out] =
                run(fixture_profile,
                    {"--chain-blocks", "--hot-order", bad_argument, "--hot-tiers"},
                    temp.path() / "hot-bad");
            test::require(hb_code != 0, "--hot-tiers refuses a list without the tier column");
            const auto [hn2_code, hn2_out] =
                run(fixture_profile, {"--chain-blocks", "--hot-tiers"}, temp.path() / "hot-noorder");
            test::require(hn2_code != 0, "--hot-tiers needs --hot-order");
        }

        // wwhd2 --interpreter-only: reported, no shard emitted, the rest of
        // the project (runner, registry, module, program.cmake) is.
        const auto interp = temp.path() / "interp";
        const auto [io_code, io_out] =
            run(fixture_profile, {"--interpreter-only"}, interp);
        test::require(io_code == 0 &&
                          io_out.find("\nBlocks: 0\nInstructions: 0\nShards: 0\n") !=
                              std::string::npos &&
                          io_out.find(" interpreter-only=on (no recompiled blocks)\n") !=
                              std::string::npos,
                      "--interpreter-only reported: " + io_out);
        test::require(!std::filesystem::exists(interp / "block_0000.cpp") &&
                          std::filesystem::is_regular_file(interp / "main.cpp") &&
                          std::filesystem::is_regular_file(interp / "program.cmake"),
                      "--interpreter-only emits the project without shards");

        // wwhd2 --only-functions: an exec-profile style list keeps a subset.
        const auto list = temp.path() / "pcs.txt";
        std::ofstream(list) << "# exec profile\n02000000 17\n\n";
        const std::string list_argument = list.string();
        const auto [of_code, of_out] =
            run(fixture_profile, {"--only-functions", list_argument}, temp.path() / "only");
        test::require(of_code == 0 && of_out.find(" only-functions=") != std::string::npos &&
                          of_out.find("\nBlocks: 6\n") == std::string::npos,
                      "--only-functions reported and keeps fewer blocks: " + of_out);
        const auto [same_code, same_out] =
            run(fixture_profile, {"--only-functions", list_argument, "--extend-profile",
                                  list_argument, "5"}, temp.path() / "extend");
        test::require(same_code == 0 && same_out.find(" only-functions=") != std::string::npos,
                      "accepted profile extension: " + same_out);
        nwiiu::analyzer::Analysis mock;
        for (uint32_t a : {0x100u, 0x200u, 0x300u, 0x400u}) {
            auto& f = mock.functions[a];
            f.start = a;
            f.end = a + 32;
            f.basic_blocks.resize(a == 0x400 ? 9 : 2);
        }
        std::set<uint32_t> keep{0x104};
        std::istringstream counts("100 900\n200 12\n300 8\n304 6\n400 600\n500 200\n");
        nwiiu::recomp::extend_profile(mock, counts, 2, keep);
        test::require(keep == std::set<uint32_t>({0x104, 0x300}),
                      "preserve base and aggregate by function under a hard block limit");
        const auto [invalid_code, invalid_out] =
            run(fixture_profile, {"--extend-profile", list_argument, "0"}, temp.path() / "no-base");
        test::require(invalid_code == 2, "reject invalid profile extension budget");
        const auto bad = temp.path() / "bad.txt";
        std::ofstream(bad) << "nothex\n";
        const std::string bad_argument = bad.string();
        const auto [bad_code, bad_out] =
            run(fixture_profile, {"--only-functions", bad_argument}, temp.path() / "bad-out");
        test::require(bad_code == 2, "--only-functions with a bad line fails");
    }

    std::filesystem::path log;
    test::require(configure(temp.path() / "build-unset", {}, "unset", log) == 0,
                  "root configures without generated program");

    test::require(configure(temp.path() / "build-relative",
                            "relative-generated", "relative", log) != 0,
                  "root rejects relative generated program");
    test::require(read_text(log).find(
                      "NWIIU_GENERATED_PROGRAM must be an absolute path") !=
                      std::string::npos,
                  "relative generated program diagnostic");

    const auto missing = temp.path() / "missing";
    test::require(configure(temp.path() / "build-missing", missing.string(),
                            "missing", log) != 0,
                  "root rejects missing generated program");
    test::require(read_text(log).find(
                      "NWIIU_GENERATED_PROGRAM does not contain program.cmake") !=
                      std::string::npos,
                  "missing generated program diagnostic");

    test::require(configure(temp.path() / "build-generated", generated.string(),
                            "generated", log) == 0,
                  "root includes generated program");
}
