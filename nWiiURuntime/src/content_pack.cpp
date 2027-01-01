// nxcpak: read-only content pack (see runtime/content_pack.h).
#include "runtime/content_pack.h"
#include "runtime/thread_role.h"

#define ZSTD_STATIC_LINKING_ONLY  // ZSTD_createDDict_byReference
#include <zstd.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <thread>

namespace nwii::runtime::cpak {
namespace fs = std::filesystem;
namespace {

uint16_t rd16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
uint64_t rd64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }

bool read_full(int fd, uint64_t off, void* dst, size_t len) {
    if (::lseek(fd, static_cast<off_t>(off), SEEK_SET) == static_cast<off_t>(-1)) return false;
    auto* out = static_cast<uint8_t*>(dst);
    while (len > 0) {
        const ssize_t n = ::read(fd, out, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        out += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

std::string parent_of(const std::string& folded) {
    const auto cut = folded.rfind('/');
    return cut == std::string::npos ? std::string{} : folded.substr(0, cut);
}
std::string leaf_of(const std::string& path) {
    const auto cut = path.rfind('/');
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

class PackBuf final : public std::streambuf {
public:
    PackBuf(const Pack& pack, uint32_t file) : pack_(pack), file_(file), size_(pack.files()[file].size) {}

protected:
    int_type underflow() override {
        if (gptr() < egptr()) return traits_type::to_int_type(*gptr());
        pos_ = window_end();
        if (pos_ >= size_) return traits_type::eof();
        buf_.resize(kWindow);
        const size_t n = pack_.read(file_, pos_, buf_.data(), std::min<uint64_t>(kWindow, size_ - pos_));
        if (n == 0) return traits_type::eof();
        setg(buf_.data(), buf_.data(), buf_.data() + n);
        return traits_type::to_int_type(*gptr());
    }
    std::streamsize xsgetn(char* s, std::streamsize count) override {
        std::streamsize done = 0;
        while (done < count) {
            if (gptr() < egptr()) {
                const auto take = std::min<std::streamsize>(egptr() - gptr(), count - done);
                std::memcpy(s + done, gptr(), static_cast<size_t>(take));
                gbump(static_cast<int>(take));
                done += take;
                continue;
            }
            const uint64_t at = window_end();
            if (at >= size_) break;
            const auto left = static_cast<uint64_t>(count - done);
            if (left >= kWindow) {
                // large read: straight into the caller's buffer, window emptied at the new position
                const size_t n = pack_.read(file_, at, s + done, static_cast<size_t>(std::min<uint64_t>(left, size_ - at)));
                pos_ = at + n;
                setg(buf_.data(), buf_.data(), buf_.data());
                done += static_cast<std::streamsize>(n);
                if (n == 0) break;
                continue;
            }
            if (traits_type::eq_int_type(underflow(), traits_type::eof())) break;
        }
        return done;
    }
    std::streamsize showmanyc() override {
        const uint64_t at = window_end();
        return at >= size_ ? -1 : static_cast<std::streamsize>(size_ - at);
    }
    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
        if (!(which & std::ios_base::in)) return pos_type(off_type(-1));
        const int64_t cur = static_cast<int64_t>(window_end()) - static_cast<int64_t>(egptr() - gptr());
        int64_t base = dir == std::ios_base::beg ? 0 : dir == std::ios_base::cur ? cur : static_cast<int64_t>(size_);
        const int64_t target = base + static_cast<int64_t>(off);
        if (target < 0) return pos_type(off_type(-1));
        return seekpos(pos_type(off_type(target)), which);
    }
    pos_type seekpos(pos_type sp, std::ios_base::openmode which) override {
        if (!(which & std::ios_base::in) || off_type(sp) < 0) return pos_type(off_type(-1));
        const uint64_t target = static_cast<uint64_t>(off_type(sp));
        // inside the current window: move the get pointer only (no read)
        if (eback() != nullptr && target >= pos_ && target < window_end()) {
            setg(eback(), eback() + (target - pos_), egptr());
        } else {
            pos_ = target;
            setg(buf_.data(), buf_.data(), buf_.data());
        }
        return sp;
    }

private:
    static constexpr size_t kWindow = 64 * 1024;
    uint64_t window_end() const { return pos_ + static_cast<uint64_t>(egptr() - eback()); }
    const Pack& pack_;
    uint32_t file_;
    uint64_t size_;
    uint64_t pos_ = 0;  // file offset of eback()
    std::vector<char> buf_;
};

}  // namespace

uint64_t fnv1a64(const void* data, size_t len, uint64_t h) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

std::string fold(std::string_view relative) {
    std::string out;
    out.reserve(relative.size());
    size_t i = 0;
    while (i <= relative.size()) {
        const size_t cut = std::min(relative.find('/', i), relative.size());
        const auto part = relative.substr(i, cut - i);
        if (!part.empty() && part != ".") {
            if (!out.empty()) out += '/';
            for (const char c : part) out += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        }
        i = cut + 1;
    }
    return out;
}


// ---- relsize: version-2 chunk decode (worker thread, chunk cache, read-ahead)
namespace {
std::atomic<WorkerHook> g_worker_hook{nullptr};
}  // namespace
void set_worker_hook(WorkerHook hook) { g_worker_hook.store(hook, std::memory_order_relaxed); }

struct Pack::Codec {
    struct Batch {  // compressed chunks of one large read: stored bytes read by the caller, decoded into its buffer
        struct Item { size_t src, len; uint8_t* dst; size_t raw; };
        std::vector<uint8_t> stored;
        std::vector<Item> items;
        uint32_t first_chunk = 0;
        bool done = false, ok = true;
    };
    struct Slot {
        enum State : uint8_t { pending, ready, failed } state = pending;
        bool started = false, ahead = false;
        uint32_t waiters = 0;  // fetch() callers asleep on this slot: make_room() never evicts it under them
        std::shared_ptr<std::vector<uint8_t>> data;
        uint64_t tick = 0;
    };
    struct Job { uint64_t key = 0; std::shared_ptr<Batch> batch; };
    struct Seq { uint32_t file = kNoFile; uint64_t next = 0; };

    const Pack& pk;
    bool threaded = true;
    size_t ahead = 0, slots_cap = 4;
    int steal_ms = -1;
    ZSTD_DDict* ddict = nullptr;
    ZSTD_DCtx* inline_dctx = nullptr;
    std::mutex inline_mu;
    std::mutex mu;
    std::condition_variable cv;
    std::unordered_map<uint64_t, Slot> slots;
    std::deque<Job> urgent, later;
    std::array<Seq, 8> seq{};
    size_t seq_at = 0;
    uint64_t tick = 0;
    size_t busy = 0;
    bool stop = false, started = false;
    size_t nthreads = 2;
    std::vector<std::thread> threads;
    std::atomic<uint64_t> chunks{0}, chunk_raw{0}, decode_us{0}, stored_read{0}, cache_hits{0}, ahead_hits{0},
        ahead_chunks{0}, worker_decodes{0}, caller_decodes{0}, errors{0};
    std::atomic<int> logged{0};

    static uint64_t key_of(uint32_t file, uint32_t chunk) { return (uint64_t(file) << 32) | chunk; }
    static size_t env_kb(const char* name, size_t def) {
        const char* v = std::getenv(name);
        if (!v || !v[0]) return def;
        char* end = nullptr;
        const unsigned long long n = std::strtoull(v, &end, 10);
        return end && *end == 0 ? size_t(std::min<unsigned long long>(n, 1u << 20)) : def;
    }

    explicit Codec(const Pack& pack) : pk(pack) {
        // NWIIU_FS_CPAK_THREAD: decode threads, 0 = inline on the caller, default 2, at most 4
        if (const char* t = std::getenv("NWIIU_FS_CPAK_THREAD"); t && t[0] >= '0' && t[0] <= '9')
            nthreads = std::min<size_t>(size_t(t[0] - '0'), 4);
        threaded = nthreads > 0;
        const size_t c = pk.chunk_bytes_;
        ahead = threaded ? (env_kb("NWIIU_FS_CPAK_AHEAD_KB", 512) * 1024 + c - 1) / c : 0;
        ahead = std::min<size_t>(ahead, 64);
        slots_cap = std::max<size_t>({env_kb("NWIIU_FS_CPAK_CACHE_KB", 2048) * 1024 / c, ahead + 2, 3});
        if (const char* s = std::getenv("NWIIU_FS_CPAK_STEAL_MS"); s && s[0]) steal_ms = std::atoi(s);
        if (!pk.dict_.empty()) ddict = ZSTD_createDDict_byReference(pk.dict_.data(), pk.dict_.size());
        inline_dctx = ZSTD_createDCtx();
    }
    ~Codec() {
        {
            std::lock_guard lock(mu);
            stop = true;
        }
        cv.notify_all();
        for (auto& t : threads) t.join();
        ZSTD_freeDCtx(inline_dctx);
        ZSTD_freeDDict(ddict);
    }
    void complain(const char* what, uint32_t file, uint32_t chunk) {
        errors.fetch_add(1, std::memory_order_relaxed);
        if (logged.fetch_add(1, std::memory_order_relaxed) < 8)
            std::fprintf(stderr, "cpak: %s: %s chunk %u (read fails)\n", pk.files_[file].name.c_str(), what, chunk);
    }
    bool decode(ZSTD_DCtx* d, const uint8_t* src, size_t n, uint8_t* dst, size_t raw, bool on_worker) {
        const auto t0 = std::chrono::steady_clock::now();
        const size_t got = ddict ? ZSTD_decompress_usingDDict(d, dst, raw, src, n, ddict) : ZSTD_decompressDCtx(d, dst, raw, src, n);
        decode_us.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                                std::chrono::steady_clock::now() - t0).count()), std::memory_order_relaxed);
        chunks.fetch_add(1, std::memory_order_relaxed);
        chunk_raw.fetch_add(raw, std::memory_order_relaxed);
        (on_worker ? worker_decodes : caller_decodes).fetch_add(1, std::memory_order_relaxed);
        return !ZSTD_isError(got) && got == raw;
    }
    size_t raw_len(const FileEntry& e, uint32_t chunk) const {
        const uint64_t at = uint64_t(chunk) * pk.chunk_bytes_;
        return size_t(std::min<uint64_t>(pk.chunk_bytes_, e.size - at));
    }
    // One chunk, read + decoded into out. d == nullptr: the shared inline context.
    bool load(uint32_t file, uint32_t chunk, ZSTD_DCtx* d, std::vector<uint8_t>& out, std::vector<uint8_t>& tmp) {
        const FileEntry& e = pk.files_[file];
        const uint32_t word = pk.chunk_len_[e.chunk_first + chunk];
        const size_t stored = word & ~kChunkRawBit, raw = raw_len(e, chunk);
        out.resize(raw);
        stored_read.fetch_add(stored, std::memory_order_relaxed);
        if (word & kChunkRawBit) {
            if (pk.read_part(e.part, pk.chunk_off_[e.chunk_first + chunk], out.data(), raw)) return true;
            complain("cannot read", file, chunk);
            return false;
        }
        tmp.resize(stored);
        if (!pk.read_part(e.part, pk.chunk_off_[e.chunk_first + chunk], tmp.data(), stored)) {
            complain("cannot read", file, chunk);
            return false;
        }
        bool ok;
        if (d) {
            ok = decode(d, tmp.data(), stored, out.data(), raw, true);
        } else {
            std::lock_guard lock(inline_mu);
            ok = decode(inline_dctx, tmp.data(), stored, out.data(), raw, false);
        }
        if (!ok) complain("damaged", file, chunk);
        return ok;
    }
    void ensure_thread() {  // mu held
        if (!threaded || started) return;
        started = true;
        for (size_t i = 0; i < nthreads; ++i) threads.emplace_back([this] { run(); });
    }
    void run() {
        threadrole::apply(threadrole::Role::worker);  // Switch: never the guest's core
        ZSTD_DCtx* d = ZSTD_createDCtx();
        std::vector<uint8_t> tmp;
        std::unique_lock lock(mu);
        bool hooked = false;
        for (;;) {
            cv.wait(lock, [&] { return stop || !urgent.empty() || !later.empty(); });
            if (stop) break;
            if (!hooked) {
                if (const WorkerHook hook = g_worker_hook.load(std::memory_order_relaxed)) {  // tests only
                    const WorkerJob kind = head_kind();
                    lock.unlock();
                    hook(kind);
                    lock.lock();
                    hooked = !urgent.empty() || !later.empty();  // another worker may have taken it meanwhile
                    continue;  // re-check stop and the queues: they may have changed while unlocked
                }
            }
            hooked = false;
            auto& q = !urgent.empty() ? urgent : later;
            Job job = std::move(q.front());
            q.pop_front();
            if (job.batch) {
                ++busy;
                lock.unlock();
                bool ok = true;
                for (const auto& it : job.batch->items)
                    ok = decode(d, job.batch->stored.data() + it.src, it.len, it.dst, it.raw, true) && ok;
                lock.lock();
                --busy;
                job.batch->ok = ok;
                job.batch->done = true;
                cv.notify_all();
                continue;
            }
            if (stale(job.key)) {
                // cpak-drain: a read-ahead chunk a reader moved to the urgent queue sits in both queues; the second
                // copy is dropped here. That pop may be the one that empties the queues: wake drain(), which saw
                // this job still queued on its last check and waits for a notify that no finish() will send.
                notify_if_idle();
                continue;
            }
            const auto it = slots.find(job.key);
            it->second.started = true;
            ++busy;
            lock.unlock();
            auto data = std::make_shared<std::vector<uint8_t>>();
            const bool ok = load(uint32_t(job.key >> 32), uint32_t(job.key), d, *data, tmp);
            lock.lock();
            --busy;
            finish(job.key, ok, std::move(data));
        }
        lock.unlock();
        ZSTD_freeDCtx(d);
    }
    void notify_if_idle() {  // mu held: drain()'s predicate turned true
        if (urgent.empty() && later.empty() && busy == 0) cv.notify_all();
    }
    bool stale(uint64_t key) const {  // mu held: a chunk job the worker drops (decoded, started elsewhere, evicted)
        const auto it = slots.find(key);
        return it == slots.end() || it->second.state != Slot::pending || it->second.started;
    }
    WorkerJob head_kind() const {  // mu held, a queue not empty: what run() takes next
        const Job& j = !urgent.empty() ? urgent.front() : later.front();
        if (j.batch) return WorkerJob::batch;
        if (stale(j.key)) return WorkerJob::stale;
        return !urgent.empty() ? WorkerJob::chunk : WorkerJob::ahead;
    }
    void finish(uint64_t key, bool ok, std::shared_ptr<std::vector<uint8_t>> data) {  // mu held
        const auto it = slots.find(key);
        if (it != slots.end()) {
            it->second.state = ok ? Slot::ready : Slot::failed;
            it->second.data = ok ? std::move(data) : nullptr;
            it->second.tick = ++tick;
        }
        cv.notify_all();
    }
    bool make_room() {  // mu held: true when a slot may be added
        while (slots.size() >= slots_cap) {
            auto victim = slots.end();
            for (auto it = slots.begin(); it != slots.end(); ++it)
                if (it->second.state != Slot::pending && it->second.waiters == 0 && (victim == slots.end() || it->second.tick < victim->second.tick))
                    victim = it;
            if (victim == slots.end()) return false;
            slots.erase(victim);
        }
        return true;
    }
    bool cached(uint32_t file, uint32_t chunk) {
        std::lock_guard lock(mu);
        const auto it = slots.find(key_of(file, chunk));
        return it != slots.end() && it->second.state != Slot::failed;
    }
    // The decoded chunk (from the cache, the worker, or decoded here when there is no worker); nullptr on damage.
    std::shared_ptr<std::vector<uint8_t>> fetch(uint32_t file, uint32_t chunk) {
        const uint64_t key = key_of(file, chunk);
        std::unique_lock lock(mu);
        auto it = slots.find(key);
        if (it != slots.end() && it->second.state == Slot::ready) {
            cache_hits.fetch_add(1, std::memory_order_relaxed);
            if (it->second.ahead) {
                it->second.ahead = false;
                ahead_hits.fetch_add(1, std::memory_order_relaxed);
            }
            it->second.tick = ++tick;
            return it->second.data;
        }
        if (it == slots.end() || it->second.state == Slot::failed) {
            if (it != slots.end()) {  // failed: retry in place (keeps the waiter count of callers still asleep on it)
                const uint32_t waiters = it->second.waiters;
                it->second = Slot{};
                it->second.waiters = waiters;
            } else {
                make_room();  // every slot pending: grow past the cap for this one
                it = slots.emplace(key, Slot{}).first;
            }
            if (threaded) {
                ensure_thread();
                urgent.push_back(Job{key, nullptr});
                cv.notify_all();
            }
        } else if (it->second.ahead) {
            it->second.ahead = false;  // read-ahead still in flight: counts as an ahead hit, moved to the front
            ahead_hits.fetch_add(1, std::memory_order_relaxed);
            if (!it->second.started) urgent.push_back(Job{key, nullptr});
            cv.notify_all();
        }
        bool mine = !threaded && !it->second.started;
        // cpak-drain review: hold the slot while asleep. Without this a finished chunk could be evicted by another
        // reader (cache full of pending slots) before this waiter took the lock back: nullptr = a failed read of a
        // chunk that decoded fine. The slot cannot be erased while pending (make_room skips pending, fetch erases
        // only failed slots), so the count is dropped on the same slot after the wait.
        ++it->second.waiters;
        if (threaded) {
            const auto pending = [&] {
                const auto s = slots.find(key);
                return s != slots.end() && s->second.state == Slot::pending;
            };
            if (steal_ms >= 0) {
                cv.wait_for(lock, std::chrono::milliseconds(steal_ms), [&] { return !pending(); });
                const auto s = slots.find(key);
                if (s != slots.end() && s->second.state == Slot::pending && !s->second.started) mine = true;
            }
            if (!mine) cv.wait(lock, [&] { return !pending(); });
        } else if (!mine) {
            cv.wait(lock, [&] {
                const auto s = slots.find(key);
                return s == slots.end() || s->second.state != Slot::pending;
            });
        }
        it = slots.find(key);
        if (it != slots.end()) --it->second.waiters;
        if (mine) {
            slots.find(key)->second.started = true;
            lock.unlock();
            auto data = std::make_shared<std::vector<uint8_t>>();
            std::vector<uint8_t> tmp;
            const bool ok = load(file, chunk, nullptr, *data, tmp);
            lock.lock();
            finish(key, ok, data);
            return ok ? data : nullptr;
        }
        it = slots.find(key);
        if (it == slots.end() || it->second.state != Slot::ready) return nullptr;
        it->second.tick = ++tick;
        return it->second.data;
    }
    // Sequential reader bookkeeping; true when this read continues the previous one of the file (or starts it).
    bool note_read(uint32_t file, uint64_t offset, uint64_t end) {
        std::lock_guard lock(mu);
        for (auto& s : seq) {
            if (s.file != file) continue;
            const bool cont = s.next == offset;
            s.next = end;
            return cont || offset == 0;
        }
        seq[seq_at] = Seq{file, end};
        seq_at = (seq_at + 1) % seq.size();
        return offset == 0;
    }
    void read_ahead(uint32_t file, uint32_t first, uint32_t count) {
        std::lock_guard lock(mu);
        bool any = false;
        for (uint32_t c = first; c < first + count; ++c) {
            const uint64_t key = key_of(file, c);
            if (slots.count(key) || !make_room()) continue;
            Slot s;
            s.ahead = true;
            slots.emplace(key, std::move(s));
            later.push_back(Job{key, nullptr});
            ahead_chunks.fetch_add(1, std::memory_order_relaxed);
            any = true;
        }
        if (any) {
            ensure_thread();
            cv.notify_all();
        }
    }
    void submit(const std::shared_ptr<Batch>& b) {
        std::lock_guard lock(mu);
        ensure_thread();
        urgent.push_back(Job{0, b});
        cv.notify_all();
    }
    bool wait(const std::shared_ptr<Batch>& b) {
        std::unique_lock lock(mu);
        cv.wait(lock, [&] { return b->done; });
        return b->ok;
    }
    void drain() {
        std::unique_lock lock(mu);
        cv.wait(lock, [&] { return urgent.empty() && later.empty() && busy == 0; });
    }
};

