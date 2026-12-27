// nxrdiet "hash": the XXH3 uniform hash keeps what the skip needs (equal bytes = equal, a changed byte = different).
#include "nx/uniform_hash.h"
#include "nx/uniform_hash_xx.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

static void require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}

int main() {
    using namespace nwii::nx::uhash;
    std::mt19937 rng(3);
    for (uint32_t len : {0u, 1u, 7u, 16u, 31u, 240u, 241u, 256u, 1024u, 4096u, 7168u, 65536u}) {
        std::vector<uint8_t> a(len + 8);
        for (auto& x : a) x = uint8_t(rng());
        const std::vector<uint8_t> b = a;
        require(hash_xx(a.data(), len) == hash_xx(b.data(), len), "equal bytes");
        require(len == 0 || hash_xx(a.data(), len) != hash_xx(a.data(), len - 1), "length");
        require(hash_xx(a.data() + 1, len) == hash_xx(std::vector<uint8_t>(a.begin() + 1, a.end()).data(), len),
                "alignment");
        for (int i = 0; len != 0 && i < 200; ++i) {
            auto c = a;
            c[rng() % len] ^= uint8_t(1u << (rng() % 8));
            require(hash_xx(c.data(), len) != hash_xx(a.data(), len), "one bit");
        }
    }
    const uint8_t head[64] = {1}, tail[32] = {2};
    const uint64_t h = sparse_hash_xx(head, 64, 128, tail, 32);
    require(h == sparse_hash_xx(head, 64, 128, tail, 32), "sparse stable");
    require(h != sparse_hash_xx(head, 64, 144, tail, 32) && h != sparse_hash_xx(head, 63, 128, tail, 32) &&
                h != sparse_hash_xx(head, 64, 128, tail, 31) && h != sparse_hash_xx(head, 64, 128, tail, 0),
            "sparse parts");
    std::puts("nx_uniform_hash_xx_test ok");
    return 0;
}
