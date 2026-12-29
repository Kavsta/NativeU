void pmcs_lz_report();
void pmcs_asset_report();
#include "yexp/lab_frames.h"
// (shared2) the recorder exists only where lab_frames.h declares it (features.lab_recorder AND YEXP_DEV_TOOLS); else the
// header's inline no-ops stand in and this file is empty on every platform
#if defined(YEXP_TITLE_LAB_RECORDER) && YEXP_TITLE_LAB_RECORDER && YEXP_DEV_TOOLS
#include "yexp/yexp_home.h"
#include "runtime.h"
namespace labframes {
// One producer, no per-frame I/O. The exit thread reads a published prefix only.
struct Rec {uint64_t ns,swap,draws,gpuN; uint32_t frames; float scale,busy; bool picture;
    int filter;
    uint32_t prep,acquire,record,submit;
    uint64_t fs,fsn,codec,resume,callback,reads,videoBytes,otherBytes;
    uint32_t reading,decoding;};
static Rec table[48000];
static std::atomic<uint32_t> length{0};
void push(uint64_t ns,uint64_t draws,bool picture,float scale,double busy,uint64_t samples,uint64_t t0,uint64_t t1,uint64_t t2,uint64_t t3) {
    const auto i=length.load(std::memory_order_relaxed);
    if(i>=48000) return;
    uint64_t calls,fs; fs_stats(calls,fs);
    auto us=[](uint64_t dur){return uint32_t(dur/1000);};
    table[i]={ns,swap.load(),draws,samples,uint32_t(videos.load()),scale,float(busy),picture,filterId,
              us(t1-t0),us(t2-t1),us(t3-t2),us(ns-t3),fs/1000,calls,codecUs.load(),resumeUs.load(),callbackUs.load(),
              readUs.load(),movieBytes.load(),otherBytes.load(),readsPending.load(),decodePending.load()};
    filterId=-1;
    length.store(i+1,std::memory_order_release);
}
// Record long virtual CPU holds and queue waits in RAM. No string lookups,
// sampling threads, file writes or kernel queries on the measured path.
struct Stall {uint32_t at,guest,key,lr,us; char kind;};
static Stall stalls[512];
static std::atomic<bool> ready[512]{};
static std::atomic<unsigned> inserted{0};
void slow(char kind,uint32_t guest,uint32_t key,uint32_t lr,uint64_t ns){
    if(ns<4000000 || !opening()) return;
    unsigned i=inserted.fetch_add(1,std::memory_order_relaxed);
    if(i>=512) return;
    stalls[i]={uint32_t(swap.load(std::memory_order_relaxed)),guest,key,lr,uint32_t(ns/1000),kind};
    ready[i].store(true,std::memory_order_release);
}
void finish() {
    for(unsigned i=0;i<512 && i<inserted.load();++i) {
        if(!ready[i].load(std::memory_order_acquire)) continue;
        const auto& s=stalls[i];
        LOG("[lat] %u %c %08X %08X %08X %u",s.at,s.kind,s.guest,s.key,s.lr,s.us);
    }
    pmcs_asset_report();
    pmcs_lz_report();
    const auto n=length.load(std::memory_order_acquire);
    LOG("[lab] presents=%u swaps=%llu port=%llu movie=%llu",n,(unsigned long long)swap.load(),(unsigned long long)port.load(),(unsigned long long)videos.load());
    FILE* file=fopen(yexp::run_file("pmcs-frames.csv").c_str(),"wb");
    if(!file) {LOG("[lab] frame log open failed");return;}
    setvbuf(file,nullptr,_IOFBF,65536);
    fprintf(file,"present,ns,guest_swap,draws,picture,scale,movie,gpu_ms,gpu_samples,filter,prep_us,acquire_us,record_us,submit_us,fs_us,fs_calls,decode_us,resume_us,callback_us,read_us,video_bytes,data_bytes,reading,decoding\n");
    uint64_t last=0;
    for(uint32_t i=0;i<n;i++) {
        const auto& r=table[i];
        fprintf(file,"%u,%llu,%llu,%llu,%d,%.3f,%u,%.3f,%llu,%d,%u,%u,%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%u,%u\n",i+1,(unsigned long long)r.ns,(unsigned long long)r.swap,
            (unsigned long long)(r.draws-last),int(r.picture),r.scale,r.frames,r.busy,(unsigned long long)r.gpuN,r.filter,
            r.prep,r.acquire,r.record,r.submit,(unsigned long long)r.fs,(unsigned long long)r.fsn,
            (unsigned long long)r.codec,(unsigned long long)r.resume,(unsigned long long)r.callback,
            (unsigned long long)r.reads,(unsigned long long)r.videoBytes,(unsigned long long)r.otherBytes,r.reading,r.decoding);
        last=r.draws;
    }
    if(fclose(file))LOG("[lab] frame log close failed");
}
}
#include "audio_out.h"
#include "yexp/yexp_guest_guard.h"
#ifdef __SWITCH__
#include <switch.h>
#endif
namespace labframes {
#ifdef __SWITCH__
static unsigned clockHz(PcvModuleId id) {
    ClkrstSession session{};
    uint32_t hz=0;
    if(R_SUCCEEDED(clkrstOpenSession(&session,id,3))) {
        clkrstGetClockRate(&session,&hz);
        clkrstCloseSession(&session);
    }
    return hz;
}
#endif
void health() {
    static auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    const auto now=std::chrono::steady_clock::now();
    if(now<deadline) return;
    deadline=now+std::chrono::seconds(10);
    unsigned cpu=0,gpu=0,memclock=0;
#ifdef __SWITCH__
    // (swhd-base) WWHD_STUDY_NO_PCV is our rig word for the same thing (Ryujinx has no clock service)
    if(!getenv("YEXP_NO_PCV") && !getenv("WWHD_STUDY_NO_PCV") && R_SUCCEEDED(clkrstInitialize())) {
        cpu=clockHz(PcvModuleId_CpuBus);gpu=clockHz(PcvModuleId_GPU);memclock=clockHz(PcvModuleId_EMC);
        clkrstExit();
    }
#endif
    uint64_t under,drop;
    audio::stats(under,drop);
    LOG("[sound] swap=%llu gain_pct=%d pulled=%llu active_pulls=%llu dsp_blocks=%llu unsupported=%llu",
        (unsigned long long)swap.load(),int(audio::master_volume()*100.f+.5f),
        (unsigned long long)pulled.load(),(unsigned long long)audible.load(),
        (unsigned long long)decoded.load(),(unsigned long long)unsupported.load());
    LOG("[health] swaps=%llu movie=%llu pcm=%llu nonzero_blocks=%llu under=%llu drop=%llu guard=%llu clocks=%u/%u/%u",
        (unsigned long long)swap.load(),(unsigned long long)videos.load(),(unsigned long long)pcm.load(),
        (unsigned long long)active.load(),(unsigned long long)under,(unsigned long long)drop,
        (unsigned long long)yexp::guest_guard::refused(),cpu,gpu,memclock);
}
}
#endif  // the recorder
