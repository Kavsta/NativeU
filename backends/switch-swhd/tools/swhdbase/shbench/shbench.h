// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yexpshbench) The exactness bench's pure parts (no deko3d, no libnx): WDK1 packs, the variant list and its uniform
// matches, the configuration file, result rows and the resume/hang bookkeeping. Host tests: tools/swhdbase/test_shcap.cpp.
#pragma once
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../../../runtime/src/gfx/deko/shcap.h"

namespace shbench {

// ------------------------------------------------------------------ WDK1 packs (runtime/src/gfx/deko/shader_files.h)
constexpr size_t kMaxVkBinding = 64;
constexpr size_t kHeader = 16, kRecordHeader = 1 + 8 + 2 * kMaxVkBinding + 4 + 4;
struct PackShader {
    uint8_t stage = 0;  // 0 vertex, 4 fragment
    uint64_t hash = 0;
    std::vector<uint8_t> bindings;  // ubo[64], sampler[64], uboCount, samplerCount, ufBlockSlot, ufBlockVkBinding
    std::vector<uint8_t> dksh;
};
struct Pack {
    uint64_t uam_id = 0;
    std::map<std::pair<uint8_t, uint64_t>, PackShader> shaders;  // (stage, hash): the first record of each
    size_t records = 0;
    bool trailer = false;  // bytes after the last record (the package stamp)
};
inline bool read_pack(const std::vector<uint8_t>& d, Pack& out, std::string* err) {
    if (d.size() < kHeader || std::memcmp(d.data(), "WDK1", 4)) {
        if (err) *err = "not a WDK1 pack";
        return false;
    }
    std::memcpy(&out.uam_id, d.data() + 8, 8);
    size_t o = kHeader;
    while (o + kRecordHeader <= d.size()) {
        PackShader s;
        s.stage = d[o];
        std::memcpy(&s.hash, d.data() + o + 1, 8);
        s.bindings.assign(d.begin() + long(o + 9), d.begin() + long(o + 9 + 2 * kMaxVkBinding + 4));
        uint32_t size;
        std::memcpy(&size, d.data() + o + kRecordHeader - 4, 4);
        if (size > d.size() - o - kRecordHeader) break;  // a record cut short ends the file (the stamp trailer)
        s.dksh.assign(d.begin() + long(o + kRecordHeader), d.begin() + long(o + kRecordHeader + size));
        o += kRecordHeader + size;
        out.records++;
        out.shaders.emplace(std::make_pair(s.stage, s.hash), std::move(s));
    }
    out.trailer = o != d.size();
    return true;
}
// a pack with `replace` (fragment hash -> DKSH) swapped in, everything else byte for byte (header, bindings, trailer)
inline std::vector<uint8_t> rewrite_pack(const std::vector<uint8_t>& d, const std::map<uint64_t, std::vector<uint8_t>>& replace,
                                         size_t* swapped) {
    if (d.size() < kHeader) {
        if (swapped) *swapped = 0;
        return d;
    }
    std::vector<uint8_t> out(d.begin(), d.begin() + long(kHeader));
    size_t o = kHeader, n = 0;
    while (o + kRecordHeader <= d.size()) {
        uint32_t size;
        std::memcpy(&size, d.data() + o + kRecordHeader - 4, 4);
        if (size > d.size() - o - kRecordHeader) break;
        uint64_t hash;
        std::memcpy(&hash, d.data() + o + 1, 8);
        const auto it = d[o] == 4 ? replace.find(hash) : replace.end();
        if (it != replace.end() && size) {
            const uint32_t ns = uint32_t(it->second.size());
            out.insert(out.end(), d.begin() + long(o), d.begin() + long(o + kRecordHeader - 4));
            const uint8_t* p = reinterpret_cast<const uint8_t*>(&ns);
            out.insert(out.end(), p, p + 4);
            out.insert(out.end(), it->second.begin(), it->second.end());
            n++;
        } else
            out.insert(out.end(), d.begin() + long(o), d.begin() + long(o + kRecordHeader + size));
        o += kRecordHeader + size;
    }
    out.insert(out.end(), d.begin() + long(o), d.end());  // the trailer
    if (swapped) *swapped = n;
    return out;
}

// ------------------------------------------------------------------ hashes
inline std::string hex16(uint64_t v) {
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v);
    return b;
}
inline bool parse_hex(const std::string& s, uint64_t& v, uint32_t* digits = nullptr) {
    if (s.empty() || s.size() > 16) return false;
    v = 0;
    for (char c : s) {
        const int d = shcap::hex_digit(c);
        if (d < 0) return false;
        v = v << 4 | uint64_t(d);
    }
    if (digits) *digits = uint32_t(s.size());
    return true;
}
// "8eb396ea" (a prefix) matches 8eb396ea........
inline bool prefix_match(const std::string& prefix, uint64_t hash) {
    uint64_t v;
    uint32_t n;
    return parse_hex(prefix, v, &n) && (hash >> (64 - 4 * n)) == v;
}

