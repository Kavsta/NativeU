// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER. Host test of the pack stamp trailer (runtime/src/gfx/deko/shader_files.h), synthetic
// records only. With an argument (a pack written by tools/swhdbase/yexp_pack.py): prints "<records> <uamId> <stamp>"
// of its trailer as the runtime reads it, for the cross-check in test_yexp_pack.sh.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "shader_files.h"

using namespace gfxdk;
static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                       \
    do {                                                               \
        g_checks++;                                                    \
        if (!(c)) {                                                    \
            g_fail++;                                                  \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                              \
    } while (0)

static DkshRecord rec(uint64_t h, size_t n, uint8_t stage = 0) {
    DkshRecord r;
    r.stage = stage;
    r.glslHash = h;
    r.dksh.assign(n, uint8_t(h));
    return r;
}

// the reader of an NRO built before the trailer: read_wdk1's loop as it was (no end offset, no trailer)
static size_t old_reader_records(const std::vector<uint8_t>& d) {
    size_t i = kWdk1HeaderSize, n = 0;
    while (i + kWdk1RecordHeaderSize <= d.size()) {
        uint32_t size;
        memcpy(&size, d.data() + i + kWdk1RecordHeaderSize - 4, 4);
        if (i + kWdk1RecordHeaderSize + size > d.size()) break;
        n++;
        i += kWdk1RecordHeaderSize + size;
    }
    return n;
}

int main(int argc, char** argv) {
    if (argc == 2) {
        std::ifstream f(argv[1], std::ios::binary);
        std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
        std::vector<DkshRecord> rs;
        uint64_t id = 0;
        std::string err;
        size_t end = 0;
        PackStamp s;
        if (!read_wdk1(d, &rs, &id, &err, &end) || !read_pack_stamp(d, end, &s)) {
            printf("no stamp\n");
            return 1;
        }
        size_t withDksh = 0;
        for (auto& r : rs) withDksh += !r.dksh.empty();
        printf("%u %016llx %s %zu %zu %x\n", s.records, (unsigned long long)s.uamId, s.stamp.c_str(), rs.size(), withDksh,
               s.flags);
        return 0;
    }
    const uint64_t uam = 0x1122334455667788ull;
    std::vector<uint8_t> file = wdk1_header(uam);
    append_wdk1_record(&file, rec(1, 300));
    append_wdk1_record(&file, rec(2, 0, 4));  // a failure record
    append_wdk1_record(&file, rec(3, 17, 4));
    const size_t recordsEnd = file.size();
    PackStamp in;
    in.records = 2;
    in.uamId = uam;
    in.stamp = "b777bae+d1234abcd";
    in.flags = kPackStampHasStrictMul | 2;
    const std::vector<uint8_t> t = pack_stamp_trailer(in);
    CHECK(t.size() == kPackStampSize);
    file.insert(file.end(), t.begin(), t.end());

    std::vector<DkshRecord> rs;
    uint64_t id = 0;
    std::string err;
    size_t end = 0;
    CHECK(read_wdk1(file, &rs, &id, &err, &end));
    CHECK(rs.size() == 3 && id == uam && end == recordsEnd);
    CHECK(old_reader_records(file) == 3);  // an older NRO reads the same records and stops before the trailer
    PackStamp out;
    CHECK(read_pack_stamp(file, end, &out));
    CHECK(out.records == 2 && out.uamId == uam && out.stamp == in.stamp && out.flags == (kPackStampHasStrictMul | 2));

    // a plain WDK1 file (no trailer), a trailer not right after the records, a damaged magic, a long stamp
    std::vector<uint8_t> plain(file.begin(), file.begin() + recordsEnd);
    CHECK(read_wdk1(plain, &rs, &id, &err, &end) && end == plain.size());
    CHECK(!read_pack_stamp(plain, end, &out));
    std::vector<uint8_t> extra = file;
    extra.push_back(0);
    CHECK(!read_pack_stamp(extra, recordsEnd, &out));
    std::vector<uint8_t> bad = file;
    bad[recordsEnd] = 'Z';
    CHECK(!read_pack_stamp(bad, recordsEnd, &out));
    bad = file;
    bad[recordsEnd + 4] = 2;  // another trailer version
    CHECK(!read_pack_stamp(bad, recordsEnd, &out));
    PackStamp longOne = in;
    longOne.stamp = std::string(300, 'x');
    const std::vector<uint8_t> lt = pack_stamp_trailer(longOne);
    std::vector<uint8_t> lf(file.begin(), file.begin() + recordsEnd);
    lf.insert(lf.end(), lt.begin(), lt.end());
    CHECK(lt.size() == kPackStampSize && read_pack_stamp(lf, recordsEnd, &out) && out.stamp.size() == kPackStampTextSize - 1);

    // problems: match, other NRO, other uamId, count, no stamp, stamp vs records uamId
    CHECK(pack_stamp_problems(&in, uam, 2, uam, "b777bae+d1234abcd").empty());
    auto p = pack_stamp_problems(&in, uam, 2, uam, "c000000");
    CHECK(p.size() == 1 && p[0].find("made for NRO build") != std::string::npos);
    p = pack_stamp_problems(&in, uam, 2, uam ^ 1, "b777bae+d1234abcd");
    CHECK(p.size() == 1 && p[0].find("whole pack is unused") != std::string::npos);
    p = pack_stamp_problems(&in, uam, 3, uam, "b777bae+d1234abcd");
    CHECK(p.size() == 1 && p[0].find("cut short") != std::string::npos);
    p = pack_stamp_problems(nullptr, uam, 2, uam, "b777bae+d1234abcd");
    CHECK(p.size() == 1 && p[0].find("no package stamp") != std::string::npos);
    PackStamp other = in;
    other.uamId = uam ^ 2;
    p = pack_stamp_problems(&other, uam, 2, uam, "b777bae+d1234abcd");
    CHECK(p.size() == 1 && p[0].find("damaged") != std::string::npos);
    CHECK(pack_stamp_problems(&in, uam, 2, uam, "b777bae+d1234abcd", 2).empty());  // same strict mode (vs)
    p = pack_stamp_problems(&in, uam, 2, uam, "b777bae+d1234abcd", 3);
    CHECK(p.size() == 1 && p[0].find("YEXP_STRICT_MUL=vs") != std::string::npos);
    p = pack_stamp_problems(&in, uam, 2, uam, "b777bae+d1234abcd", 0);
    CHECK(p.size() == 1 && p[0].find("this session has off") != std::string::npos);
    PackStamp noMode = in;
    noMode.flags = 0;  // a stamp without a recorded mode: not compared
    CHECK(pack_stamp_problems(&noMode, uam, 2, uam, "b777bae+d1234abcd", 3).empty());
    p = pack_stamp_problems(&in, uam, 2, uam, nullptr);
    CHECK(p.size() == 1);
    printf("test_pack_stamp: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
