// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER. Generator of the compiled-ahead stream-out kernels (yexp_so_cpu.h, YEXP_SO_AOT):
// compiles each Latte vertex program given (raw little-endian program words, e.g. the census dump of the game's
// stream-out programs) with yexp_so::compile and writes one C++ file with the kernels of all accepted ones.
// The programs and the generated file are game data: keep both outside the repository (local/so_aot is gitignored;
// the build picks up local/so_aot/so_aot_kernels.cpp when it exists).
// Usage: tools/swhdbase/gen_so_aot.sh OUT.cpp PROGRAM.bin...
#include "yexp_so_cpu.h"

#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s OUT.cpp PROGRAM.bin...\n", argv[0]);
        return 2;
    }
    std::vector<yexp_so::KernelPtr> keep;
    std::vector<const yexp_so::Kernel*> ks;
    int refused = 0;
    for (int i = 2; i < argc; i++) {
        FILE* f = fopen(argv[i], "rb");
        if (!f) {
            fprintf(stderr, "%s: cannot read\n", argv[i]);
            return 1;
        }
        std::vector<uint8_t> b(65536);
        b.resize(fread(b.data(), 1, b.size(), f));
        fclose(f);
        std::string why;
        auto k = yexp_so::compile(b.data(), uint32_t(b.size()), &why);
        if (!k) {
            printf("%s refused by the compiler: %s\n", argv[i], why.c_str());
            refused++;
            continue;
        }
        printf("%s kernel %016llx\n", argv[i], (unsigned long long)yexp_so::kernel_hash(*k));
        ks.push_back(k.get());
        keep.push_back(std::move(k));
    }
    std::string skipped;
    const std::string code = yexp_so::emit_aot_file(ks, &skipped);
    if (!skipped.empty()) printf("not generated:\n%s", skipped.c_str());
    FILE* o = fopen(argv[1], "wb");
    if (!o || fwrite(code.data(), 1, code.size(), o) != code.size() || fclose(o)) {
        fprintf(stderr, "%s: cannot write\n", argv[1]);
        return 1;
    }
    printf("programs %d, refused %d; wrote %s (%zu bytes)\n", argc - 2, refused, argv[1], code.size());
    return 0;
}