// ------------------------------------------------------------------ uniform matches ("ps:<slot>:<byte offset>=<hex32>,...")
struct Match {
    uint8_t stage = 1;  // 0 vertex, 1 pixel
    uint8_t slot = 0;   // deko3d UBO slot as bound
    uint32_t offset = 0;  // bytes
    uint32_t value = 0;   // the little-endian word there
};
inline bool parse_matches(const std::string& s, std::vector<Match>& out, std::string* err) {
    out.clear();
    if (s.empty() || s == "-" || s == "*") return true;
    size_t p = 0;
    while (p <= s.size()) {
        size_t q = s.find(',', p);
        if (q == std::string::npos) q = s.size();
        const std::string t = s.substr(p, q - p);
        Match m;
        unsigned slot = 0, off = 0, val = 0;
        char st[3] = {};
        int used = 0;
        if (std::sscanf(t.c_str(), "%2[a-z]:%u:%u=%x%n", st, &slot, &off, &val, &used) != 4 || used != int(t.size()) ||
            (std::strcmp(st, "ps") && std::strcmp(st, "vs")) || slot > 15 || off % 4) {
            if (err) *err = "bad match '" + t + "' (ps|vs:<slot>:<byte offset, multiple of 4>=<hex32>)";
            return false;
        }
        m.stage = st[0] == 'p' ? 1 : 0;
        m.slot = uint8_t(slot);
        m.offset = off;
        m.value = val;
        out.push_back(m);
        p = q + 1;
        if (q == s.size()) break;
    }
    return true;
}
// ubo(stage, slot) -> bytes (nullptr when the record has no such buffer)
template <class Ubo>
inline bool matches(const std::vector<Match>& ms, Ubo&& ubo) {
    for (const Match& m : ms) {
        uint32_t len = 0;
        const uint8_t* p = ubo(m.stage, m.slot, &len);
        if (!p || m.offset + 4 > len) return false;
        uint32_t v;
        std::memcpy(&v, p + m.offset, 4);
        if (v != m.value) return false;
    }
    return true;
}

// ------------------------------------------------------------------ the variant list ("ps_hash tag dksh_file [match]")
struct Variant {
    uint64_t ps = 0;
    std::string tag, file;
    std::vector<Match> match;
};
inline bool parse_variants(const std::string& text, std::vector<Variant>& out, std::string* err) {
    size_t p = 0;
    int line = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        std::string l = text.substr(p, e - p);
        p = e + 1;
        line++;
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        std::vector<std::string> f;
        size_t a = 0;
        while (true) {
            const size_t b = l.find('\t', a);
            f.push_back(l.substr(a, b == std::string::npos ? std::string::npos : b - a));
            if (b == std::string::npos) break;
            a = b + 1;
        }
        Variant v;
        uint32_t digits = 0;
        if (f.size() < 3 || f.size() > 4 || !parse_hex(f[0], v.ps, &digits) || digits != 16 || f[1].empty() ||
            f[1].find_first_of(" \t/") != std::string::npos || f[1] == "stock" || f[2].empty() ||
            !parse_matches(f.size() == 4 ? f[3] : "", v.match, err)) {
            if (err && err->empty()) *err = "variants line " + std::to_string(line) + ": ps_hash(16 hex)<TAB>tag<TAB>file[<TAB>match]";
            else if (err) *err = "variants line " + std::to_string(line) + ": " + *err;
            return false;
        }
        v.tag = f[1];
        v.file = f[2];
        out.push_back(v);
    }
    return true;
}

