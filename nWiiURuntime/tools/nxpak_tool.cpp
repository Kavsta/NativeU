// nxpak: pack/list/verify/unpack a .nxpak shader set. Host tool; pack files are local/SD only (never in the repo).
//   nxpak pack <base> <out.nxpak> <dir>... [--raw] [--level N] [--align N]   (default zstd level 19 per entry)
//   nxpak list <file> | verify <file> | unpack <file> <dest>
#include "runtime/nxpak.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace nwii::runtime::nxpak;

int main(int argc, char** argv) {
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "pack" && argc >= 5) {
        PackOptions o;
        std::vector<std::string> dirs;
        for (int i = 4; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--raw")) o.zstd = false;
            else if (!std::strcmp(argv[i], "--level") && i + 1 < argc) o.level = std::atoi(argv[++i]);
            else if (!std::strcmp(argv[i], "--align") && i + 1 < argc) o.align = uint32_t(std::atoi(argv[++i]));
            else dirs.push_back(argv[i]);
        }
        const auto t0 = std::chrono::steady_clock::now();
        const PackResult r = pack_dirs(argv[2], dirs, argv[3], o);
        if (!r.ok) { std::fprintf(stderr, "pack failed: %s\n", r.error.c_str()); return 1; }
        std::printf("packed %llu files, raw %llu B -> pack %llu B (%llu zstd entries, %llu B padding) in %.1fs\n",
                    (unsigned long long)r.files, (unsigned long long)r.raw_bytes, (unsigned long long)r.file_bytes,
                    (unsigned long long)r.zstd_entries, (unsigned long long)r.pad_bytes,
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        return 0;
    }
    if (cmd == "list" && argc == 3) {
        auto r = Reader::open(argv[2]);
        if (!r) { std::fprintf(stderr, "not a pack\n"); return 1; }
        for (size_t i = 0; i < r->count(); ++i) {
            const Entry& e = r->entry(i);
            std::printf("%u %u %u %016llx %s\n", e.method, e.stored_len, e.raw_len, (unsigned long long)e.hash,
                        r->key_of(i).c_str());
        }
        return 0;
    }
    if (cmd == "verify" && argc == 3) {
        std::string first;
        const int64_t bad = verify_pack(argv[2], &first);
        if (bad < 0) { std::fprintf(stderr, "not a pack\n"); return 1; }
        if (bad) std::printf("BAD: %lld entries (first %s)\n", (long long)bad, first.c_str()); else std::printf("ok\n");
        return bad ? 2 : 0;
    }
    if (cmd == "unpack" && argc == 4) {
        const int64_t n = unpack_to(argv[2], argv[3]);
        if (n < 0) { std::fprintf(stderr, "not a pack\n"); return 1; }
        std::printf("unpacked %lld files\n", (long long)n);
        return 0;
    }
    std::fprintf(stderr, "usage: nxpak pack <base> <out> <dir>... [--raw] [--level N] [--align N] | list|verify <f> | unpack <f> <dest>\n");
    return 64;
}