Pack::Pack() = default;

std::unique_ptr<Pack> Pack::open(const fs::path& index, std::string* error) {
    const auto fail = [&](const std::string& why) -> std::unique_ptr<Pack> {
        if (error) *error = why;
        return nullptr;
    };
    const int ifd = ::open(index.string().c_str(), O_RDONLY);
    if (ifd < 0) return fail("cannot open " + index.string());
    struct stat st {};
    std::vector<uint8_t> bytes;
    if (::fstat(ifd, &st) == 0 && st.st_size >= static_cast<off_t>(kHeaderBytes) && st.st_size < (512ll << 20)) {
        bytes.resize(static_cast<size_t>(st.st_size));
        if (!read_full(ifd, 0, bytes.data(), bytes.size())) bytes.clear();
    }
    ::close(ifd);
    if (bytes.size() < kHeaderBytes || std::memcmp(bytes.data(), kMagic, 8) != 0) return fail("not a content pack index");
    const uint8_t* h = bytes.data();
    const uint32_t version = rd32(h + 8), nfiles = rd32(h + 12), ndirs = rd32(h + 16), nparts = rd32(h + 20);
    const uint32_t strtab = rd32(h + 28);
    const uint64_t total = rd64(h + 32), sum = rd64(h + 40);
    if (version != kVersion && version != kVersionChunked) return fail("index version " + std::to_string(version));
    const bool v2 = version == kVersionChunked;
    const uint32_t chunk_bytes = v2 ? rd32(h + 48) : 0, nchunks = v2 ? rd32(h + 52) : 0, dict_bytes = v2 ? rd32(h + 56) : 0;
    const size_t file_bytes = v2 ? kFileBytesV2 : kFileBytes;
    if (v2 && (chunk_bytes < kMinChunk || chunk_bytes > kMaxChunk || (chunk_bytes & (chunk_bytes - 1)) != 0))
        return fail("bad chunk size " + std::to_string(chunk_bytes));
    const uint64_t need = kHeaderBytes + uint64_t(nparts) * kPartBytes + uint64_t(nfiles) * file_bytes +
                          uint64_t(ndirs) * kDirBytes + strtab + uint64_t(nchunks) * 4 + dict_bytes;
    if (need != bytes.size()) return fail("index size mismatch (truncated copy?)");
    if (fnv1a64(h + kHeaderBytes, bytes.size() - kHeaderBytes) != sum) return fail("index checksum mismatch");
    if (nparts == 0 || nparts > 1000) return fail("bad part count");
    std::unique_ptr<Pack> pk(new Pack);
    pk->index_ = index;
    pk->total_ = total;
    pk->version_ = version;
    pk->chunk_bytes_ = chunk_bytes;
    const uint8_t* p = h + kHeaderBytes;
    const uint8_t* files_at = p + size_t(nparts) * kPartBytes;
    const uint8_t* dirs_at = files_at + size_t(nfiles) * file_bytes;
    const char* str = reinterpret_cast<const char*>(dirs_at + size_t(ndirs) * kDirBytes);
    if (v2) {
        const uint8_t* chunks_at = reinterpret_cast<const uint8_t*>(str) + strtab;
        pk->chunk_len_.resize(nchunks);
        if (nchunks) std::memcpy(pk->chunk_len_.data(), chunks_at, size_t(nchunks) * 4);
        pk->chunk_off_.resize(nchunks);
        pk->dict_.assign(chunks_at + size_t(nchunks) * 4, chunks_at + size_t(nchunks) * 4 + dict_bytes);
    }
    // parts: open once, size must match (an interrupted copy is refused, the loose files serve instead)
    for (uint32_t i = 0; i < nparts; ++i) {
        Part part;
        part.size = rd64(p + size_t(i) * kPartBytes);
        char suffix[8];
        std::snprintf(suffix, sizeof suffix, ".%03u", i);
        const std::string name = index.string() + suffix;
        part.fd = ::open(name.c_str(), O_RDONLY);
        if (part.fd < 0) return fail("cannot open part " + name);
        pk->parts_.push_back(part);  // closed by ~Pack from here on
        struct stat ps {};
        if (::fstat(part.fd, &ps) != 0 || static_cast<uint64_t>(ps.st_size) != part.size)
            return fail("part " + name + " has the wrong size (interrupted copy?)");
    }
    const auto name_at = [&](uint32_t off, uint16_t len, std::string& out) {
        if (uint64_t(off) + len > strtab) return false;
        out.assign(str + off, len);
        return true;
    };
    pk->nodes_.reserve(size_t(nfiles) + ndirs + 1);
    pk->nodes_.emplace(std::string{}, Node{true, 0, kNoFile});
    pk->dir_children_[std::string{}];
    std::map<std::string, std::string> true_dirs;  // folded -> true case
    for (uint32_t i = 0; i < ndirs; ++i) {
        const uint8_t* d = dirs_at + size_t(i) * kDirBytes;
        std::string name;
        if (!name_at(rd32(d), rd16(d + 4), name) || name.empty()) return fail("bad dir entry");
        true_dirs.emplace(fold(name), name);
    }
    pk->files_.resize(nfiles);
    for (uint32_t i = 0; i < nfiles; ++i) {
        const uint8_t* f = files_at + size_t(i) * file_bytes;
        FileEntry& e = pk->files_[i];
        if (!name_at(rd32(f), rd16(f + 4), e.name) || e.name.empty()) return fail("bad file entry");
        e.part = rd16(f + 6);
        e.offset = rd64(f + 8);
        e.size = rd64(f + 16);
        std::memcpy(e.sha256.data(), f + 24, 32);
        // nxreview: no wrap-around (offset + size past 2^64 passed the old sum check)
        e.stored_size = e.size;
        if (v2) {
            e.stored_size = rd64(f + 56);
            e.chunk_first = rd32(f + 64);
            const uint32_t method = rd32(f + 68);
            if (method > kChunked || (method == kRaw && e.stored_size != e.size)) return fail("bad method: " + e.name);
            e.chunked = method == kChunked;
        }
        if (e.part >= nparts || e.offset > pk->parts_[e.part].size ||
            e.stored_size > pk->parts_[e.part].size - e.offset)
            return fail("file outside its part: " + e.name);
        if (e.chunked) {
            // every chunk inside the file's stored range, lengths plausible, their sum = stored_size
            const uint64_t count = (e.size + chunk_bytes - 1) / chunk_bytes;
            if (e.chunk_first > nchunks || count > nchunks - e.chunk_first) return fail("chunk table range: " + e.name);
            uint64_t at = e.offset;
            for (uint64_t c = 0; c < count; ++c) {
                const uint32_t word = pk->chunk_len_[e.chunk_first + c];
                const uint64_t stored = word & ~kChunkRawBit;
                const uint64_t raw = std::min<uint64_t>(chunk_bytes, e.size - c * chunk_bytes);
                if (stored == 0 || ((word & kChunkRawBit) ? stored != raw : stored > ZSTD_compressBound(raw)))
                    return fail("bad chunk length: " + e.name);
                pk->chunk_off_[e.chunk_first + c] = at;
                at += stored;
            }
            if (at - e.offset != e.stored_size) return fail("chunk lengths do not add up: " + e.name);
        }
        pk->stored_total_ += e.stored_size;
        // parent directories are implied even if the dir table missed one
        for (std::string dir = parent_of(e.name); !dir.empty(); dir = parent_of(dir)) true_dirs.emplace(fold(dir), dir);
    }
    for (const auto& [folded, real] : true_dirs) {
        pk->nodes_.emplace(folded, Node{true, 0, kNoFile});
        pk->dir_children_[folded];
    }
    for (const auto& [folded, real] : true_dirs)
        pk->dir_children_[parent_of(folded)].push_back(Child{leaf_of(real), true, 0});
    for (uint32_t i = 0; i < nfiles; ++i) {
        const FileEntry& e = pk->files_[i];
        std::string folded = fold(e.name);
        if (!pk->nodes_.emplace(folded, Node{false, e.size, i}).second) return fail("duplicate path " + e.name);
        pk->dir_children_[parent_of(folded)].push_back(Child{leaf_of(e.name), false, e.size});
    }
    for (auto& [dir, kids] : pk->dir_children_)
        std::sort(kids.begin(), kids.end(), [](const Child& a, const Child& b) { return a.name < b.name; });
    if (v2) pk->codec_ = std::make_unique<Codec>(*pk);
    return pk;
}