// ------------------------------------------------------------------ configuration (key=value lines)
struct Config {
    std::vector<std::string> caps;  // CAP=<file>[,<file>...]
    std::string stock, cand, variants, out;
    std::vector<std::string> only;  // ONLY=<hash prefixes>
    std::vector<std::string> skip;  // SKIP=<hash prefixes>: never drawn (a shader that faults the GPU on hardware)
    uint32_t per = 8;               // records per pixel shader
    uint32_t limit_s = 3000;        // stop after this many seconds (a rerun resumes)
    bool remote_fresh = false;      // (agent arm) YEXP_REMOTE_FRESH=1 / NWIIU_NX_REMOTE_FRESH=1
    std::vector<std::string> ignored;  // (agent arm) harness words the bench does not use
};
// An agent arm's env.txt carries the harness's own words (YEXP_*, WWHD_*, NWIIU_*, SCBL_*, NX_*) beside the bench keys:
// with words=true they are skipped (listed in ignored), except the fresh-exit word. Without it every key must be ours.
inline bool harness_word(const std::string& k) {
    for (const char* p : {"YEXP_", "WWHD_", "NWIIU_", "SCBL_", "NX_"})
        if (k.rfind(p, 0) == 0) return true;
    return false;
}
inline bool parse_config(const std::string& text, Config& c, std::string* err, bool words = false) {
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        std::string l = text.substr(p, e - p);
        p = e + 1;
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        const size_t eq = l.find('=');
        if (eq == std::string::npos) {
            if (err) *err = "config: '" + l + "' is not key=value";
            return false;
        }
        const std::string k = l.substr(0, eq), v = l.substr(eq + 1);
        auto list = [&](std::vector<std::string>& to) {
            size_t a = 0;
            while (a <= v.size()) {
                size_t b = v.find(',', a);
                if (b == std::string::npos) b = v.size();
                if (b > a) to.push_back(v.substr(a, b - a));
                a = b + 1;
            }
        };
        if (k == "CAP") list(c.caps);
        else if (k == "STOCK") c.stock = v;
        else if (k == "CAND") c.cand = v;
        else if (k == "VARIANTS") c.variants = v;
        else if (k == "OUT") c.out = v;
        else if (k == "ONLY") list(c.only);
        else if (k == "SKIP") list(c.skip);
        else if (words && (k == "YEXP_REMOTE_FRESH" || k == "NWIIU_NX_REMOTE_FRESH")) c.remote_fresh |= v == "1";
        else if (words && harness_word(k)) c.ignored.push_back(k);
        else if (k == "PER") c.per = uint32_t(std::strtoul(v.c_str(), nullptr, 10));
        else if (k == "LIMIT_S") c.limit_s = uint32_t(std::strtoul(v.c_str(), nullptr, 10));
        else {
            if (err) *err = "config: unknown key " + k;
            return false;
        }
    }
    if (c.caps.empty() || c.out.empty() || (c.cand.empty() && c.variants.empty())) {
        if (err) *err = "config: CAP, OUT and CAND and/or VARIANTS are required";
        return false;
    }
    if (c.per == 0) c.per = 1;
    for (const std::string& o : c.only) {
        uint64_t v;
        if (!parse_hex(o, v)) {
            if (err) *err = "config: bad ONLY hash " + o;
            return false;
        }
    }
    for (const std::string& o : c.skip) {
        uint64_t v;
        if (!parse_hex(o, v)) {
            if (err) *err = "config: bad SKIP hash " + o;
            return false;
        }
    }
    return true;
}
// Is this pixel shader one the configuration asks for (ONLY empty or matching, and not in SKIP)?
inline bool wanted_ps(const Config& c, uint64_t ps) {
    for (const std::string& o : c.skip)
        if (prefix_match(o, ps)) return false;
    if (c.only.empty()) return true;
    for (const std::string& o : c.only)
        if (prefix_match(o, ps)) return true;
    return false;
}

