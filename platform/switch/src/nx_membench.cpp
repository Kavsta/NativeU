// nxdrawfast (2026-12-26) NWIIU_NX_MEMBENCH=1|exit[,<budget>]: small-copy bench of the deko3d memory types the SDL_GPU
// shim uses (nx/membench.h). Runs on its own deko3d device before the guest starts; logs one nxmembench line per cell,
// a ratio summary, and writes sdmc:/nxport/membench.tsv. With =exit the launch ends right after (NXDONE).
#include "nx/membench.h"
#include "nx/nx_platform.h"

#include <deko3d.h>
#include <switch.h>

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace nwii::nx {

// Returns true when the launch should end now (=exit).
bool membench_run_from_env() {
    const membench::Opts o = membench::parse(std::getenv("NWIIU_NX_MEMBENCH"));
    if (!o.on) return false;
    log("nxmembench: start budget=%llu B/cell sizes=40..4096 (pools: host=CpuUncached|GpuUncached buffer=CpuUncached|"
        "GpuCached hostc=CpuCached|GpuUncached heap=malloc)", static_cast<unsigned long long>(o.budget));
    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    DkDevice dev = dkDeviceCreate(&dm);
    if (!dev) {
        log("nxmembench: dkDeviceCreate failed");
        return o.exit_after;
    }
    constexpr uint32_t kBlock = membench::kRegion + (64u << 10);
    struct Pool {
        const char* name;
        uint32_t flags;
        bool cached;
        DkMemBlock mem{};
    };
    Pool pools[] = {{"host", DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached, false},
                    {"buffer", DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached, false},
                    {"hostc", DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached, true}};
    std::vector<membench::Region> regions;
    std::vector<DkMemBlock> blocks;
    for (auto& p : pools) {
        DkMemBlockMaker mm;
        dkMemBlockMakerDefaults(&mm, dev, kBlock);
        mm.flags = p.flags;
        p.mem = dkMemBlockCreate(&mm);
        if (!p.mem) {
            log("nxmembench: dkMemBlockCreate %s failed", p.name);
            continue;
        }
        regions.push_back({p.name, static_cast<uint8_t*>(dkMemBlockGetCpuAddr(p.mem)), kBlock, p.cached});
        blocks.push_back(p.mem);
    }
    std::vector<uint8_t> heap(kBlock, 0);
    regions.push_back({"heap", heap.data(), kBlock, false});
    blocks.push_back(nullptr);
    std::vector<uint8_t> src(4096);
    for (size_t i = 0; i < src.size(); ++i) src[i] = uint8_t(i * 13 + 5);
    const auto now = [] { return armTicksToNs(armGetSystemTick()); };
    const uint64_t t0 = now();
    const auto cells = membench::run_all(regions, src.data(), o.budget, now, [&](size_t ri, uint32_t off, uint32_t len) {
        if (blocks[ri] != nullptr) dkMemBlockFlushCpuCache(blocks[ri], off, len);
    });
    const uint64_t wall_ms = (now() - t0) / 1000000;
    FILE* f = std::fopen("sdmc:/nxport/membench.tsv", "w");
    if (f != nullptr) std::fprintf(f, "%s\n", membench::tsv_header().c_str());
    for (const auto& c : cells) {
        log("nxmembench: %s %s size=%u ns_per_op=%.1f MB/s=%.1f ops=%llu flushes=%llu", c.pool.c_str(),
            membench::mode_name(c.mode), c.size, c.ns_per_op(), c.mbps(), static_cast<unsigned long long>(c.ops),
            static_cast<unsigned long long>(c.flushes));
        if (f != nullptr) std::fprintf(f, "%s\n", membench::tsv_row(c).c_str());
    }
    if (f != nullptr) std::fclose(f);
    log("%s", membench::summary_line(cells, "host", "hostc").c_str());
    log("%s", membench::summary_line(cells, "buffer", "hostc").c_str());
    log("nxmembench: done cells=%zu wall_ms=%llu tsv=%s", cells.size(), static_cast<unsigned long long>(wall_ms),
        f != nullptr ? "sdmc:/nxport/membench.tsv" : "(open failed)");
    for (auto& p : pools)
        if (p.mem) dkMemBlockDestroy(p.mem);
    dkDeviceDestroy(dev);
    return o.exit_after;
}

}  // namespace nwii::nx
