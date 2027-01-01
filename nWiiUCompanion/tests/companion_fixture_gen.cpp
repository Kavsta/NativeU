// Writes the generated unit of the synthetic module (companion_program.h) for companion_blocks_test.
#include "companion_program.h"

#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    nwiiu::companion::GenerateSummary summary;
    const std::string source = nwiiu::companion::generate_source(companion_program::list(),
                                                                 companion_program::texts(), summary);
    if (summary.blocks != 7 || summary.instructions != 18) {
        std::cerr << "companion fixture: expected 7 blocks / 18 instructions, got " << summary.blocks
                  << " / " << summary.instructions << '\n';
        return 1;
    }
    std::ofstream out(argv[1], std::ios::binary | std::ios::trunc);
    out << source;
    out.close();
    return out ? 0 : 1;
}