// ------------------------------------------------------------------ remote-test agent (nxremote) launch
// The agent starts a build with --overlay=<arm folder or .txt> --remote-home=<agent nro> --remote-id=<id> ... (no
// config path): the configuration is then the arm's env.txt (words=true), and the run folder OUT must lie below
// sdmc:/nxport/runs/ (the agent fetches files only from there; its name goes to sdmc:/nxport/latest.txt).
inline std::string arg_of(const std::vector<std::string>& args, const std::string& name) {
    for (size_t i = 1; i < args.size(); i++)
        if (args[i].size() > name.size() + 1 && args[i].compare(0, name.size(), name) == 0 && args[i][name.size()] == '=')
            return args[i].substr(name.size() + 1);
    return {};
}
struct Launch {
    bool remote = false;  // started by the agent (an --overlay= argument)
    std::string cfg;      // the configuration file
    std::string home;     // --remote-home: the agent's NRO
};
// argv -> where the configuration is. Plain launch: argv[1] when it is not an option, else bench.txt beside the NRO,
// else sdmc:/switch/yexpshbench/bench.txt (the caller falls back to that one when the first is empty).
inline Launch launch_of(const std::vector<std::string>& args) {
    Launch l;
    std::string ov = arg_of(args, "--overlay");
    if (!ov.empty()) {
        while (ov.size() > 1 && ov.back() == '/') ov.pop_back();
        l.remote = true;
        l.cfg = ov.size() >= 4 && ov.compare(ov.size() - 4, 4, ".txt") == 0 ? ov : ov + "/env.txt";
        l.home = arg_of(args, "--remote-home");
        return l;
    }
    if (args.size() > 1 && args[1].rfind("--", 0) != 0) l.cfg = args[1];
    else if (!args.empty()) {
        const size_t s = args[0].find_last_of('/');
        if (s != std::string::npos) l.cfg = args[0].substr(0, s + 1) + "bench.txt";
    }
    return l;
}
// the agent's run folder rule: sdmc:/nxport/runs/<name>, name = [A-Za-z0-9_-]{1,48} -> the name, else ""
inline std::string run_name_of(const std::string& out) {
    static const std::string pre = "sdmc:/nxport/runs/";
    if (out.size() <= pre.size() || out.compare(0, pre.size(), pre) != 0) return {};
    std::string n = out.substr(pre.size());
    while (!n.empty() && n.back() == '/') n.pop_back();
    if (n.empty() || n.size() > 48) return {};
    for (char ch : n)
        if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')) return {};
    return n;
}
// summary.txt (key=value) for the queue: counts of this start and whether every row is done
inline std::string summary_text(bool complete, uint64_t rows, uint64_t exact, uint64_t other, uint64_t hang) {
    return "bench=yexpshbench\ncomplete=" + std::string(complete ? "1" : "0") + "\nrows=" + std::to_string(rows) +
           "\nexact=" + std::to_string(exact) + "\nnot_exact=" + std::to_string(other) + "\nhang=" + std::to_string(hang) + "\n";
}

// ------------------------------------------------------------------ comparison
struct Diff {
    uint64_t bytes = 0;      // differing bytes
    int64_t first = -1;      // offset of the first
};
inline Diff compare(const uint8_t* a, const uint8_t* b, size_t n) {
    Diff d;
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i]) {
            if (d.first < 0) d.first = int64_t(i);
            d.bytes++;
        }
    return d;
}