Pack::~Pack() {
    codec_.reset();  // stops the worker before the handles close
    for (auto& part : parts_)
        if (part.fd >= 0) ::close(part.fd);
}

std::optional<Node> Pack::find(std::string_view relative, std::string* canonical) const {
    const std::string key = fold(relative);
    {
        std::lock_guard lock(mu_);
        ++stats_.lookups;
    }
    const auto it = nodes_.find(key);
    if (it == nodes_.end()) return std::nullopt;
    if (canonical) {
        if (!it->second.is_dir) {
            *canonical = files_[it->second.file].name;
        } else {
            // rebuild the true-case dir path from the children tables
            std::string out, walk;
            size_t i = 0;
            while (i < key.size()) {
                const size_t cut = std::min(key.find('/', i), key.size());
                const std::string comp = key.substr(i, cut - i);
                const auto& kids = dir_children_.at(walk);
                std::string real = comp;
                for (const auto& c : kids)
                    if (c.is_dir && fold(c.name) == comp) { real = c.name; break; }
                if (!out.empty()) out += '/';
                out += real;
                walk = walk.empty() ? comp : walk + "/" + comp;
                i = cut + 1;
            }
            *canonical = out;
        }
    }
    return it->second;
}

Miss Pack::miss_reason(std::string_view relative) const {
    const std::string key = fold(relative);
    for (size_t cut = key.find('/'); cut != std::string::npos; cut = key.find('/', cut + 1)) {
        const auto it = nodes_.find(key.substr(0, cut));
        if (it == nodes_.end()) return Miss::NotFound;
        if (!it->second.is_dir) return Miss::NotDir;
    }
    return Miss::NotFound;
}

