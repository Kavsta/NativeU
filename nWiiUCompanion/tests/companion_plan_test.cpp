// asa-unityperf: block planning, the block list format and the generator's refusals (plan.h,
// generate.h). Synthetic code only.
#undef NDEBUG
#include "companion_program.h"
#include "test_support.h"

#include <sstream>

namespace {
using namespace nwiiu::companion;

std::vector<uint8_t> to_bytes(const std::vector<uint32_t>& words) {
    std::vector<uint8_t> out;
    for (const uint32_t w : words)
        for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(w >> s));
    return out;
}

constexpr uint32_t kNop = 0x60000000, kBlr = 0x4E800020, kBctr = 0x4E800420;

void test_decode() {
    test::require(is_control_transfer(0x48000010) && is_control_transfer(0x41820008) &&
                  is_control_transfer(kBlr) && is_control_transfer(kBctr) && is_control_transfer(0x4E800021),
                  "b, bc, blr, bctr, blrl are control transfers");
    test::require(!is_control_transfer(kNop) && !is_control_transfer(0x7C632214) &&
                  !is_control_transfer(0x4C000182) /* crxor: opcode 19, another xo */ &&
                  !is_control_transfer(0x44000002) /* sc */, "other instructions are not");
    int64_t target = 0;
    test::require(relative_target(0x48000010, 0x100, target) && target == 0x110, "b forward");
    test::require(relative_target(0x4BFFFFF0, 0x100, target) && target == 0xF0, "b backward");
    test::require(relative_target(0x4200FFF8, 0x14, target) && target == 0xC, "bc backward");
    test::require(relative_target(0x4BFFFF00, 0x10, target) && target == -0xF0, "a target before the text");
    test::require(!relative_target(0x48000012, 0x100, target) && !relative_target(kBlr, 0, target) &&
                  !relative_target(kNop, 0, target), "absolute and indirect branches have no relative target");
}

void test_valid_block() {
    const auto text = to_bytes({kNop, kNop, 0x48000008, kNop, kBlr});
    test::require(valid_block(text, {0, 3}) && valid_block(text, {12, 2}) && valid_block(text, {8, 1}),
                  "a transfer may end a block");
    test::require(!valid_block(text, {0, 4}) && !valid_block(text, {8, 2}), "a transfer inside a block is refused");
    test::require(!valid_block(text, {0, 0}) && !valid_block(text, {2, 1}) && !valid_block(text, {16, 2}) &&
                  !valid_block(text, {20, 1}) && !valid_block(text, {0xFFFFFFFC, 1}), "empty, unaligned, out of range");
    const auto longer = to_bytes(std::vector<uint32_t>(70, kNop));
    test::require(valid_block(longer, {0, 64}) && !valid_block(longer, {0, 65}), "64 instructions at most");
}

