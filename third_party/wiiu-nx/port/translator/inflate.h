// zlib streams unpacked, for the translator on the PC: devkitPro's g++ for Windows comes without zlib. uncompress() as zlib.h has it,
// for what cro.cpp asks of it (RFC 1950 and 1951).
#pragma once
#include <cstdint>
#include <cstring>

namespace translator {

typedef unsigned long uLongf;
constexpr int Z_OK = 0, Z_DATA_ERROR = -3;

class Inflate {
    const uint8_t *in, *end;
    uint8_t *out;
    size_t size, done = 0;
    uint32_t bits = 0;
    int have = 0;
    bool bad = false;

    struct Codes {
        uint16_t count[16], symbol[288];
        void make(const uint8_t *lengths, int n) {
            uint16_t at[16];
            memset(count, 0, sizeof count);
            for (int k = 0; k < n; k++) count[lengths[k]]++;
            count[0] = at[1] = 0;
            for (int k = 1; k < 15; k++) at[k + 1] = at[k] + count[k];
            for (int k = 0; k < n; k++)
                if (lengths[k]) symbol[at[lengths[k]]++] = k;
        }
    };

    uint32_t take(int n) {
        while (have < n) {
            if (in == end) return bad = true, 0;
            bits |= (uint32_t)*in++ << have, have += 8;
        }
        const uint32_t v = bits & ((1u << n) - 1);
        return bits >>= n, have -= n, v;
    }
    int code(const Codes &c) {
        int v = 0, first = 0, index = 0;
        for (int k = 1; k < 16; k++) {
            v |= take(1);
            if (bad) return 0;
            const int n = c.count[k];
            if (v - n < first) return c.symbol[index + v - first];
            index += n, first = (first + n) << 1, v <<= 1;
        }
        return bad = true, 0;
    }
    void block(const Codes &lengths, const Codes &distances) {
        static const uint16_t len[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const uint8_t len_more[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const uint16_t far[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        while (!bad) {
            int s = code(lengths);
            if (bad || s == 256) return;
            if (s < 256) {
                if (done == size) return void(bad = true);
                out[done++] = s;
                continue;
            }
            if ((s -= 257) >= 29) return void(bad = true);
            size_t n = len[s] + take(len_more[s]);
            const int d = code(distances);
            if (bad || d >= 30) return void(bad = true);
            const size_t back = far[d] + take(d < 4 ? 0 : d / 2 - 1);
            if (bad || back > done || n > size - done) return void(bad = true);
            for (; n; n--, done++) out[done] = out[done - back];
        }
    }
    void tables(bool fixed, Codes &lengths, Codes &distances) {
        uint8_t l[320] = {};
        if (fixed) {
            for (int k = 0; k < 288; k++) l[k] = k < 144 ? 8 : k < 256 ? 9 : k < 280 ? 7 : 8;
            lengths.make(l, 288);
            memset(l, 5, 30);
            distances.make(l, 30);
            return;
        }
        static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int n = take(5) + 257, m = take(5) + 1, c = take(4) + 4;
        if (n > 286 || m > 30) return void(bad = true);
        for (int k = 0; k < c; k++) l[order[k]] = take(3);
        lengths.make(l, 19);
        memset(l, 0, sizeof l);
        for (int k = 0; k < n + m && !bad;) {
            const int s = code(lengths);
            if (s < 16) {
                l[k++] = s;
                continue;
            }
            if (s == 16 && !k) return void(bad = true);
            const uint8_t v = s == 16 ? l[k - 1] : 0;
            int times = s == 16 ? 3 + take(2) : s == 17 ? 3 + take(3) : 11 + take(7);
            if (times > n + m - k) return void(bad = true);
            while (times--) l[k++] = v;
        }
        if (bad) return;
        lengths.make(l, n), distances.make(l + n, m);
    }

public:
    Inflate(const uint8_t *from, size_t n, uint8_t *to, size_t room) : in(from), end(from + n), out(to), size(room) {}
    bool run(size_t &n) {
        const uint32_t head = take(8), flags = take(8);
        if (bad || (head & 15) != 8 || (head << 8 | flags) % 31 || flags & 32) return false;
        for (bool last = false; !last && !bad;) {
            last = take(1);
            const uint32_t type = take(2);
            if (type == 3) return false;
            if (!type) {
                bits = 0, have = 0;  // (never a whole byte left over: take() reads only what it needs)
                const uint32_t len = take(16), inverse = take(16);
                if (bad || len != (inverse ^ 0xFFFF) || len > (size_t)(end - in) || len > size - done) return false;
                memcpy(out + done, in, len), in += len, done += len;
                continue;
            }
            Codes lengths, distances;
            tables(type == 1, lengths, distances);
            if (!bad) block(lengths, distances);
        }
        bits = 0, have = 0;
        uint32_t sum = 0, a = 1, b = 0;
        for (int k = 0; k < 4; k++) sum = sum << 8 | take(8);
        for (size_t k = 0; k < done; k++) a = (a + out[k]) % 65521, b = (b + a) % 65521;
        return n = done, !bad && sum == (b << 16 | a);
    }
};

inline int uncompress(uint8_t *to, uLongf *size, const uint8_t *from, unsigned long n) {
    size_t done = 0;
    const bool ok = Inflate(from, n, to, *size).run(done);
    return *size = done, ok ? Z_OK : Z_DATA_ERROR;
}

}  // namespace translator