const std::vector<Child>* Pack::list(std::string_view relative) const {
    const auto it = dir_children_.find(fold(relative));
    return it == dir_children_.end() ? nullptr : &it->second;
}

bool Pack::read_part(uint16_t part, uint64_t off, void* dst, size_t len) const {
    std::lock_guard lock(mu_);
    return read_full(parts_[part].fd, off, dst, len);
}

size_t Pack::read_raw(const FileEntry& e, uint64_t offset, void* dst, size_t len) const {
    std::lock_guard lock(mu_);
    ++stats_.reads;
    if (!read_full(parts_[e.part].fd, e.offset + offset, dst, len)) {
        ++stats_.errors;
        return 0;
    }
    stats_.bytes += len;
    return len;
}

size_t Pack::read(uint32_t file, uint64_t offset, void* dst, size_t len) const {
    if (file >= files_.size()) return 0;
    const FileEntry& e = files_[file];
    if (offset >= e.size || len == 0) return 0;
    len = static_cast<size_t>(std::min<uint64_t>(len, e.size - offset));
    return e.chunked ? read_chunked(file, offset, dst, len) : read_raw(e, offset, dst, len);
}

// relsize: version-2 read. Partly covered chunks (and chunks the cache already holds) come from the chunk cache;
// runs of fully covered chunks are read by this thread and decoded by the worker straight into dst, at most two
// batches (~1 MiB stored each) in flight, so the SD read of the next batch overlaps the decode of the previous one.
size_t Pack::read_chunked(uint32_t file, uint64_t offset, void* dst, size_t len) const {
    Codec& cx = *codec_;
    const FileEntry& e = files_[file];
    const uint64_t C = chunk_bytes_, end = offset + len;
    const uint32_t first = uint32_t(offset / C), last = uint32_t((end - 1) / C);
    const bool sequential = cx.note_read(file, offset, end);
    auto* out = static_cast<uint8_t*>(dst);
    bool ok = true;
    std::deque<std::shared_ptr<Codec::Batch>> flying;
    const auto settle = [&](size_t keep) {
        while (flying.size() > keep) {
            if (!cx.wait(flying.front())) {
                cx.complain("damaged", file, flying.front()->first_chunk);
                ok = false;
            }
            flying.pop_front();
        }
    };
    constexpr size_t kBatchStored = 1u << 20;
    uint32_t c = first;
    while (c <= last && ok) {
        const uint64_t c_at = uint64_t(c) * C;
        const size_t raw = cx.raw_len(e, c);
        const uint64_t a = std::max(offset, c_at), b = std::min(end, c_at + raw);
        const bool whole = a == c_at && b == c_at + raw;
        if (!whole || cx.cached(file, c)) {
            const auto data = cx.fetch(file, c);
            if (!data || data->size() != raw) { ok = false; break; }
            std::memcpy(out + (a - offset), data->data() + (a - c_at), size_t(b - a));
            ++c;
            continue;
        }
        // a run of whole chunks of one kind (raw: one read straight into dst; compressed: one batch)
        const bool raw_kind = (chunk_len_[e.chunk_first + c] & kChunkRawBit) != 0;
        uint32_t n = 0;
        size_t stored = 0, raw_total = 0;
        while (c + n <= last) {
            const uint32_t word = chunk_len_[e.chunk_first + c + n];
            const size_t r = cx.raw_len(e, c + n);
            if (((word & kChunkRawBit) != 0) != raw_kind || uint64_t(c + n) * C + r > end) break;
            if (n > 0 && (cx.cached(file, c + n) || (!raw_kind && stored + (word & ~kChunkRawBit) > kBatchStored))) break;
            stored += word & ~kChunkRawBit;
            raw_total += r;
            ++n;
        }
        uint8_t* run_dst = out + (c_at - offset);
        cx.stored_read.fetch_add(stored, std::memory_order_relaxed);
        if (raw_kind) {
            if (!read_part(e.part, chunk_off_[e.chunk_first + c], run_dst, stored)) {
                cx.complain("cannot read", file, c);
                ok = false;
            }
        } else {
            auto batch = std::make_shared<Codec::Batch>();
            batch->first_chunk = c;
            batch->stored.resize(stored);
            if (!read_part(e.part, chunk_off_[e.chunk_first + c], batch->stored.data(), stored)) {
                cx.complain("cannot read", file, c);
                ok = false;
            } else {
                size_t src = 0, at = 0;
                for (uint32_t i = 0; i < n; ++i) {
                    const size_t s = chunk_len_[e.chunk_first + c + i] & ~kChunkRawBit, r = cx.raw_len(e, c + i);
                    batch->items.push_back({src, s, run_dst + at, r});
                    src += s;
                    at += r;
                }
                if (cx.threaded) {
                    cx.submit(batch);
                    flying.push_back(std::move(batch));
                    settle(1);
                } else {
                    std::lock_guard lock(cx.inline_mu);
                    bool good = true;
                    for (const auto& it : batch->items)
                        good = cx.decode(cx.inline_dctx, batch->stored.data() + it.src, it.len, it.dst, it.raw, false) && good;
                    if (!good) {
                        cx.complain("damaged", file, c);
                        ok = false;
                    }
                }
            }
        }
        c += n;
    }
    settle(0);
    if (ok && sequential && cx.ahead > 0) {
        const uint64_t total = (e.size + C - 1) / C;
        if (uint64_t(last) + 1 < total) cx.read_ahead(file, last + 1, uint32_t(std::min<uint64_t>(cx.ahead, total - last - 1)));
    }
    std::lock_guard lock(mu_);
    ++stats_.reads;
    if (!ok) {
        ++stats_.errors;
        return 0;
    }
    stats_.bytes += len;
    return len;
}

