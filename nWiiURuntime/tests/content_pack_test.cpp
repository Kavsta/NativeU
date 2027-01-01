// nxcpak: content pack reader (runtime/content_pack.h) on synthetic trees.
//   content_pack_test                      unit tests
//   content_pack_test <index> <content>    cross-check: every file of <content> read back from the pack (e.g. an index
//                                          written by tools/nx_cpak.py) must be byte-identical; listings must match
#include "runtime/content_pack.h"

#include <zstd.h>

#include "cpak_test_util.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <istream>
#include <iterator>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace cpak = nwii::runtime::cpak;

static void require(bool ok, const std::string& what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what.c_str()); std::exit(1); }
}

static std::string pattern(size_t n, uint32_t seed) {
    std::string s(n, '\0');
    for (size_t i = 0; i < n; ++i) { seed = seed * 1103515245u + 12345u; s[i] = char(seed >> 16); }
    return s;
}
static void write(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
}
static std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
static std::string read_stream(const cpak::Pack& pk, uint32_t file) {
    auto buf = pk.open_stream(file);
    std::istream in(buf.get());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

static int cross_check(const fs::path& index, const fs::path& content) {
    std::string error;
    auto pk = cpak::Pack::open(index, &error);
    require(pk != nullptr, "open " + index.string() + ": " + error);
    size_t n = 0;
    uint64_t bytes = 0;
    for (auto it = fs::recursive_directory_iterator(content); it != fs::recursive_directory_iterator(); ++it) {
        const auto rel = it->path().lexically_relative(content).generic_string();
        const auto name = it->path().filename().string();
        if (name.rfind("._", 0) == 0 || name == ".DS_Store") continue;
        const auto node = pk->find(rel);
        require(node.has_value(), "in pack: " + rel);
        if (it->is_directory()) {
            require(node->is_dir, "dir: " + rel);
            std::set<std::string> want, got;
            for (const auto& e : fs::directory_iterator(it->path())) {
                const auto leaf = e.path().filename().string();
                if (leaf.rfind("._", 0) != 0 && leaf != ".DS_Store") want.insert(leaf);
            }
            for (const auto& c : *pk->list(rel)) got.insert(c.name);
            require(want == got, "listing of " + rel);
            continue;
        }
        const auto src = slurp(it->path());
        std::string back(src.size(), '\0');
        require(pk->read(node->file, 0, back.data(), back.size()) == src.size() && back == src, "bytes of " + rel);
        ++n;
        bytes += src.size();
    }
    require(n == pk->files().size(), "file count " + std::to_string(n) + " vs pack " + std::to_string(pk->files().size()));
    std::printf("content_pack cross-check OK: %zu files, %llu bytes, %zu parts\n", n,
                static_cast<unsigned long long>(bytes), pk->part_count());
    return 0;
}


// ---- relsize: version 2 (chunked zstd)
static std::string texty(size_t n, uint32_t seed) {  // compressible: words from a small alphabet
    std::string s;
    s.reserve(n + 16);
    while (s.size() < n) {
        seed = seed * 1103515245u + 12345u;
        const uint32_t w = (seed >> 16) % 61;
        s += "yarn";
        s += char('a' + w % 26);
        s += char('0' + w % 10);
        if (w % 7 == 0) s += "\n";
    }
    s.resize(n);
    return s;
}
static void rewrite_sum(std::string& idx) {
    const uint64_t sum = cpak::fnv1a64(idx.data() + cpak::kHeaderBytes, idx.size() - cpak::kHeaderBytes);
    std::memcpy(idx.data() + 40, &sum, 8);
}
static void copy_pack(const fs::path& index, const fs::path& to, size_t parts) {
    fs::create_directories(to.parent_path());
    fs::copy_file(index, to, fs::copy_options::overwrite_existing);
    for (size_t i = 0; i < parts; ++i) {
        char s[8];
        std::snprintf(s, sizeof s, ".%03zu", i);
        fs::copy_file(index.string() + s, to.string() + s, fs::copy_options::overwrite_existing);
    }
}

static void test_chunked(int threads, const std::string& dict) {
    const bool threaded = threads > 0;
    const std::string tag = std::string(threaded ? "threads " + std::to_string(threads) : "inline") + (dict.empty() ? "" : "+dict") + ": ";
    setenv("NWIIU_FS_CPAK_THREAD", std::to_string(threads).c_str(), 1);
    const auto root = fs::temp_directory_path() /
                      ("nwiiu-cpak2-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto content = root / "title" / "content";
    const uint32_t C = 65536;
    const std::string text = texty(1300000, 5), noise = pattern(300000, 9);
    const std::string mixed = texty(200000, 6) + pattern(200000, 7) + texty(215000, 8);  // raw chunks inside
    write(content / "Stage" / "Text.gfa", text);
    write(content / "Stage" / "noise.bfstm", noise);
    write(content / "Stage" / "Sub" / "Mixed.bin", mixed);
    write(content / "a.txt", "hello");
    write(content / "exact.bin", texty(2 * C, 11));  // size = a whole number of chunks
    write(content / "empty.bin", "");
    fs::create_directories(content / "EmptyDir");
    const auto index = root / "title" / "content.cpak";
    const size_t parts = cpak_test::pack_v2(content, index, C, 300000, 4096, 3, dict);
    require(parts >= 2, tag + "two parts");
    std::string error;
    auto pk = cpak::Pack::open(index, &error);
    require(pk != nullptr, tag + "open v2: " + error);
    require(pk->version() == 2 && pk->chunk_bytes() == C && pk->dict_bytes() == dict.size(), tag + "v2 header");
    require(pk->worker_thread() == threaded, tag + "decode thread mode");
    require(pk->stored_bytes() < pk->total_bytes() && pk->total_bytes() == text.size() + noise.size() + mixed.size() + 5 + 2 * C,
            tag + "stored smaller than raw");
    const auto id = [&](const char* name) { return pk->find(name)->file; };
    require(pk->files()[id("stage/text.gfa")].chunked, tag + "compressible file is chunked");
    require(!pk->files()[id("stage/noise.bfstm")].chunked, tag + "incompressible file stays raw (version-1 read path)");
    require(!pk->files()[id("a.txt")].chunked && !pk->files()[id("empty.bin")].chunked, tag + "tiny/empty files raw");
    require(pk->files()[id("stage/sub/mixed.bin")].chunked, tag + "mixed file chunked");
    require(pk->find("emptydir") && pk->find("emptydir")->is_dir && pk->list("Stage")->size() == 3, tag + "listings");
    // whole files + streams, every file
    for (const auto& f : pk->files()) {
        const auto src = slurp(content / f.name);
        std::string back(src.size() + 10, '\1');
        require(pk->read(id(f.name.c_str()), 0, back.data(), back.size()) == src.size(), tag + "whole read size: " + f.name);
        back.resize(src.size());
        require(back == src, tag + "whole read bytes: " + f.name);
        require(read_stream(*pk, id(f.name.c_str())) == src, tag + "stream bytes: " + f.name);
    }
    // random access: any (offset, length), chunk edges included
    uint32_t seed = 77;
    const auto rnd = [&] { seed = seed * 1103515245u + 12345u; return seed >> 8; };
    const std::pair<const char*, const std::string*> subjects[] = {
        {"Stage/Text.gfa", &text}, {"Stage/Sub/Mixed.bin", &mixed}, {"Stage/noise.bfstm", &noise}};
    std::string buf;
    for (int i = 0; i < 1500; ++i) {
        const auto& [name, src] = subjects[i % 3];
        uint64_t off = rnd() % src->size();
        size_t len = 1 + rnd() % (i % 10 == 0 ? 400000 : 9000);
        if (i % 13 == 0) off = (off / C) * C;                      // chunk start
        if (i % 17 == 0) len = size_t(C - off % C);                // ends on a chunk edge
        if (i % 19 == 0) { off = (off / C) * C; len = 3 * C; }     // whole chunks only (direct path)
        const size_t want = size_t(std::min<uint64_t>(len, src->size() - off));
        buf.assign(len, '\2');
        require(pk->read(id(name), off, buf.data(), len) == want && buf.compare(0, want, *src, off, want) == 0,
                tag + "random read " + name + " @" + std::to_string(off) + "+" + std::to_string(len));
    }
    require(pk->read(id("Stage/Text.gfa"), text.size(), buf.data(), 10) == 0, tag + "read at EOF");
    // sequential small reads through the stream: served by read-ahead when there is a worker
    {
        const auto mid = pk->stats();
        require(mid.errors == 0 && mid.chunks > 0, tag + "random reads decoded chunks");
        pk = cpak::Pack::open(index, &error);  // empty chunk cache: the stream below is served by read-ahead alone
        require(pk != nullptr, tag + "reopen");
        const auto before = pk->stats();
        auto sb = pk->open_stream(id("Stage/Text.gfa"));
        std::istream in(sb.get());
        std::string piece(3000, '\0');
        uint64_t pos = 0;
        while (pos + 3000 <= text.size()) {
            in.read(piece.data(), 3000);
            require(in.gcount() == 3000 && piece == text.substr(pos, 3000), tag + "sequential read at " + std::to_string(pos));
            pos += 3000;
            if (threaded && pos % 60000 == 0) pk->drain();  // deterministic: the queued read-ahead lands first
        }
        in.seekg(-7, std::ios::end);
        in.read(piece.data(), 100);
        require(in.gcount() == 7 && piece.substr(0, 7) == text.substr(text.size() - 7), tag + "stream tail");
        pk->drain();
        const auto after = pk->stats();
        if (threaded) require(after.ahead_hits > before.ahead_hits + 5, tag + "read-ahead chunks were used");
        else require(after.ahead_chunks == 0, tag + "no read-ahead without a worker");
    }
    // concurrent readers
    {
        std::vector<std::thread> pool;
        std::atomic<int> bad{0};
        for (int t = 0; t < 4; ++t) {
            pool.emplace_back([&, t] {
                uint32_t s = 1000 + t;
                std::string b;
                for (int i = 0; i < 300; ++i) {
                    s = s * 1103515245u + 12345u;
                    const std::string& src = (i + t) % 2 ? text : mixed;
                    const uint32_t file = (i + t) % 2 ? id("Stage/Text.gfa") : id("Stage/Sub/Mixed.bin");
                    const uint64_t off = (s >> 8) % src.size();
                    const size_t len = 1 + (s >> 4) % 150000;
                    const size_t want = size_t(std::min<uint64_t>(len, src.size() - off));
                    b.assign(len, '\3');
                    if (pk->read(file, off, b.data(), len) != want || b.compare(0, want, src, off, want) != 0) ++bad;
                }
            });
        }
        for (auto& t : pool) t.join();
        require(bad == 0, tag + "concurrent reads");
    }
    pk->drain();
    const auto st = pk->stats();
    require(st.errors == 0 && st.chunks > 0 && st.chunk_raw_bytes > 0 && st.stored_read > 0, tag + "decode stats");
    {
        // HW probe on the synthetic pack: runs, checks its own bytes, reports sizes
        const auto b = pk->bench(1 << 20);
        require(b.ok && b.files > 0 && b.chunks > 0 && b.raw > b.stored && b.decoded_raw > b.decoded_stored, tag + "bench");
        require(b.line().find("cpakbench: ok=1") == 0 && b.line().find("decode_mb_s=") != std::string::npos, tag + "bench line");
        require(pk->stats().errors == 0, tag + "bench leaves no errors");
    }
    if (threaded) require(st.worker_decodes == st.chunks && st.caller_decodes == 0, tag + "decode only on the worker thread");
    else require(st.caller_decodes == st.chunks && st.worker_decodes == 0, tag + "inline decode");

    // a damaged chunk fails its reads (short read + error), other chunks and files still read
    {
        const auto bad = root / "bad" / "content.cpak";
        copy_pack(index, bad, parts);
        const auto& fe = pk->files()[id("Stage/Text.gfa")];
        require(fe.size > 6 * C, tag + "text spans chunks");
        // chunk 3 of Text.gfa: flip one stored byte in its middle. Chunk offsets come from the index chunk table.
        const std::string idx = slurp(index);
        uint32_t nparts = 0, nfiles = 0, ndirs = 0, strtab = 0;
        std::memcpy(&nfiles, idx.data() + 12, 4);
        std::memcpy(&ndirs, idx.data() + 16, 4);
        std::memcpy(&nparts, idx.data() + 20, 4);
        std::memcpy(&strtab, idx.data() + 28, 4);
        const size_t table = cpak::kHeaderBytes + nparts * cpak::kPartBytes + nfiles * cpak::kFileBytesV2 + ndirs * cpak::kDirBytes + strtab;
        uint64_t at = fe.offset;
        uint32_t len3 = 0;
        for (uint32_t c = 0; c <= 3; ++c) {
            uint32_t w = 0;
            std::memcpy(&w, idx.data() + table + (fe.chunk_first + c) * 4, 4);
            require((w & cpak::kChunkRawBit) == 0, tag + "text chunks are compressed");
            if (c < 3) at += w;
            else len3 = w;
        }
        char suffix[8];
        std::snprintf(suffix, sizeof suffix, ".%03u", unsigned(fe.part));
        {
            std::fstream part(bad.string() + suffix, std::ios::in | std::ios::out | std::ios::binary);
            part.seekg(std::streamoff(at + len3 / 2));
            char b = 0;
            part.get(b);
            part.seekp(std::streamoff(at + len3 / 2));
            part.put(char(b ^ 0x5a));
        }
        auto bp = cpak::Pack::open(bad, &error);
        require(bp != nullptr, tag + "damaged-chunk pack still opens (index intact): " + error);
        const uint32_t tf = bp->find("Stage/Text.gfa")->file;
        std::string b(size_t(C), '\0');
        require(bp->read(tf, 0, b.data(), C) == C && b == text.substr(0, C), tag + "chunk 0 of the damaged file reads");
        require(bp->read(tf, 3 * uint64_t(C) + 100, b.data(), 50) == 0, tag + "partial read of the damaged chunk fails");
        require(bp->read(tf, 3 * uint64_t(C) + 100, b.data(), 50) == 0, tag + "and fails again (not cached as good)");
        std::string big2(size_t(4 * C), '\0');
        require(bp->read(tf, 2 * uint64_t(C), big2.data(), big2.size()) == 0, tag + "direct read across the damaged chunk fails");
        require(bp->read(tf, 4 * uint64_t(C), b.data(), C) == C && b == text.substr(4 * size_t(C), C), tag + "chunk after the damage reads");
        require(read_stream(*bp, tf).size() < text.size(), tag + "stream stops at the damage");
        require(read_stream(*bp, bp->find("Stage/Sub/Mixed.bin")->file) == mixed, tag + "other files unaffected");
        require(bp->stats().errors >= 3, tag + "errors counted");
    }
    // damaged / inconsistent version-2 indexes are refused
    {
        const auto bad = root / "bad2" / "content.cpak";
        copy_pack(index, bad, parts);
        const std::string good = slurp(index);
        uint32_t nparts = 0, nfiles = 0, ndirs = 0, strtab = 0, nchunks = 0;
        std::memcpy(&nfiles, good.data() + 12, 4);
        std::memcpy(&ndirs, good.data() + 16, 4);
        std::memcpy(&nparts, good.data() + 20, 4);
        std::memcpy(&strtab, good.data() + 28, 4);
        std::memcpy(&nchunks, good.data() + 52, 4);
        const size_t files_at = cpak::kHeaderBytes + nparts * cpak::kPartBytes;
        const size_t table = files_at + nfiles * cpak::kFileBytesV2 + ndirs * cpak::kDirBytes + strtab;
        const auto refuse = [&](std::string idx, const char* why, const char* what) {
            rewrite_sum(idx);
            write(bad, idx);
            require(!cpak::Pack::open(bad, &error) && error.find(why) != std::string::npos,
                    tag + what + " refused (" + error + ")");
        };
        {
            std::string w = good;
            const uint32_t chunk = 65536 + 4096;  // not a power of two
            std::memcpy(w.data() + 48, &chunk, 4);
            refuse(w, "chunk size", "odd chunk size");
        }
        {
            std::string w = good;  // one chunk length off by one: the sum no longer matches stored_size
            uint32_t v = 0;
            std::memcpy(&v, w.data() + table, 4);
            v += 1;
            std::memcpy(w.data() + table, &v, 4);
            refuse(w, "add up", "chunk length sum");
        }
        {
            std::string w = good;  // zero-length chunk
            const uint32_t v = 0;
            std::memcpy(w.data() + table + 4, &v, 4);
            refuse(w, "chunk length", "zero chunk");
        }
        size_t chunked_file = nfiles;
        for (uint32_t i = 0; i < nfiles; ++i) {
            uint32_t method = 0;
            std::memcpy(&method, good.data() + files_at + i * cpak::kFileBytesV2 + 68, 4);
            if (method == 1) { chunked_file = i; break; }
        }
        require(chunked_file < nfiles, tag + "found a chunked entry");
        {
            std::string w = good;  // chunk_first beyond the table
            const uint32_t v = nchunks;
            std::memcpy(w.data() + files_at + chunked_file * cpak::kFileBytesV2 + 64, &v, 4);
            refuse(w, "chunk table range", "chunk_first out of range");
        }
        {
            std::string w = good;  // unknown method
            const uint32_t v = 7;
            std::memcpy(w.data() + files_at + chunked_file * cpak::kFileBytesV2 + 68, &v, 4);
            refuse(w, "bad method", "unknown method");
        }
        {
            std::string w = good;  // stored range past the part
            const uint64_t v = uint64_t(1) << 40;
            std::memcpy(w.data() + files_at + chunked_file * cpak::kFileBytesV2 + 56, &v, 8);
            refuse(w, "outside its part", "stored size past the part");
        }
        write(bad, good.substr(0, good.size() - 3));
        require(!cpak::Pack::open(bad, &error), tag + "truncated v2 index refused");
        write(bad, good);
        require(cpak::Pack::open(bad, &error) != nullptr, tag + "intact copy opens");
    }
    pk.reset();
    unsetenv("NWIIU_FS_CPAK_THREAD");
    fs::remove_all(root);
}

static void test_chunked_words() {
    // NWIIU_FS_CPAK_AHEAD_KB=0: no read-ahead; NWIIU_FS_CPAK_STEAL_MS=0: the caller may decode a chunk nobody started
    const auto root = fs::temp_directory_path() /
                      ("nwiiu-cpak3-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto content = root / "title" / "content";
    const std::string text = texty(900000, 21);
    write(content / "t.gfa", text);
    const auto index = root / "title" / "content.cpak";
    cpak_test::pack_v2(content, index, 4096);
    std::string error;
    setenv("NWIIU_FS_CPAK_AHEAD_KB", "0", 1);
    {
        auto pk = cpak::Pack::open(index, &error);
        require(pk != nullptr, "words: open");
        require(read_stream(*pk, 0) == text, "words: bytes without read-ahead");
        pk->drain();
        require(pk->stats().ahead_chunks == 0 && pk->stats().caller_decodes == 0, "AHEAD_KB=0: no read-ahead, worker decodes");
    }
    unsetenv("NWIIU_FS_CPAK_AHEAD_KB");
    setenv("NWIIU_FS_CPAK_STEAL_MS", "0", 1);
    {
        auto pk = cpak::Pack::open(index, &error);
        require(pk != nullptr, "words: open 2");
        std::string b(100, '\0');
        for (uint64_t off = 10; off + 100 < text.size(); off += 4096 * 5)
            require(pk->read(0, off, b.data(), 100) == 100 && b == text.substr(off, 100), "STEAL_MS=0 bytes");
        pk->drain();
        const auto st = pk->stats();
        require(st.errors == 0 && st.caller_decodes + st.worker_decodes == st.chunks, "STEAL_MS=0 stats");
    }
    unsetenv("NWIIU_FS_CPAK_STEAL_MS");
    // 4 MiB chunks (the largest size) and a chunk-size-1 file
    {
        const auto c2 = root / "t2" / "content";
        const std::string big = texty((4u << 20) + 12345, 31), edge = texty((4u << 20) - 1, 32);
        write(c2 / "big.gfa", big);
        write(c2 / "edge.gfa", edge);
        cpak_test::pack_v2(c2, root / "t2" / "content.cpak", 4u << 20);
        auto pk = cpak::Pack::open(root / "t2" / "content.cpak", &error);
        require(pk != nullptr && pk->chunk_bytes() == (4u << 20), "4 MiB chunks open: " + error);
        require(read_stream(*pk, pk->find("big.gfa")->file) == big && read_stream(*pk, pk->find("edge.gfa")->file) == edge,
                "4 MiB chunk bytes");
        std::string b(40000, '\0');
        require(pk->read(pk->find("big.gfa")->file, (4u << 20) - 30000, b.data(), b.size()) == b.size() &&
                    b == big.substr((4u << 20) - 30000, b.size()), "read across a 4 MiB chunk edge");
    }
    fs::remove_all(root);
}

// cpak-drain (12-27): drain() hung forever with both workers idle (3 sightings in full ctest runs). A read-ahead
// chunk that a reader needs before the worker starts it is queued twice (later + urgent). The worker decodes the
// urgent copy, later pops the read-ahead copy, finds the slot ready and drops it; that drop emptied the queues
// without a notify, so a drain() already waiting (it woke on the earlier finish and still saw the queued copy)
// slept forever. The worker hook makes that order certain: read-ahead jobs wait until the reader moved chunk 4 to
// the urgent queue, and the stale job waits 200 ms so drain() is surely asleep on the condition variable first.
static std::atomic<const cpak::Pack*> g_drain_pack{nullptr};
static std::atomic<int> g_drain_stale{0};
static std::atomic<bool> g_drain_called{false};
static void drain_hook(cpak::WorkerJob kind) {
    using namespace std::chrono;
    if (kind == cpak::WorkerJob::ahead) {
        const auto t0 = steady_clock::now();
        const cpak::Pack* pk = g_drain_pack.load();
        // ahead_hits turns 1 under the codec lock together with the urgent push of chunk 4, and urgent jobs go
        // first: no read-ahead job starts before chunk 4 is queued twice (whichever thread gets here first)
        while (pk && pk->stats().ahead_hits == 0 && steady_clock::now() - t0 < seconds(5))
            std::this_thread::sleep_for(milliseconds(1));
    } else if (kind == cpak::WorkerJob::stale) {
        g_drain_stale.fetch_add(1);
        const auto t0 = steady_clock::now();
        while (!g_drain_called && steady_clock::now() - t0 < seconds(5)) std::this_thread::sleep_for(milliseconds(1));
        std::this_thread::sleep_for(milliseconds(200));
    }
}
static void test_drain_stale_job() {
    using namespace std::chrono;
    const auto root = fs::temp_directory_path() /
                      ("nwiiu-cpak4-" + std::to_string(steady_clock::now().time_since_epoch().count()));
    const auto content = root / "title" / "content";
    const std::string text = texty(16 * 4096, 41);
    write(content / "t.gfa", text);
    const auto index = root / "title" / "content.cpak";
    cpak_test::pack_v2(content, index, 4096);
    unsetenv("NWIIU_FS_CPAK_STEAL_MS");  // a stolen chunk 4 would change the counts below
    setenv("NWIIU_FS_CPAK_THREAD", "1", 1);
    setenv("NWIIU_FS_CPAK_AHEAD_KB", "16", 1);  // 4 chunks of read-ahead
    std::string error;
    auto pk = cpak::Pack::open(index, &error);
    unsetenv("NWIIU_FS_CPAK_THREAD");
    unsetenv("NWIIU_FS_CPAK_AHEAD_KB");
    require(pk != nullptr && pk->worker_thread(), "drain: open: " + error);
    g_drain_pack = pk.get();
    cpak::set_worker_hook(drain_hook);
    std::string b(100, '\0');
    // chunk 0 (urgent), then chunks 1-4 queued as read-ahead; the worker holds them in the hook
    require(pk->read(0, 0, b.data(), 100) == 100 && b == text.substr(0, 100), "drain: read chunk 0");
    // not sequential (no new read-ahead): chunk 4 is still a queued read-ahead job -> moved to the urgent queue
    require(pk->read(0, 4 * 4096 + 10, b.data(), 100) == 100 && b == text.substr(4 * 4096 + 10, 100), "drain: read chunk 4");
    std::atomic<bool> drained{false};
    std::thread t([&] {
        g_drain_called = true;  // the stale job's 200 ms start here, not before the drain thread runs
        pk->drain();
        drained = true;
    });
    const auto t0 = steady_clock::now();
    while (!drained && steady_clock::now() - t0 < seconds(5)) std::this_thread::sleep_for(milliseconds(5));
    if (!drained) {
        std::fprintf(stderr, "FAIL: drain: drain() still waiting 5 s after the last job (lost wake-up on a dropped stale job)\n");
        std::fflush(stderr);
        fs::remove_all(root);
        std::_Exit(1);  // the drain thread can never be joined
    }
    t.join();
    cpak::set_worker_hook(nullptr);
    const auto st = pk->stats();
    require(st.ahead_hits == 1 && st.ahead_chunks == 4, "drain: chunk 4 moved from read-ahead to urgent");
    require(g_drain_stale.load() == 1, "drain: the read-ahead copy of chunk 4 was dropped as stale (got " +
                                           std::to_string(g_drain_stale.load()) + ")");
    require(st.worker_decodes == 5 && st.errors == 0, "drain: chunks 0-4 decoded once each on the worker");
    g_drain_pack = nullptr;
    pk.reset();
    fs::remove_all(root);
}

// cpak-drain review (12-27): a reader waiting for chunk K could lose it when another reader evicted K (the cache was
// full of pending chunks) between the worker's finish() and the waiter taking the lock back: fetch() returned nullptr
// and the read failed (short read + stats().errors) for a chunk that decoded fine. Tiny cache (3 slots), no
// read-ahead, 2 workers, 6 readers on random chunks: every read must succeed with the right bytes.
static void test_evict_while_waiting() {
    using namespace std::chrono;
    const auto root = fs::temp_directory_path() /
                      ("nwiiu-cpak5-" + std::to_string(steady_clock::now().time_since_epoch().count()));
    const auto content = root / "title" / "content";
    const std::string text = texty(64 * 4096, 51);
    write(content / "t.gfa", text);
    const auto index = root / "title" / "content.cpak";
    cpak_test::pack_v2(content, index, 4096);
    unsetenv("NWIIU_FS_CPAK_STEAL_MS");
    setenv("NWIIU_FS_CPAK_THREAD", "2", 1);
    setenv("NWIIU_FS_CPAK_AHEAD_KB", "0", 1);
    setenv("NWIIU_FS_CPAK_CACHE_KB", "0", 1);  // slots_cap = 3
    std::string error;
    auto pk = cpak::Pack::open(index, &error);
    unsetenv("NWIIU_FS_CPAK_THREAD");
    unsetenv("NWIIU_FS_CPAK_AHEAD_KB");
    unsetenv("NWIIU_FS_CPAK_CACHE_KB");
    require(pk != nullptr && pk->worker_thread(), "evict: open: " + error);
    std::atomic<int> bad{0};
    std::vector<std::thread> readers;
    // each reader: at least 0.6 s and at least 200 reads (a loaded ctest -j box still gets its reads in), at most 20 s
    const auto t0 = steady_clock::now();
    for (uint32_t r = 0; r < 6; ++r)
        readers.emplace_back([&, r] {
            uint32_t seed = 77 + r;
            std::string b(100, '\0');
            for (uint32_t n = 0; bad.load() == 0; ++n) {
                const auto dt = steady_clock::now() - t0;
                if ((n >= 200 && dt >= milliseconds(600)) || dt >= seconds(20)) break;
                seed = seed * 1103515245u + 12345u;
                const uint64_t off = uint64_t((seed >> 8) % 64) * 4096 + 7;
                if (pk->read(0, off, b.data(), 100) != 100 || b != text.substr(off, 100)) bad.fetch_add(1);
            }
        });
    for (auto& t : readers) t.join();
    pk->drain();
    const auto st = pk->stats();
    require(bad.load() == 0 && st.errors == 0, "evict: reads failed while their chunk was evicted (bad " +
                                                   std::to_string(bad.load()) + ", errors " + std::to_string(st.errors) + ")");
    pk.reset();
    fs::remove_all(root);
}

// cpak-drain: a reader that was woken gives its slot back. If the waiter count stayed up, make_room() could never
// evict and the cache would grow past its cap: here chunk 0 must be gone after 9 newer chunks went through 3 slots.
static void test_evict_after_wait() {
    using namespace std::chrono;
    const auto root = fs::temp_directory_path() /
                      ("nwiiu-cpak6-" + std::to_string(steady_clock::now().time_since_epoch().count()));
    const auto content = root / "title" / "content";
    const std::string text = texty(10 * 4096, 61);
    write(content / "t.gfa", text);
    const auto index = root / "title" / "content.cpak";
    cpak_test::pack_v2(content, index, 4096);
    unsetenv("NWIIU_FS_CPAK_STEAL_MS");
    setenv("NWIIU_FS_CPAK_THREAD", "1", 1);
    setenv("NWIIU_FS_CPAK_AHEAD_KB", "0", 1);
    setenv("NWIIU_FS_CPAK_CACHE_KB", "0", 1);  // slots_cap = 3
    std::string error;
    auto pk = cpak::Pack::open(index, &error);
    unsetenv("NWIIU_FS_CPAK_THREAD");
    unsetenv("NWIIU_FS_CPAK_AHEAD_KB");
    unsetenv("NWIIU_FS_CPAK_CACHE_KB");
    require(pk != nullptr && pk->worker_thread(), "release: open: " + error);
    std::string b(100, '\0');
    for (uint32_t c : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 0u})
        require(pk->read(0, c * 4096 + 7, b.data(), 100) == 100 && b == text.substr(c * 4096 + 7, 100), "release: read");
    const auto st = pk->stats();
    require(st.cache_hits == 0 && st.worker_decodes == 11,
            "release: chunk 0 still cached, slots are not released after a wait (hits " + std::to_string(st.cache_hits) +
                ", decodes " + std::to_string(st.worker_decodes) + ")");
    pk.reset();
    fs::remove_all(root);
}

// relsize: content_pack_test --same <index A> <index B>: every file of pack B read through the runtime reader must
// equal the same file of pack A (whole, in 8 MiB pieces, plus random ranges). Checks a re-packed (chunked) pack
// against the pack it was made from without the loose files. --bench <index> [MiB] prints the cpakbench line.
static int same_packs(const fs::path& ia, const fs::path& ib) {
    std::string error;
    auto a = cpak::Pack::open(ia, &error);
    require(a != nullptr, "open " + ia.string() + ": " + error);
    auto b = cpak::Pack::open(ib, &error);
    require(b != nullptr, "open " + ib.string() + ": " + error);
    uint64_t bytes = 0, ranges = 0;
    uint32_t seed = 99;
    std::string x(8u << 20, '\0'), y(8u << 20, '\0');
    for (uint32_t i = 0; i < b->files().size(); ++i) {
        const auto& f = b->files()[i];
        const auto na = a->find(f.name);
        require(na && !na->is_dir && na->size == f.size, "in A with the same size: " + f.name);
        require(a->files()[na->file].sha256 == f.sha256, "index sha256 equal: " + f.name);
        for (uint64_t off = 0; off < f.size; off += x.size()) {
            const size_t n = size_t(std::min<uint64_t>(x.size(), f.size - off));
            require(a->read(na->file, off, x.data(), n) == n && b->read(i, off, y.data(), n) == n &&
                        std::memcmp(x.data(), y.data(), n) == 0, "bytes of " + f.name + " @" + std::to_string(off));
            bytes += n;
        }
        for (int k = 0; k < 4 && f.size > 1; ++k) {
            seed = seed * 1103515245u + 12345u;
            const uint64_t off = (uint64_t(seed) * 2654435761u) % f.size;
            seed = seed * 1103515245u + 12345u;
            const size_t n = size_t(std::min<uint64_t>(1 + (seed >> 8) % 700000, f.size - off));
            require(a->read(na->file, off, x.data(), n) == n && b->read(i, off, y.data(), n) == n &&
                        std::memcmp(x.data(), y.data(), n) == 0, "range of " + f.name + " @" + std::to_string(off));
            ++ranges;
        }
    }
    b->drain();
    const auto st = b->stats();
    require(st.errors == 0, "no read errors");
    std::printf("content_pack same OK: %zu files, %llu bytes, %llu random ranges; B: version %u, chunk %u, stored %llu, "
                "chunks decoded %llu (worker %llu, caller %llu), ahead hits %llu\n",
                b->files().size(), (unsigned long long)bytes, (unsigned long long)ranges, b->version(), b->chunk_bytes(),
                (unsigned long long)b->stored_bytes(), (unsigned long long)st.chunks, (unsigned long long)st.worker_decodes,
                (unsigned long long)st.caller_decodes, (unsigned long long)st.ahead_hits);
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 4 && std::string(argv[1]) == "--same") return same_packs(argv[2], argv[3]);
    if (argc >= 3 && std::string(argv[1]) == "--bench") {
        std::string error;
        auto pk = cpak::Pack::open(argv[2], &error);
        require(pk != nullptr, "open: " + error);
        const auto b = pk->bench(uint64_t(argc > 3 ? std::atoi(argv[3]) : 64) << 20);
        std::puts(b.line().c_str());
        return b.ok ? 0 : 1;
    }
    if (argc == 3) return cross_check(argv[1], argv[2]);
    const auto root = fs::temp_directory_path() /
                      ("nwiiu-cpak-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto content = root / "title" / "content";
    const std::string big = pattern(300000, 1), mid = pattern(70000, 2);
    write(content / "Common" / "Big.BIN", big);
    write(content / "Common" / "a.txt", "hello");
    write(content / "Common" / "Sub" / "Mid.dat", mid);
    write(content / "Model" / "x.bfres", pattern(1000, 3));
    write(content / "empty.bin", "");
    fs::create_directories(content / "EmptyDir");
    const auto index = root / "title" / "content.cpak";
    // cap 350000: Big (300000) fills part 0, the rest goes to part 1 -> part boundary + files in both parts
    const size_t parts = cpak_test::pack(content, index, 350000);
    require(parts >= 2, "test pack spans two parts");

    std::string error;
    auto pk = cpak::Pack::open(index, &error);
    require(pk != nullptr, "open: " + error);
    require(pk->files().size() == 5 && pk->part_count() == parts, "index counts");
    require(pk->total_bytes() == big.size() + 5 + mid.size() + 1000, "total bytes");

    // index build + case-insensitive lookup + canonical true case
    std::string canon;
    auto n = pk->find("common/big.bin", &canon);
    require(n && !n->is_dir && n->size == big.size() && canon == "Common/Big.BIN", "case-insensitive file + canonical");
    n = pk->find("COMMON//./sub", &canon);
    require(n && n->is_dir && canon == "Common/Sub", "dir lookup, empty and . components, canonical");
    n = pk->find("", &canon);
    require(n && n->is_dir && canon.empty(), "root is a directory");
    require(pk->find("emptydir") && pk->find("emptydir")->is_dir, "empty directory kept");
    require(pk->list("EmptyDir") && pk->list("EmptyDir")->empty(), "empty directory lists nothing");
    require(!pk->find("Common/none.bin"), "missing file");
    require(pk->miss_reason("Common/a.txt/x") == cpak::Miss::NotDir, "path through a file is NotDir");
    require(pk->miss_reason("Nope/x") == cpak::Miss::NotFound, "missing dir is NotFound");
    const auto* top = pk->list("");
    require(top && top->size() == 4 && (*top)[0].name == "Common" && (*top)[1].name == "EmptyDir" &&
                (*top)[2].name == "Model" && (*top)[3].name == "empty.bin",
            "root listing sorted bytewise, dirs and files");
    const auto* common = pk->list("common");
    require(common && common->size() == 3 && (*common)[0].name == "Big.BIN" && (*common)[0].size == big.size() &&
                (*common)[2].name == "a.txt" && (*common)[1].is_dir,
            "dir listing true case + sizes");
    require(pk->list("Common/a.txt") == nullptr, "file does not list");

    // reads: whole files on both sides of the part boundary, clamped tails, empty file
    for (const auto& f : pk->files()) {
        const auto src = slurp(content / f.name);
        std::string back(src.size() + 10, '\0');
        const auto id = pk->find(f.name)->file;
        require(pk->read(id, 0, back.data(), back.size()) == src.size(), "read clamps at EOF: " + f.name);
        back.resize(src.size());
        require(back == src, "bytes: " + f.name);
        require(read_stream(*pk, id) == src, "stream bytes: " + f.name);
    }
    require(pk->files()[pk->find("Common/Big.BIN")->file].part != pk->files()[pk->find("Model/x.bfres")->file].part,
            "files in different parts");
    // streambuf: reads spanning the 64 KiB window, seeks inside/outside the window, large direct reads
    {
        auto buf = pk->open_stream(pk->find("Common/Big.BIN")->file);
        std::istream in(buf.get());
        std::string chunk(3000, '\0');
        uint64_t pos = 0;
        while (pos < 140000) {  // 3000-byte reads cross 64 KiB boundaries
            in.read(chunk.data(), 3000);
            require(in.gcount() == 3000 && chunk == big.substr(pos, 3000), "odd-size read at " + std::to_string(pos));
            pos += 3000;
        }
        in.seekg(65530);
        in.read(chunk.data(), 12);
        require(in.gcount() == 12 && chunk.substr(0, 12) == big.substr(65530, 12), "seek inside window");
        in.seekg(10);
        std::string large(200000, '\0');
        in.read(large.data(), std::streamsize(large.size()));
        require(in.gcount() == 200000 && large == big.substr(10, 200000), "large direct read after a back seek");
        require(in.tellg() == std::streampos(200010), "tellg after a direct read");
        in.seekg(-5, std::ios::end);
        in.read(chunk.data(), 100);
        require(in.gcount() == 5 && chunk.substr(0, 5) == big.substr(big.size() - 5), "short read at EOF");
        in.clear();
        in.seekg(0);
        require(in.get() == static_cast<unsigned char>(big[0]), "reread from 0");
    }
    const auto st = pk->stats();
    require(st.reads > 0 && st.errors == 0, "stats");

    // registry + fallback: no pack file -> nullptr (loose content), env 0 -> off, valid pack -> attached
    const std::string key = content.string();
    require(cpak::attach(key, root / "nowhere") == nullptr && cpak::for_root(key) == nullptr, "no pack -> loose");
    require(cpak::attach(key, root / "title") != nullptr && cpak::for_root(key) != nullptr, "pack attached");
    setenv("NWIIU_FS_CPAK", "0", 1);
    require(cpak::attach(key, root / "title") == nullptr && cpak::for_root(key) == nullptr, "NWIIU_FS_CPAK=0 off");
    unsetenv("NWIIU_FS_CPAK");

    // damaged copies are refused (the loose files serve instead)
    {
        std::string idx = slurp(index);
        idx[idx.size() - 1] ^= 1;
        write(root / "bad" / "content.cpak", idx);
        for (size_t i = 0; i < parts; ++i) {
            char s[8];
            std::snprintf(s, sizeof s, ".%03zu", i);
            fs::copy_file(index.string() + s, root / "bad" / ("content.cpak" + std::string(s)));
        }
        require(!cpak::Pack::open(root / "bad" / "content.cpak", &error) && error.find("checksum") != std::string::npos,
                "corrupt index refused");
        write(root / "bad" / "content.cpak", slurp(index));
        require(cpak::Pack::open(root / "bad" / "content.cpak", &error) != nullptr, "copy opens");
        {
            // nxreview: a file entry whose offset + size wraps past 2^64 (valid checksum) is refused, not accepted
            // with a wrapped bound check (reads would then seek to a huge offset)
            std::string w = slurp(index);
            uint32_t nparts = 0;
            std::memcpy(&nparts, w.data() + 20, 4);
            const size_t f0 = cpak::kHeaderBytes + size_t(nparts) * cpak::kPartBytes;
            const uint64_t off = ~uint64_t{0} - 0xF, size = 0x20;  // off + size wraps to 0x10
            std::memcpy(w.data() + f0 + 8, &off, 8);
            std::memcpy(w.data() + f0 + 16, &size, 8);
            const uint64_t sum = cpak::fnv1a64(w.data() + cpak::kHeaderBytes, w.size() - cpak::kHeaderBytes);
            std::memcpy(w.data() + 40, &sum, 8);
            write(root / "bad" / "content.cpak", w);
            require(!cpak::Pack::open(root / "bad" / "content.cpak", &error) &&
                        error.find("outside its part") != std::string::npos,
                    "wrapping file range refused");
            write(root / "bad" / "content.cpak", slurp(index));
        }
        fs::resize_file(root / "bad" / "content.cpak.001", 10);
        require(!cpak::Pack::open(root / "bad" / "content.cpak", &error) && error.find("wrong size") != std::string::npos,
                "truncated part refused");
        fs::remove(root / "bad" / "content.cpak.001");
        require(!cpak::Pack::open(root / "bad" / "content.cpak", &error), "missing part refused");
        write(root / "bad" / "content.cpak", "NXCPAK01");
        require(!cpak::Pack::open(root / "bad" / "content.cpak", &error), "short index refused");
    }
    require(cpak::fold("A/./b//C.BIN/") == "a/b/c.bin", "fold");
    require(pk->version() == 1 && pk->chunk_bytes() == 0 && pk->stored_bytes() == pk->total_bytes() && !pk->worker_thread(),
            "version 1 pack: no codec");
    pk.reset();
    fs::remove_all(root);
    // relsize: version 2
    const std::string dict = texty(3000, 5);  // raw-content dictionary
    test_chunked(1, {});
    test_chunked(0, {});
    test_chunked(3, {});
    test_chunked(2, dict);
    test_chunked(0, dict);
    test_chunked_words();
    test_drain_stale_job();
    test_evict_while_waiting();
    test_evict_after_wait();
    std::puts("content_pack_test OK");
    return 0;
}
