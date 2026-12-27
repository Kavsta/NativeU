// nxrw: print the [hle_hooks] rows of every rewrite-library function found in
// a raw big-endian .text image (runtime/rewrites.h patterns).
//   nwiiu_rewrite_scan <text.bin> <load address, hex>
#include "runtime/rewrites.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: %s <text.bin> <load address hex>\n", argv[0]);
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "cannot open %s\n", argv[1]);
        return 1;
    }
    const std::vector<uint8_t> text{std::istreambuf_iterator<char>(in), {}};
    const uint32_t base = static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 16));
    const auto hits = nwii::runtime::rewrites::scan(text.data(), text.size(), base);
    for (const auto& h : hits) std::printf("%s\n", h.row.c_str());
    std::fprintf(stderr, "%zu rewrite site(s)\n", hits.size());
    return 0;
}