// relsize HW probe (NWIIU_FS_CPAK_BENCH): what the card and the CPU give on this pack. For chunked files spread over
// the pack, up to budget raw bytes: (1) Pack::read of the range = the real path (SD reads on the caller, decode on the
// workers), (2) the same stored bytes read only, (3) the same chunks decoded only, on the calling thread.
Pack::Bench Pack::bench(uint64_t budget) const {
    Bench b;
    if (!codec_) return b;
    std::vector<uint32_t> picks;
    for (uint32_t i = 0; i < files_.size(); ++i)
        if (files_[i].chunked) picks.push_back(i);
    if (picks.empty()) return b;
    const uint64_t per_file = std::max<uint64_t>(uint64_t(chunk_bytes_) * 4, 4u << 20);
    const size_t want = size_t(std::max<uint64_t>(1, budget / per_file));
    const size_t stride = std::max<size_t>(1, picks.size() / want);
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto secs = [](auto a, auto z) { return std::chrono::duration<double>(z - a).count(); };
    std::vector<uint8_t> raw, stored, scratch(chunk_bytes_);
    ZSTD_DCtx* d = ZSTD_createDCtx();
    b.ok = true;
    for (size_t k = 0; k < picks.size() && b.raw < budget; k += stride) {
        const FileEntry& e = files_[picks[k]];
        const uint64_t total = (e.size + chunk_bytes_ - 1) / chunk_bytes_;
        const uint32_t n = uint32_t(std::min<uint64_t>(total, per_file / chunk_bytes_));
        const uint64_t len = std::min<uint64_t>(e.size, uint64_t(n) * chunk_bytes_);
        raw.resize(size_t(len));
        auto t0 = now();
        if (read(picks[k], 0, raw.data(), raw.size()) != len) b.ok = false;
        drain();
        b.e2e_s += secs(t0, now());
        uint64_t span = 0;
        for (uint32_t c = 0; c < n; ++c) span += chunk_len_[e.chunk_first + c] & ~kChunkRawBit;
        stored.resize(size_t(span));
        t0 = now();
        if (!read_part(e.part, chunk_off_[e.chunk_first], stored.data(), stored.size())) b.ok = false;
        b.read_s += secs(t0, now());
        size_t at = 0;
        for (uint32_t c = 0; c < n && b.ok; ++c) {
            const uint32_t word = chunk_len_[e.chunk_first + c];
            const size_t sl = word & ~kChunkRawBit, rl = codec_->raw_len(e, c);
            if (!(word & kChunkRawBit)) {
                t0 = now();
                const size_t got = codec_->ddict ? ZSTD_decompress_usingDDict(d, scratch.data(), rl, stored.data() + at, sl, codec_->ddict)
                                                 : ZSTD_decompressDCtx(d, scratch.data(), rl, stored.data() + at, sl);
                b.decode_s += secs(t0, now());
                if (ZSTD_isError(got) || got != rl || std::memcmp(scratch.data(), raw.data() + size_t(c) * chunk_bytes_, rl) != 0) b.ok = false;
                b.decoded_raw += rl;
                b.decoded_stored += sl;
                ++b.chunks;
            }
            at += sl;
        }
        b.raw += len;
        b.stored += span;
        ++b.files;
    }
    ZSTD_freeDCtx(d);
    return b;
}

