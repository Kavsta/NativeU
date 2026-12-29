// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER. The console's shader manifest (gfx/deko/shader_manifest.cpp, WSM1) as a text file,
// so a remote run can fetch it (the agent serves text files of a run folder, not .bin):
//     //@@ yexp-manifest 1
//     //@@ bytes <N> records <R> sha256 <64 hex of the N bytes>
//     <the N bytes as lower-case hex, 64 bytes (128 characters) a line>
//     //@@ end <number of hex lines>
// The pack step (tools/swhdbase/yexp_pack.py ingest) checks every field and turns it back into the WSM1 bytes.
// Header only, no platform calls: the caller gives the SHA-256 (libnx on the console, the test's own on a host).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace yexp::manifest_text {

inline constexpr size_t kBytesPerLine = 64;

// the whole records of a WSM1 manifest: "WSM1", u32 version, then {u8 1, u32 packed, u32 size, packed bytes}.
// Returns the byte count of the whole records (0 when it is no manifest) and their number in *records.
inline size_t whole(const uint8_t* d, size_t n, size_t* records) {
    *records = 0;
    if (n < 8 || memcmp(d, "WSM1", 4) != 0) return 0;
    size_t i = 8;
    while (i + 9 <= n && d[i] == 1) {
        uint32_t packed;
        memcpy(&packed, d + i + 1, 4);
        if (i + 9 + size_t(packed) > n) break;
        i += 9 + size_t(packed);
        ++*records;
    }
    return i;
}

// the text form of the first n bytes of d (n from whole()); sha256_hex: 64 hex characters of those n bytes
inline std::string encode(const uint8_t* d, size_t n, size_t records, const char* sha256_hex) {
    static const char kHex[] = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2 + n / kBytesPerLine + 160);
    s += "//@@ yexp-manifest 1\n//@@ bytes " + std::to_string(n) + " records " + std::to_string(records) +
         " sha256 " + std::string(sha256_hex, 64) + "\n";
    size_t lines = 0;
    for (size_t i = 0; i < n; i += kBytesPerLine) {
        const size_t e = i + kBytesPerLine < n ? i + kBytesPerLine : n;
        for (size_t j = i; j < e; j++) {
            s += kHex[d[j] >> 4];
            s += kHex[d[j] & 15];
        }
        s += '\n';
        lines++;
    }
    s += "//@@ end " + std::to_string(lines) + "\n";
    return s;
}

// back to the bytes (host tests; the pack step has its own reader). Checks the frame, the line count, the byte
// count, the record count and that every line is full lower-case hex; the SHA-256 is the caller's to check
// (*sha256_hex gets the header's). False on any mismatch.
inline bool decode(const std::string& t, std::vector<uint8_t>* out, std::string* sha256_hex) {
    out->clear();
    size_t pos = 0;
    auto line = [&](std::string* l) {
        if (pos >= t.size()) return false;
        const size_t e = t.find('\n', pos);
        if (e == std::string::npos) return false;
        *l = t.substr(pos, e - pos);
        pos = e + 1;
        return true;
    };
    std::string l;
    if (!line(&l) || l != "//@@ yexp-manifest 1") return false;
    if (!line(&l)) return false;
    unsigned long long n = 0, r = 0;
    char sha[65] = {};
    if (sscanf(l.c_str(), "//@@ bytes %llu records %llu sha256 %64[0-9a-f]", &n, &r, sha) != 3 || strlen(sha) != 64)
        return false;
    *sha256_hex = sha;
    size_t lines = 0;
    for (;;) {
        if (!line(&l)) return false;
        if (l.rfind("//@@ end ", 0) == 0) {
            if (l != "//@@ end " + std::to_string(lines) || pos != t.size()) return false;
            break;
        }
        if (l.empty() || l.size() % 2 || l.size() > kBytesPerLine * 2) return false;
        if (out->size() % kBytesPerLine) return false;  // only the last line may be short
        for (size_t i = 0; i < l.size(); i += 2) {
            int v = 0;
            for (int k = 0; k < 2; k++) {
                const char c = l[i + k];
                if (c >= '0' && c <= '9') v = v * 16 + (c - '0');
                else if (c >= 'a' && c <= 'f') v = v * 16 + (c - 'a' + 10);
                else return false;
            }
            out->push_back(uint8_t(v));
        }
        lines++;
    }
    size_t records;
    return out->size() == n && whole(out->data(), out->size(), &records) == out->size() && records == r;
}

}  // namespace yexp::manifest_text
