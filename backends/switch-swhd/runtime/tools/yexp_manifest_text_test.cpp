// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER. Host test of runtime/src/yexp/yexp_manifest_text.h (synthetic manifests only):
// encode -> decode round trips, refusals, and with an output folder the encoded files for the pack step's reader
// (tools/swhdbase/test_manifest_text.sh runs both). macOS (CommonCrypto for the SHA-256):
//   c++ -std=c++20 -I runtime/src/yexp runtime/tools/yexp_manifest_text_test.cpp -o /tmp/t && /tmp/t [OUT_DIR]
#include <CommonCrypto/CommonDigest.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "yexp_manifest_text.h"

namespace mt = yexp::manifest_text;
static int g_checks = 0, g_fail = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static std::string sha_hex(const std::vector<uint8_t>& d, size_t n) {
    unsigned char h[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(d.data(), CC_LONG(n), h);
    char s[65];
    for (int i = 0; i < 32; i++) snprintf(s + i * 2, 3, "%02x", h[i]);
    return s;
}

static std::vector<uint8_t> wsm1(const std::vector<size_t>& sizes, unsigned seed, bool tail = false) {
    std::vector<uint8_t> d = {'W', 'S', 'M', '1', 1, 0, 0, 0};
    for (size_t n : sizes) {
        d.push_back(1);
        for (int k = 0; k < 4; k++) d.push_back(uint8_t(n >> (8 * k)));
        for (int k = 0; k < 4; k++) d.push_back(uint8_t((n * 3) >> (8 * k)));
        for (size_t i = 0; i < n; i++) { seed = seed * 1103515245u + 12345u; d.push_back(uint8_t(seed >> 16)); }
    }
    if (tail) {  // a record cut short: its header says 100 packed bytes, 2 follow
        const uint8_t t[] = {1, 100, 0, 0, 0, 100, 0, 0, 0, 7, 7};
        d.insert(d.end(), t, t + sizeof t);
    }
    return d;
}

static std::string enc(const std::vector<uint8_t>& d, size_t* n_out = nullptr, size_t* r_out = nullptr) {
    size_t r;
    const size_t n = mt::whole(d.data(), d.size(), &r);
    if (n_out) *n_out = n;
    if (r_out) *r_out = r;
    return mt::encode(d.data(), n, r, sha_hex(d, n).c_str());
}

static bool dec_ok(const std::string& t, const std::vector<uint8_t>& want) {
    std::vector<uint8_t> out;
    std::string sha;
    return mt::decode(t, &out, &sha) && out == want && sha == sha_hex(out, out.size());
}

static bool refused(const std::string& t) {
    std::vector<uint8_t> out;
    std::string sha;
    return !mt::decode(t, &out, &sha) || sha != sha_hex(out, out.size());
}

int main(int argc, char** argv) {
    const char* outdir = argc > 1 ? argv[1] : nullptr;
    // whole(): records, cut tail, not a manifest
    {
        size_t r;
        auto d = wsm1({5, 0, 100}, 1);
        CHECK(mt::whole(d.data(), d.size(), &r) == d.size() && r == 3);
        auto c = wsm1({5, 100}, 1, true);
        CHECK(mt::whole(c.data(), c.size(), &r) == c.size() - 11 && r == 2);
        std::vector<uint8_t> x = {'W', 'S', 'M', '2', 1, 0, 0, 0};
        CHECK(mt::whole(x.data(), x.size(), &r) == 0 && r == 0);
        CHECK(mt::whole(x.data(), 3, &r) == 0);
        auto e = wsm1({}, 1);
        CHECK(mt::whole(e.data(), e.size(), &r) == 8 && r == 0);
    }
    // round trips over line edges: 64-byte lines, last line shorter, exact multiples
    int files = 0;
    for (size_t extra = 0; extra < 140; extra += 7) {
        auto d = wsm1({extra, 55 + extra * 2, 1}, unsigned(extra + 9));
        size_t n, r;
        const std::string t = enc(d, &n, &r);
        CHECK(n == d.size() && r == 3);
        CHECK(dec_ok(t, d));
        // every hex line 128 characters but the last
        size_t pos = t.find('\n', t.find('\n') + 1) + 1, lines = 0, shorter = 0;
        while (t.compare(pos, 9, "//@@ end ") != 0) {
            const size_t e = t.find('\n', pos);
            if (e - pos != 128) shorter++;
            if (e - pos != 128 && t.compare(e + 1, 9, "//@@ end ") != 0) shorter += 100;
            pos = e + 1;
            lines++;
        }
        CHECK(lines == (d.size() + 63) / 64);
        CHECK(shorter <= 1);
        CHECK(t.find("records 3 sha256 " + sha_hex(d, d.size())) != std::string::npos);
        if (outdir) {
            const std::string p = std::string(outdir) + "/m" + std::to_string(files++) + ".txt";
            FILE* f = fopen(p.c_str(), "wb");
            fwrite(t.data(), 1, t.size(), f);
            fclose(f);
            const std::string b = p.substr(0, p.size() - 4) + ".bin";
            f = fopen(b.c_str(), "wb");
            fwrite(d.data(), 1, d.size(), f);
            fclose(f);
        }
    }
    // a cut tail is left out of the text, the rest round trips
    {
        auto c = wsm1({30, 70}, 3, true);
        size_t n;
        const std::string t = enc(c, &n);
        CHECK(dec_ok(t, std::vector<uint8_t>(c.begin(), c.begin() + n)));
    }
    // refusals
    {
        auto d = wsm1({30, 170, 4}, 5);
        const std::string t = enc(d);
        auto rep = [&](const std::string& a, const std::string& b) {
            std::string s = t;
            const size_t at = s.find(a);
            if (at == std::string::npos) return std::string("<pattern missing>");
            return s.replace(at, a.size(), b);
        };
        const size_t l3 = t.find('\n', t.find('\n') + 1) + 1;  // the first hex line
        const std::string hex1 = t.substr(l3, 128);
        CHECK(refused(t.substr(0, t.size() - 1)));                       // no final newline
        CHECK(refused(t.substr(0, t.size() / 2)));                       // cut short
        CHECK(refused(t + "00\n"));                                      // something after the end line
        CHECK(refused(rep("records 3", "records 4")));
        CHECK(refused(rep("bytes " + std::to_string(d.size()), "bytes " + std::to_string(d.size() + 1))));
        CHECK(refused(rep("yexp-manifest 1", "yexp-manifest 2")));
        CHECK(refused(rep("//@@ end ", "//@@ end 1")));
        {  // the same value in upper case
            std::string up = t;
            const size_t at = up.find_first_of("abcdef", l3);
            up[at] = char(up[at] - 'a' + 'A');
            CHECK(refused(up));
        }
        {  // the same bytes in lines of another layout: 126 hex characters first, the rest moved along
            std::string hex;
            size_t pos = l3;
            while (t.compare(pos, 9, "//@@ end ") != 0) {
                const size_t e = t.find('\n', pos);
                hex += t.substr(pos, e - pos);
                pos = e + 1;
            }
            std::string re = t.substr(0, l3) + hex.substr(0, 126) + "\n";
            size_t lines = 1;
            for (size_t i = 126; i < hex.size(); i += 128, lines++) re += hex.substr(i, 128) + "\n";
            re += "//@@ end " + std::to_string(lines) + "\n";
            CHECK(lines == (hex.size() / 2 + 63) / 64);  // (same line count: only the layout differs)
            CHECK(refused(re));
        }
        CHECK(refused(rep(hex1, std::string(hex1).replace(0, 2, "zz"))));   // not hex
        CHECK(refused(rep(hex1, hex1.substr(0, 126))));                    // a short line before the last
        CHECK(refused(rep(hex1, hex1.substr(0, 4))));
        std::string flipped = t;                                           // a byte changed: the sha256
        flipped[l3 + 40] = flipped[l3 + 40] == '0' ? '1' : '0';
        CHECK(refused(flipped));
        CHECK(refused(""));
        CHECK(refused("//@@ yexp-manifest 1\n"));
    }
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