std::string Pack::Bench::line() const {
    const auto rate = [](uint64_t bytes, double s) { return s > 0 ? double(bytes) / 1e6 / s : 0.0; };
    char text[512];
    std::snprintf(text, sizeof text,
                  "cpakbench: ok=%d files=%u chunks=%u raw_mb=%.1f stored_mb=%.1f ratio=%.3f | pack_read_mb_s=%.1f (raw out, card + "
                  "worker decode) | card_read_mb_s=%.1f (stored bytes) | decode_mb_s=%.1f out / %.1f in (1 thread, this thread) | "
                  "raw_equiv_mb_s=%.1f (a version-1 pack at this card speed)",
                  ok ? 1 : 0, files, chunks, double(raw) / 1e6, double(stored) / 1e6, stored ? double(raw) / double(stored) : 0.0,
                  rate(raw, e2e_s), rate(stored, read_s), rate(decoded_raw, decode_s), rate(decoded_stored, decode_s),
                  rate(stored, read_s));
    return text;
}

bool Pack::worker_thread() const { return codec_ && codec_->threaded; }
void Pack::drain() const {
    if (codec_) codec_->drain();
}

std::unique_ptr<std::streambuf> Pack::open_stream(uint32_t file) const {
    if (file >= files_.size()) return nullptr;
    return std::make_unique<PackBuf>(*this, file);
}

