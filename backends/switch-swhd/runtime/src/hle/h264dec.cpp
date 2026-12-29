// H264DEC imports (nsysnet-style HLE table): the NativeU Cafe H.264 ABI and decoder on the scbl-nx Cpu/guest_call
// interface, packet timestamps kept through reordering. Built only for a title with features.codecs
// (titles/<t>/title.toml); the decoder adapter (h264_ffmpeg.h) needs the Switch FFmpeg prefix (PMCS_CODECS).
#include <algorithm>
#include <map>
#include <mutex>
#include <memory>
#include <utility>
#include <cmath>
#include <chrono>
#include "../yexp/lab_frames.h"
#include "../yexp/title_hooks.h"
#include "h264_ffmpeg.h"
#include "h264_callback_slots.h"
#ifndef PMCS_ABI_TEST
#include "../runtime.h"
#include "../yexp/yexp_guest_guard.h"
#endif

// a title overrides it (yexp/title_hooks.h); defined here so only a codec title's build has the symbol
__attribute__((weak)) void yexp_title_movie_drained() {}

namespace {
namespace av = nwii::runtime::h264;
constexpr uint32_t badArg = 0x1010000, badPacket = 0x1000000;
using Clock = std::chrono::steady_clock;
struct Picture {
    uint32_t address, w, h, pitch;
    double pts;
    std::vector<uint8_t> pixels;
};
struct Movie {
    std::mutex lock;
    bool active=false;
    void playing(bool on) {
        if(active==on) return;
        if(on) ++labframes::movies; else --labframes::movies;
        active=on;
    }
    ~Movie(){playing(false);}
    av::SoftwareDecoder decoder;
    uint32_t bytes=0, stream=0, length=0, callback=0, user=0, frames=0, packets=0, errors=0;
    double pts=0;
    bool immediate=false, decoding=false;
    std::vector<uint8_t> packet; // private snapshot for the off-core codec, reused
    uint64_t decode_us=0, max_decode_us=0, regain_us=0, max_regain_us=0;
    Clock::time_point started;
};
std::mutex tableLock;
std::map<uint32_t,std::shared_ptr<Movie>> movies;
bool valid(uint32_t p, uint32_t n) {
    return p>=4096 && n && uint64_t(p)+n<=0x100000000ULL &&
           yexp::guest_guard::check(p,n,"H264 range");
}
std::shared_ptr<Movie> lookup(Cpu* c) {
    std::lock_guard<std::mutex> l(tableLock);
    auto it=movies.find(c->r[3]);
    return it==movies.end() ? nullptr : it->second;
}
uint32_t required(uint32_t level) {
    if(level<11) return 0x18c;
    if(level==11) return 0x384;
    if(level<=20) return 0x948;
    if(level==21) return 0x1290;
    if(level<=30) return 0x1fa4;
    if(level==31) return 0x4650;
    if(level==32) return 0x5000;
    if(level<=41) return 0x8000;
    if(level==42) return 0x8800;
    return level<=50 ? 0x1af40 : 0x2d000;
}
uint32_t submitFrame(Cpu* c, bool drain) {
    auto d=lookup(c);
    if(!d) return badArg;
    const uint32_t work=c->r[3];
    std::vector<Picture> out;
    std::unique_lock<std::mutex> l(d->lock);
    if(!drain && (d->length>32u*1024*1024 || !valid(d->stream,d->length) || !valid(c->r[4],1))) return badArg;
    if(d->decoding) return badArg;
    d->packet.clear();
    if(!drain) {
        auto* p=mem::ptr(d->stream);
        d->packet.assign(p,p+d->length);
        ++d->packets;
    }
    // Video, audio and the MP4 feeder share virtual core 2. Enter the host codec
    // without that core. Only the owned input and output buffers cross the wait.
    // Never reacquire the core holding the table or per-stream mutex.
    const uint32_t dst=drain ? 0u:c->r[4];
    const double when=drain ? 0.:d->pts;
    d->decoding=true;
    l.unlock();
    bool ok;
    Clock::time_point begin, end;
    {
#ifndef PMCS_ABI_TEST
        BlockingScope release;
#endif
        labframes::decodePending.fetch_add(1,std::memory_order_relaxed);
        begin=Clock::now();
        ok=d->decoder.submit(std::span<const uint8_t>(d->packet),dst,when,out);
        end=Clock::now();
        labframes::decodePending.fetch_sub(1,std::memory_order_relaxed);
    }
    l.lock();
    d->decoding=false;
    uint64_t codec=std::chrono::duration_cast<std::chrono::microseconds>(end-begin).count();
    uint64_t regain=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-end).count();
    labframes::codecUs.fetch_add(codec,std::memory_order_relaxed);
    labframes::resumeUs.fetch_add(regain,std::memory_order_relaxed);
    d->decode_us+=codec; d->max_decode_us=std::max(codec,d->max_decode_us);
    d->regain_us+=regain; d->max_regain_us=std::max(regain,d->max_regain_us);
    if (!ok) {
        ++d->errors;
        LOG("[movie] decode error packet=%u drain=%d",d->packets,int(drain));
        return badPacket;
    }
    // FFmpeg already buffers B frames. Do not delay their callbacks twice.
    if (!d->immediate && out.size()>1)
        std::stable_sort(out.begin(),out.end(),[](const Picture& a,const Picture& b){return a.pts<b.pts;});
    for(auto& f:out) {
        if(!valid(f.address,uint32_t(f.pixels.size()))) {++d->errors;return badArg;}
        std::memcpy(mem::ptr(f.address),f.pixels.data(),f.pixels.size());
        if(!drain) d->decoder.recycle(f.pixels);
        const auto slot=av::callback_slot(d->frames,av::callback_slot_count(d->bytes));
        ++d->frames; ++labframes::videos;
        const auto cb=d->callback;
        if(!cb){++d->errors;return badArg;}
        const uint32_t a=av::callback_argument(work,slot), result=a+32;
        std::memset(mem::ptr(a),0,av::kCallbackArgumentBytes);
        st32(a,1); st32(a+4,a+16); st32(a+8,d->user); st32(a+16,result);
        st32(result,100); st64(result+8,f64_as_u64(f.pts));
        st32(result+16,f.w); st32(result+20,f.h); st32(result+24,f.pitch); st32(result+0x44,f.address);
        if(d->frames==1 || d->frames%150==0)
            LOG("[movie] output=%u size=%ux%u pitch=%u pts=%.3f elapsed_ms=%llu",d->frames,f.w,f.h,f.pitch,f.pts,
                (unsigned long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-d->started).count());
        // Leave no mutex held while executing arbitrary guest code.
        l.unlock();
        const auto t = Clock::now();
        guest_call(c,cb,{a});
        labframes::callbackUs.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-t).count(),
                                        std::memory_order_relaxed);
        l.lock();
    }
    if(drain) d->playing(false);
    if(drain) LOG("[codec] cpu_wall_us=%llu max=%llu guest_resume_us=%llu max=%llu",
        (unsigned long long)d->decode_us,(unsigned long long)d->max_decode_us,
        (unsigned long long)d->regain_us,(unsigned long long)d->max_regain_us);
    if(drain) LOG("[movie] end packets=%u frames=%u errors=%u elapsed_ms=%llu",d->packets,d->frames,d->errors,
        (unsigned long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-d->started).count());
    return drain ? 0u : 0xe4u;
}
}
HLE(h264,H264DECMemoryRequirement) {
    const auto profile=c->r[3],level=c->r[4],w=c->r[5],h=c->r[6],dst=c->r[7];
    if(!valid(dst,4)||w<32||h<32||w>2800||h>1408||level>=52||(profile!=66 && profile!=77 && profile!=100)) return ret(c,badArg);
    st32(dst,(required(level)<<10)+0x447);ret(c,0);
}
HLE(h264,H264DECCheckMemSegmentation) { ret(c,0); }
HLE(h264,H264DECInitParam) {
    const auto size=c->r[3],base=c->r[4];
    if(size<4096||!valid(base,size)) return ret(c,badArg);
    auto d=std::make_shared<Movie>(); d->bytes=size;
    {std::lock_guard<std::mutex> l(tableLock);movies[base]=d;}
    LOG("[movie] init buffer=%08X bytes=%u",base,size);
    ret(c,0);
}
HLE(h264,H264DECOpen) { ret(c,lookup(c)?0:badArg); }
HLE(h264,H264DECBegin) {
    auto d=lookup(c); if(!d) return ret(c,badArg);
    std::lock_guard<std::mutex> l(d->lock);
    if(d->decoding) return ret(c,badArg);
    d->decode_us=d->max_decode_us=d->regain_us=d->max_regain_us=0;
    d->decoder.reset(); d->started=Clock::now(); d->frames=d->packets=d->errors=d->length=0;
    d->playing(true);
    LOG("[movie] begin ffmpeg");ret(c,0);
}
HLE(h264,H264DECClose) {
    std::lock_guard<std::mutex> l(tableLock);
    auto it=movies.find(c->r[3]);
    if(it==movies.end()) return ret(c,badArg);
    auto stream=it->second;
    std::lock_guard<std::mutex> sl(stream->lock);
    if(stream->decoding) return ret(c,badArg);
    movies.erase(it);ret(c,0);
}
HLE(h264,H264DECSetParam_FPTR_OUTPUT) {
    auto d=lookup(c); if(!d) return ret(c,badArg);
    std::lock_guard<std::mutex> l(d->lock); if(d->decoding) return ret(c,badArg); d->callback=c->r[4];ret(c,0);
}
HLE(h264,H264DECSetParam_OUTPUT_PER_FRAME) {
    auto d=lookup(c); if(!d) return ret(c,badArg);
    std::lock_guard<std::mutex> l(d->lock); if(d->decoding) return ret(c,badArg); d->immediate=c->r[4]!=0;ret(c,0);
}
HLE(h264,H264DECSetParam_USER_MEMORY) {
    auto d=lookup(c); if(!d || !valid(c->r[4],4)) return ret(c,badArg);
    std::lock_guard<std::mutex> l(d->lock); if(d->decoding) return ret(c,badArg); d->user=ld32(c->r[4]);ret(c,0);
}
HLE(h264,H264DECSetBitstream) {
    auto d=lookup(c); if(!d || !std::isfinite(c->f[1].ps0)) return ret(c,badArg);
    std::lock_guard<std::mutex> l(d->lock);
    if(d->decoding) return ret(c,badArg);
    d->stream=c->r[4];d->length=c->r[5];d->pts=c->f[1].ps0;ret(c,0);
}
HLE(h264,H264DECExecute) { ret(c,submitFrame(c,false)); }
HLE(h264,H264DECEnd) {
    const auto rc=submitFrame(c,true);
#ifndef PMCS_ABI_TEST
    // a title may act on a finished film (Color Splash: scripted input starts only now)
    if (rc==0 && labframes::videos.load()>0) yexp_title_movie_drained();
#endif
    ret(c,rc);
}
