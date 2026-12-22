// nwiiu_cache_pack: compress / uncompress / train a shader cache dir (zcache.h).
//   nwiiu_cache_pack <dir> pack [--level N] [--threads N]
//   nwiiu_cache_pack <dir> unpack [--threads N]
//   nwiiu_cache_pack <dir> train [--dict-kb N] [--files N]   (then run pack)
//   nwiiu_cache_pack <dir> stats
// Entries are verified (decode == original) before the replace; a file that does
// not shrink stays plain. Safe to re-run; safe while no game uses the dir.
#include "runtime/zcache.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace nwii::runtime;

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <cache dir> pack|unpack|train|stats [--level N] [--threads N] [--dict-kb N] [--files N]\n", argv[0]);
        return 2;
    }
    const std::filesystem::path dir = argv[1];
    const std::string cmd = argv[2];
    int level = 12;
    unsigned threads = 0;
    size_t dict_kb = 112, files = 2000;
    for (int i = 3; i + 1 < argc; i += 2) {
        const std::string k = argv[i];
        const long v = std::atol(argv[i + 1]);
        if (k == "--level") level = static_cast<int>(v);
        else if (k == "--threads") threads = static_cast<unsigned>(v);
        else if (k == "--dict-kb") dict_kb = static_cast<size_t>(v);
        else if (k == "--files") files = static_cast<size_t>(v);
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (cmd == "pack" || cmd == "unpack") {
        const auto s = zcache::pack_tree(dir, level, cmd == "unpack", threads);
        std::printf("%s: files=%llu rewritten=%llu already=%llu failed=%llu in=%.1f MB out=%.1f MB (%.2fx) %.1f s\n",
                    cmd.c_str(), (unsigned long long)s.files, (unsigned long long)s.packed,
                    (unsigned long long)s.already, (unsigned long long)s.failed, s.bytes_in / 1e6,
                    s.bytes_out / 1e6, s.bytes_out ? double(s.bytes_in) / double(s.bytes_out) : 0.0,
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        return s.failed ? 1 : 0;
    }
    if (cmd == "train") {
        const auto id = zcache::train_tree(dir, dict_kb << 10, files);
        std::printf("train: dict id %08x\n", id);
        return id ? 0 : 1;
    }
    if (cmd == "stats") {
        zcache::Codec c(dir);
        std::printf("dicts=%zu current=%08x\n", c.dict_count(), c.current_dict_id());
        return 0;
    }
    return 2;
}