Pack::Stats Pack::stats() const {
    std::lock_guard lock(mu_);
    Stats st = stats_;
    if (codec_) {
        const Codec& c = *codec_;
        st.chunks = c.chunks.load();
        st.chunk_raw_bytes = c.chunk_raw.load();
        st.decode_us = c.decode_us.load();
        st.stored_read = c.stored_read.load();
        st.cache_hits = c.cache_hits.load();
        st.ahead_hits = c.ahead_hits.load();
        st.ahead_chunks = c.ahead_chunks.load();
        st.worker_decodes = c.worker_decodes.load();
        st.caller_decodes = c.caller_decodes.load();
    }
    return st;
}

// ---- registry
namespace {
std::mutex g_mu;
std::unordered_map<std::string, std::shared_ptr<Pack>>& registry() {
    static auto* m = new std::unordered_map<std::string, std::shared_ptr<Pack>>;  // never destroyed (shutdown order)
    return *m;
}
}  // namespace

std::shared_ptr<Pack> attach(const std::string& content_root, const fs::path& title_root) {
    std::shared_ptr<Pack> pack;
    fs::path index = title_root / "content.cpak";
    const char* env = std::getenv("NWIIU_FS_CPAK");
    bool wanted = !(env && std::strcmp(env, "0") == 0);
    if (wanted && env && env[0] && std::strcmp(env, "1") != 0) index = env;
    if (wanted) {
        struct stat st {};
        if (::stat(index.string().c_str(), &st) == 0) {
            std::string error;
            pack = Pack::open(index, &error);
            if (pack) {
                std::fprintf(stderr, "cpak: %s: %zu files, %zu dirs, %zu parts, %llu bytes (content served from the pack)\n",
                             index.string().c_str(), pack->files().size(), pack->dir_count(), pack->part_count(),
                             static_cast<unsigned long long>(pack->total_bytes()));
                if (pack->version() == kVersionChunked)
                    std::fprintf(stderr, "cpak: chunked zstd: chunk %u KiB, stored %llu bytes (%.3fx), dict %zu B, decode %s\n",
                                 pack->chunk_bytes() / 1024, static_cast<unsigned long long>(pack->stored_bytes()),
                                 pack->stored_bytes() ? double(pack->total_bytes()) / double(pack->stored_bytes()) : 1.0,
                                 pack->dict_bytes(), pack->worker_thread() ? "on the worker thread" : "inline");
                // HW probe: NWIIU_FS_CPAK_BENCH=<raw MiB> (1 = 64): one cpakbench: line (also appended to
                // <index>.bench.txt), before the guest runs
                if (const char* bw = std::getenv("NWIIU_FS_CPAK_BENCH"); bw && bw[0] && std::strcmp(bw, "0") != 0) {
                    const uint64_t mb = std::max<uint64_t>(std::strtoull(bw, nullptr, 10), 1);
                    const std::string line = pack->bench((mb == 1 ? 64 : std::min<uint64_t>(mb, 1024)) << 20).line();
                    std::fprintf(stderr, "%s\n", line.c_str());
                    if (FILE* bf = std::fopen((index.string() + ".bench.txt").c_str(), "a")) {
                        std::fprintf(bf, "%s\n", line.c_str());
                        std::fclose(bf);
                    }
                }
            } else {
                std::fprintf(stderr, "cpak: %s refused: %s (loose content/ files are used)\n", index.string().c_str(),
                             error.c_str());
            }
        }
    }
    set_for_root(content_root, pack);
    return pack;
}

Pack* for_root(const std::string& content_root) {
    std::lock_guard lock(g_mu);
    auto& m = registry();
    if (m.empty()) return nullptr;
    const auto it = m.find(content_root);
    return it == m.end() ? nullptr : it->second.get();
}

void set_for_root(const std::string& content_root, std::shared_ptr<Pack> pack) {
    std::lock_guard lock(g_mu);
    if (pack) registry()[content_root] = std::move(pack);
    else registry().erase(content_root);
}

}  // namespace nwii::runtime::cpak