// ------------------------------------------------------------------ rows and resume
// results.tsv: one row per (capture file, record index, tag); tag "stock" = the stock determinism row.
// columns: file rec ps tag cand_sha16 stock_match bind status F R S fdiff rdiff sdiff note
// status: EXACT (F R S all equal), STORED (R and S equal, F not), DIFF, NONDET (stock twice differed), SKIP (why in
// note), HANG (the bench did not come back from this row: found in progress.txt at the next start)
inline const char* kHeaderRow = "file\trec\tps\ttag\tcand_sha16\tstock_match\tbind\tstatus\tF\tR\tS\tfdiff\trdiff\tsdiff\tnote";
struct Row {
    std::string file;
    uint32_t rec = 0;
    uint64_t ps = 0;
    std::string tag, cand_sha, status, note;
    int stock_match = -1, bind = -1;  // -1 = not known
    int f = -1, r = -1, s = -1;       // 1 equal, 0 differs, -1 not run
    uint64_t fdiff = 0, rdiff = 0, sdiff = 0;
};
inline std::string row_key(const std::string& file, uint32_t rec, const std::string& tag) {
    return file + "\t" + std::to_string(rec) + "\t" + tag;
}
inline std::string format_row(const Row& r) {
    char b[160];
    std::snprintf(b, sizeof b, "\t%d\t%d\t%s\t%d\t%d\t%d\t%llu\t%llu\t%llu\t", r.stock_match, r.bind, r.status.c_str(), r.f,
                  r.r, r.s, (unsigned long long)r.fdiff, (unsigned long long)r.rdiff, (unsigned long long)r.sdiff);
    return r.file + "\t" + std::to_string(r.rec) + "\t" + hex16(r.ps) + "\t" + r.tag + "\t" +
           (r.cand_sha.empty() ? "-" : r.cand_sha) + b + (r.note.empty() ? "-" : r.note);
}
inline std::string status_of(int f, int r, int s) {
    if (f < 0 || r < 0 || s < 0) return "SKIP";
    if (f && r && s) return "EXACT";
    if (r && s) return "STORED";
    return "DIFF";
}
constexpr int kColumns = 15;
inline int fields(const std::string& l) {
    int n = 1;
    for (char c : l) n += c == '\t';
    return n;
}
// the pixel shader of the row in progress.txt (line 2), 0 if none
inline uint64_t progress_ps(const std::string& progress) {
    const size_t a = progress.find('\n');
    if (a == std::string::npos) return 0;
    std::string l = progress.substr(a + 1, 16);
    uint64_t v = 0;
    return l.size() == 16 && parse_hex(l, v) ? v : 0;
}
// keys of rows already in results.tsv (a rerun skips them)
inline std::set<std::string> done_keys(const std::string& results) {
    std::set<std::string> k;
    size_t p = 0;
    while (p < results.size()) {
        size_t e = results.find('\n', p);
        if (e == std::string::npos) break;  // a torn last line is not done
        const std::string l = results.substr(p, e - p);
        p = e + 1;
        size_t t1 = l.find('\t'), t2 = t1 == std::string::npos ? t1 : l.find('\t', t1 + 1),
               t3 = t2 == std::string::npos ? t2 : l.find('\t', t2 + 1), t4 = t3 == std::string::npos ? t3 : l.find('\t', t3 + 1);
        if (t4 == std::string::npos || l.compare(0, 4, "file") == 0 || fields(l) != kColumns) continue;
        k.insert(l.substr(0, t2) + "\t" + l.substr(t3 + 1, t4 - t3 - 1));
    }
    return k;
}
// keys of stock rows whose record is not run again: HANG (the stock draw hung) or SKIP (incomplete, no coverage, queue
// error, the stock DKSH does not load)
inline std::set<std::string> bad_stock_keys(const std::string& results) {
    std::set<std::string> k;
    size_t p = 0;
    while (p < results.size()) {
        size_t e = results.find('\n', p);
        if (e == std::string::npos) break;
        const std::string l = results.substr(p, e - p);
        p = e + 1;
        if (fields(l) != kColumns) continue;
        std::vector<std::string> f;
        for (size_t a = 0;;) {
            const size_t b = l.find('\t', a);
            f.push_back(l.substr(a, b == std::string::npos ? std::string::npos : b - a));
            if (b == std::string::npos) break;
            a = b + 1;
        }
        if (f[3] == "stock" && (f[7] == "HANG" || f[7] == "SKIP")) k.insert(f[0] + "\t" + f[1] + "\t" + f[3]);
    }
    return k;
}
// progress.txt holds the key of the row being run; a start that finds a key not in results.tsv: that row hung
inline std::string hung_key(const std::string& progress, const std::set<std::string>& done) {
    std::string k = progress.substr(0, progress.find('\n'));  // line 1: the row key, line 2: its pixel shader
    while (!k.empty() && k.back() == '\r') k.pop_back();
    return k.empty() || done.count(k) ? std::string() : k;
}

}  // namespace shbench