void test_plan() {
    // 0: nop nop b+8 | 12: (cold) | 16: nop nop blr | 28: nop (never hit) | 32: nop nop
    const auto text = to_bytes({kNop, kNop, 0x48000008, kNop, kNop, kNop, kBlr, kNop, kNop, kNop});
    std::map<uint32_t, uint64_t> hits{{0, 5}, {4, 5}, {8, 5}, {16, 5}, {20, 5}, {24, 5}};
    auto blocks = plan_blocks(text, hits, 1);
    test::require(blocks == std::vector<Block>{{0, 3}, {16, 3}}, "runs end at transfers; the branch target starts one");
    // An entry in the middle of a run (other hit count) starts a block there.
    hits[4] = 9; hits[8] = 9;
    blocks = plan_blocks(text, hits, 1);
    test::require(blocks == std::vector<Block>{{0, 1}, {4, 2}, {16, 3}}, "a hit-count step is an entry");
    // min_hits drops cold instructions; the run ends before them.
    hits = {{0, 5}, {4, 5}, {8, 1}, {16, 5}, {20, 5}, {24, 5}};
    blocks = plan_blocks(text, hits, 2);
    test::require(blocks == std::vector<Block>{{0, 2}, {16, 3}}, "cold code ends a run");
    test::require(plan_blocks(text, hits, 6).empty() && plan_blocks(text, {}, 1).empty(), "nothing hot, no blocks");
    test::require(plan_blocks(text, hits, 0) == plan_blocks(text, hits, 1), "min_hits 0 means 1");
    // Hits outside the text, unaligned or at the last partial word are ignored.
    hits = {{2, 9}, {36, 7}, {40, 7}, {400, 7}};
    blocks = plan_blocks(text, hits, 1);
    test::require(blocks == std::vector<Block>{{36, 1}}, "only aligned hits inside the text count");
    // A branch target inside a hot run splits it (a loop head), also backwards.
    const auto loop = to_bytes({kNop, kNop, kNop, 0x4200FFF8 /* bdnz -8 -> +4 */, kNop});
    hits = {{0, 3}, {4, 3}, {8, 3}, {12, 3}, {16, 3}};
    blocks = plan_blocks(loop, hits, 1);
    test::require(blocks == std::vector<Block>{{0, 1}, {4, 3}, {16, 1}}, "a loop head starts a block");
    // A branch to a cold or outside target adds nothing.
    const auto away = to_bytes({0x48000100, kNop});
    test::require(plan_blocks(away, {{0, 3}}, 1) == std::vector<Block>{{0, 1}}, "a target outside the text is ignored");
    // 150 straight instructions: 64 + 64 + 22, contiguous.
    const auto run = to_bytes(std::vector<uint32_t>(150, kNop));
    hits.clear();
    for (uint32_t i = 0; i < 150; ++i) hits[i * 4] = 2;
    blocks = plan_blocks(run, hits, 1);
    test::require(blocks == std::vector<Block>{{0, 64}, {256, 64}, {512, 22}}, "long runs split at 64");
    // Every planned block is a valid block, sorted and disjoint.
    uint64_t floor = 0;
    for (const auto& block : blocks) {
        test::require(valid_block(run, block) && block.offset >= floor, "planned blocks are valid, sorted, disjoint");
        floor = uint64_t{block.offset} + block.count * 4;
    }
}

