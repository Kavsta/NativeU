#include "runtime/first_launch.h"
#include "runtime/fs_replace.h"

#include "runtime/compile_progress.h"
#include "runtime/gs_prep.h"
#include "runtime/gx2_gs_emu.h"
#include "runtime/wua_vfs.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <thread>
#include <unistd.h>

namespace nwii::runtime::firstlaunch {
namespace {

uint64_t file_fnv(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return 0;
    std::string bytes((std::istreambuf_iterator<char>(in)), {});
    return shcache::fnv64(bytes.data(), bytes.size());
}

}  // namespace

std::filesystem::path variants_path(const std::filesystem::path& sigs) {
    if (sigs.empty()) return {};
    auto p = sigs;
    p.replace_extension(".nwvr");
    return p;
}

std::string marker(std::string_view stamp, const std::filesystem::path& list,
                   const std::filesystem::path& sigs) {
    // Gate salt: the stage keys of a fixed dummy program carry every
    // output-changing gate (and the stamp), so a gate change rescans.
    static const std::vector<uint8_t> dummy{0x4E, 0x57, 0x49, 0x49};
    const auto ps = shcache::ps_stage_key(dummy, stamp);
    const auto vs = shcache::vs_stage_key(dummy, {}, {}, stamp);
    char buf[512];
    std::snprintf(buf, sizeof buf, "NWSK 1 stamp=%.*s list=%016llx sigs=%016llx vars=%016llx salt=%s%s\n",
                  static_cast<int>(stamp.size()), stamp.data(),
                  static_cast<unsigned long long>(file_fnv(list)),
                  static_cast<unsigned long long>(file_fnv(sigs)),
                  static_cast<unsigned long long>(file_fnv(variants_path(sigs))), ps.hex().c_str(),
                  vs.hex().c_str());
    std::string out = buf;
    // macyoshi-livecomp: a translate-only sidecar resolves its PS stages through the catalog, which only a
    // scanning launch has: a new sidecar rescans. Only when one exists, so markers without it stay valid.
    {  // the sidecar this launch's prewarm reads (NWIIU_PREWARM_TRANSLATE_ONLY: off / another file)
        const auto tr = plist::translate_only_file(std::getenv("NWIIU_PREWARM_TRANSLATE_ONLY"), list, nullptr);
        std::error_code ec;
        if (!tr.empty() && std::filesystem::exists(tr, ec)) {
            std::snprintf(buf, sizeof buf, " tr=%016llx", static_cast<unsigned long long>(file_fnv(tr)));
            out.insert(out.size() - 1, buf);  // before the closing newline
        }
    }
    // macyoshi-gs2 NWIIU_GS_EMU: the scan also prepares the GS emulation's stages and kernels (gs_prep.h), from the
    // list's GS rows: turning the word on, or new rows, rescans once. Word off: the marker is unchanged.
    if (gsemu::enabled()) {
        std::snprintf(buf, sizeof buf, " gs=%016llx",
                      static_cast<unsigned long long>(file_fnv(gsprep::rows_path(list)) ^ 0x6753325052455031ull));
        out.insert(out.size() - 1, buf);
    }
    return out;
}

std::filesystem::path marker_path(const std::filesystem::path& cache_dir) {
    return cache_dir / "scan" / "inproc.nwsk";
}

bool needs_scan(const std::filesystem::path& cache_dir, const std::string& want) {
    std::ifstream in(marker_path(cache_dir), std::ios::binary);
    if (!in) return true;
    std::string have((std::istreambuf_iterator<char>(in)), {});
    return have != want;
}

Outcome run(const Request& req) {
    Outcome o;
    const std::string want = marker(req.stamp, req.list, req.sigs);
    if (!req.force && !needs_scan(req.cache_dir, want)) {
        o.skipped = true;
        o.why = "marker";
        return o;
    }
    if (req.title_root.empty()) {
        o.why = "no title root";
        return o;
    }
    std::shared_ptr<wua::Archive> archive;
    if (wua::is_wua_file(req.title_root)) {
        // The scanner reads the archive in place (same layer pick as the runtime's CafeFilesystem).
        const char* override_title = std::getenv("NWIIU_WUA_TITLE");
        std::string error;
        archive = wua::Archive::open(req.title_root, override_title ? override_title : "", &error);
        if (!archive) {
            o.why = "cannot open .wua for the first-launch shader scan: " + error;
            return o;
        }
    }
    auto& c = progress::counters();
    o.catalog = std::make_shared<plist::PsCatalog>();
    scan::Options opt;
    opt.title_root = req.title_root;
    opt.archive = archive;
    opt.profile = req.profile;
    opt.cache_dir = req.cache_dir;
    opt.stamp = req.stamp;
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    opt.threads = req.threads != 0 ? req.threads : std::max(1u, std::min(4u, hw > 2 ? hw - 2 : 1u));
    opt.write_pairs = false;
    opt.signatures_file = req.sigs;
    if (const auto vp = variants_path(req.sigs); !vp.empty() && std::filesystem::exists(vp)) opt.variants_file = vp;
    opt.ps_catalog = o.catalog.get();
    opt.progress_done = &c.scan_done;
    opt.progress_total = &c.scan_total;
    opt.conformance = false;
    opt.stages = req.stages;
    const uint64_t t0 = progress::now_ms();
    o.report = scan::run_scan(opt);
    o.ms = progress::now_ms() - t0;
    o.ran = true;
    if (o.report.refused) {
        o.why = o.report.refusal;
        return o;
    }
    if (o.report.interrupted) {
        o.why = "interrupted";
        return o;
    }
    if (gsemu::enabled()) {  // macyoshi-gs2: GS pass-through stages, their PS, the rows' kernels (gs_prep.h)
        const uint64_t g0 = progress::now_ms();
        gsprep::Input gin;
        gin.groups = gsprep::collect_groups(opt, o.gs);
        const size_t files = o.gs.files, skipped = o.gs.groups_skipped;
        gin.rows = gsprep::launch_rows(req.list, req.cache_dir);
        shcache::ShaderDiskCache disk(req.cache_dir);
        gin.disk = &disk;
        gin.stamp = req.stamp.empty() ? shcache::build_stamp() : req.stamp;
        gin.stages = req.stages;
        gin.catalog = o.catalog.get();
        o.gs = gsprep::prepare(gin);
        o.gs.files = files;
        o.gs.groups_skipped = skipped;
        o.gs_ran = true;
        std::fprintf(stderr, "%s ms=%llu\n", o.gs.line().c_str(),
                     static_cast<unsigned long long>(progress::now_ms() - g0));
    }
    if (req.defer_marker) {
        o.marker_pending = want;
    } else {
        commit_marker(req.cache_dir, want);
    }
    return o;
}

bool commit_marker(const std::filesystem::path& cache_dir, const std::string& text) {
    const auto path = marker_path(cache_dir);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += ".tmp." + std::to_string(::getpid());
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out.flush()) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    ::nwii::runtime::fsx::replace(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

bool commit_after_prewarm(const std::string& marker_pending, const shcache::PrewarmResult& prewarm,
                          const std::filesystem::path& cache_dir) {
    if (marker_pending.empty() || !prewarm.complete()) return false;
    return commit_marker(cache_dir, marker_pending);
}

std::string log_line(const Outcome& o) {
    std::ostringstream s;
    const auto& r = o.report;
    s << "SHADER-PREPARE-SCAN ran=" << (o.ran ? 1 : 0) << " skipped=" << (o.skipped ? 1 : 0)
      << " ms=" << o.ms << " files=" << r.files_seen << " archives=" << r.archives
      << " archive_errors=" << r.archives_failed << " ps_catalog=" << r.ps_catalog
      << " vs_translated=" << r.vs_translated << " vs_cached=" << r.vs_cached
      << " sig_records=" << r.sig_records << " sig_matched=" << r.sig_matched
      << " variants=" << r.variants_built << "/" << r.variants_loaded
      << " index=" << r.index_entries << " failures=" << r.failures.size();
    if (!o.why.empty()) s << " why=\"" << o.why << "\"";
    return s.str();
}

}  // namespace nwii::runtime::firstlaunch
