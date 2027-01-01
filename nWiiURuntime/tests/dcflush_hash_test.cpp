// pmcs-mac-swhdcpu: NWIIU_DCFLUSH_HASH helper (synthetic data).
#include "runtime/dcflush_hash.h"
#include <cstdio>
#include <cstring>
static int fails = 0;
static void check(bool ok, const char* what) { if (!ok) { std::printf("FAIL: %s\n", what); ++fails; } }
int main() {
    // FNV-1a 64 reference values
    check(dcflush_hash::fnv1a(nullptr, 0) == 0xCBF29CE484222325ull, "fnv empty");
    const uint8_t a[] = {'a'};
    check(dcflush_hash::fnv1a(a, 1) == 0xAF63DC4C8601EC8Cull, "fnv 'a'");
    const uint8_t foobar[] = {'f', 'o', 'o', 'b', 'a', 'r'};
    check(dcflush_hash::fnv1a(foobar, 6) == 0x85944171F73967E8ull, "fnv 'foobar'");
    // order matters (a swapped pair must differ)
    const uint8_t ab[] = {1, 2}, ba[] = {2, 1};
    check(dcflush_hash::fnv1a(ab, 2) != dcflush_hash::fnv1a(ba, 2), "order");
    // parse
    check(dcflush_hash::parse_min(nullptr) == 0, "null off");
    check(dcflush_hash::parse_min("") == 0, "empty off");
    check(dcflush_hash::parse_min("0") == 0, "0 off");
    check(dcflush_hash::parse_min("-5") == 0, "negative off");
    check(dcflush_hash::parse_min("12x") == 0, "junk off");
    check(dcflush_hash::parse_min("4096") == 4096, "decimal");
    check(dcflush_hash::parse_min("0x1000") == 4096, "hex");
    check(dcflush_hash::parse_min("99999999999") == 0x7FFFFFFFu, "clamped");
    // format: fields, head capped at 16 bytes, short buffers keep their length
    uint8_t buf[20];
    for (int i = 0; i < 20; ++i) buf[i] = static_cast<uint8_t>(0xA0 + i);
    char line[160];
    dcflush_hash::format(line, sizeof line, 0x0233B7A0, 0x3325ABC0, 20, buf, 20);
    char want[160];
    std::snprintf(want, sizeof want, "DCFLUSH-HASH lr=0233B7A0 addr=3325ABC0 len=20 fnv=%016llX head=A0A1A2A3A4A5A6A7A8A9AAABACADAEAF",
                  static_cast<unsigned long long>(dcflush_hash::fnv1a(buf, 20)));
    check(std::strcmp(line, want) == 0, "format 20 bytes");
    dcflush_hash::format(line, sizeof line, 1, 2, 3, buf, 3);
    check(std::strstr(line, "lr=00000001 addr=00000002 len=3 ") != nullptr && std::strstr(line, "head=A0A1A2") != nullptr &&
          std::strlen(std::strstr(line, "head=")) == 11, "format 3 bytes");
    if (fails) return 1;
    std::printf("dcflush_hash_test: ok\n");
    return 0;
}