bool refuses(const std::string& text) {
    std::istringstream in(text);
    try {
        static_cast<void>(read_blocks(in));
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

void test_list_format() {
    const std::string digest_a(64, 'a'), digest_b(64, 'b');
    const std::vector<ModuleBlocks> list{{"Assembly-CSharp_dll", digest_a, 0x400, {{0, 3}, {0x10, 64}, {0x3FC, 1}}},
                                         {"mscorlib_dll", digest_b, 0x20, {}}};
    std::ostringstream out;
    write_blocks(out, list);
    std::istringstream in(out.str());
    const auto back = read_blocks(in);
    test::require(back.size() == 2 && back[0].name == list[0].name && back[0].sha256 == digest_a &&
                  back[0].text_size == 0x400 && back[0].blocks == list[0].blocks && back[1].blocks.empty() &&
                  back[1].name == "mscorlib_dll" && back[1].text_size == 0x20, "write then read is the same list");
    test::require(out.str().find("0x") == std::string::npos, "offsets are bare hex");
    const std::string head = "nwiiu-companion-blocks 1\n";
    const std::string module = "module m " + digest_a + " 64\n";
    test::require(!refuses(head) && !refuses(head + module) && !refuses(head + module + "0 1\n3c 1\n"), "valid lists");
    test::require(refuses("") && refuses("nwiiu-companion-blocks 2\n") && refuses("other 1\n"), "magic and version");
    test::require(refuses(head + "0 1\n"), "a block before any module");
    test::require(refuses(head + module + module), "a repeated module");
    test::require(refuses(head + "module m " + std::string(63, 'a') + " 64\n") &&
                  refuses(head + "module m " + std::string(64, 'G') + " 64\n") &&
                  refuses(head + "module ../m " + digest_a + " 64\n") &&
                  refuses(head + "module m " + digest_a + " 63\n") && refuses(head + "module m " + digest_a + "\n"),
                  "bad module lines");
    test::require(refuses(head + module + "0 0\n") && refuses(head + module + "0 65\n") &&
                  refuses(head + module + "2 1\n") && refuses(head + module + "3c 2\n") &&
                  refuses(head + module + "40 1\n") && refuses(head + module + "0\n") &&
                  refuses(head + module + "zz 1\n") && refuses(head + module + "0 x\n") &&
                  refuses(head + module + "100000000 1\n"), "bad block lines");
    test::require(refuses(head + module + "8 2\n8 1\n") && refuses(head + module + "8 2\nc 1\n") &&
                  refuses(head + module + "8 1\n4 1\n") && !refuses(head + module + "8 2\n10 1\n"),
                  "blocks must be sorted and disjoint");
}

void test_generate() {
    using namespace companion_program;
    GenerateSummary ok;
    const std::string source = generate_source(list(), texts(), ok);
    test::require(ok.modules == 1 && ok.blocks == 7 && ok.instructions == 18 && ok.invalid == 0 && ok.routed == 0 &&
                  ok.unsupported == 0 && ok.stale_modules == 0 && ok.missing_modules == 0, "the synthetic module");
    test::require(source.find("nwii_companion_04000000") != std::string::npos &&
                  source.find("nwii_companion_04000054_v") != std::string::npos &&
                  source.find("companion_catalog() = kCompanionBlocks") != std::string::npos &&
                  source.find("relocated_branch_target") != std::string::npos, "blocks, verifying entries, catalog");

    auto stale = list();
    stale[0].sha256 = std::string(64, 'b');
    GenerateSummary s1;
    const std::string none = generate_source(stale, texts(), s1);
    test::require(s1.stale_modules == 1 && s1.blocks == 0 && none.find("companion_catalog() =") == std::string::npos,
                  "another module digest generates nothing and registers nothing");
    auto resized = list();
    resized[0].text_size = 0x84;
    GenerateSummary s2;
    static_cast<void>(generate_source(resized, texts(), s2));
    test::require(s2.stale_modules == 1 && s2.blocks == 0, "another text size is stale too");
    auto renamed = list();
    renamed[0].name = "absent";
    GenerateSummary s3;
    static_cast<void>(generate_source(renamed, texts(), s3));
    test::require(s3.missing_modules == 1 && s3.blocks == 0, "a module that is not there");

    auto odd = list();
    odd[0].blocks = {{0, 3}, {12, 4} /* bdnz inside */, {24, 3}, {32, 2} /* ends at the routed bl */,
                     {36, 2} /* routed bl first, not last */, {0x7C, 2} /* past the end */};
    GenerateSummary s4;
    static_cast<void>(generate_source(odd, texts(), s4));
    test::require(s4.blocks == 3 && s4.invalid == 3 && s4.routed == 0, "ranges that are not straight-line");
    auto routed_texts = texts();
    routed_texts.at("synthetic").branch_overrides.emplace(kText + 28, kFunction);
    GenerateSummary s5;
    static_cast<void>(generate_source(list(), routed_texts, s5));
    test::require(s5.routed == 1 && s5.blocks == 6, "a routed site inside a block is left out");
    auto bad_code = texts();
    bad_code.at("synthetic").bytes[0] = 0x00;  // opcode 0: no such instruction
    GenerateSummary s6;
    static_cast<void>(generate_source(list(), bad_code, s6));
    test::require(s6.unsupported == 1 && s6.blocks == 6, "an instruction the generator refuses skips its block only");
}
}

int main() {
    test_decode();
    test_valid_block();
    test_plan();
    test_list_format();
    test_generate();
    std::puts("companion_plan_test ok");
    return 0;
}
