#include "trace_kernels.h"

#include <fstream>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    std::ofstream out(argv[1]);
    for (const auto* prefix : {"plain", "fast", "train"}) {
        const auto opt = kernels::options(prefix);
        for (const auto& [pc, words] : kernels::blocks)
            out << nwiiu::recomp::generate_native_block(
                opt.chain_targets.at(pc).symbol, pc, words, {}, opt);
    }
    out.close();
    return out ? 0 : 1;
}
