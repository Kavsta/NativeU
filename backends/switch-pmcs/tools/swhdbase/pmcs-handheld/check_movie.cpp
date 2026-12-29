#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include <initializer_list>
#include <bit>
#include <cmath>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/bsf.h>
#include <libavcodec/avcodec.h>
#include <libavutil/sha.h>
}
#define PMCS_ABI_TEST 1
#define HLE(mod,n) void n(Cpu* c)
#define LOG(...) do {fprintf(stderr,__VA_ARGS__);fprintf(stderr,"\n");}while(0)
struct Cpu { unsigned r[32]{}; struct {double ps0;}f[32]{}; };
namespace mem { std::vector<unsigned char> ram(64<<20); auto ptr(unsigned p){return ram.data()+p;} }
namespace yexp::guest_guard {bool check(unsigned p,unsigned n,const char*){return uint64_t(p)+n<=mem::ram.size();}}
void st32(unsigned p,unsigned v){v=__builtin_bswap32(v); memcpy(mem::ptr(p),&v,4);}
void st64(unsigned p,uint64_t v){v=__builtin_bswap64(v); memcpy(mem::ptr(p),&v,8);}
unsigned ld32(unsigned p){unsigned v;memcpy(&v,mem::ptr(p),4);return __builtin_bswap32(v);}
uint64_t f64_as_u64(double d){return std::bit_cast<uint64_t>(d);}
void ret(Cpu*c,unsigned x){c->r[3]=x;}
unsigned outputs=0;
double prev=-1;
AVSHA *sha;
void guest_call(Cpu* c,unsigned target,std::initializer_list<unsigned> args){
 assert(target==0x2000050 && args.size()==1);
 auto a=*args.begin(),p=ld32(ld32(a+4));
 assert(ld32(a)==1 && ld32(a+8)==42 && p==a+32 && ld32(p)==100);
 auto pts=std::bit_cast<double>((uint64_t(ld32(p+8))<<32)|ld32(p+12));
 assert(pts>prev);prev=pts;
 assert(ld32(p+16)==1280&&ld32(p+20)==720&&ld32(p+24)==1280);
 auto dst=ld32(p+0x44);
 assert(dst>=40*1024*1024 && dst<56*1024*1024);
 av_sha_update(sha,mem::ptr(dst),1280*720*3/2);++outputs;
 c->r[3]=0x7777;
}
#include "pmcs_h264.cpp"
int main(int argc,char**argv){
 Cpu c{};
 auto call=[&](auto fn,unsigned a,unsigned b=0,unsigned d=0){c.r[3]=a;c.r[4]=b;c.r[5]=d;fn(&c);return c.r[3];};
 c.r[6]=720;c.r[7]=0x2000;
 assert(call(H264DECMemoryRequirement,100,41,1280)==0);
 assert(ld32(0x2000)==(32u<<20)+0x447);
 constexpr unsigned base=0x4000,buf=35u<<20;
 assert(call(H264DECInitParam,4096,0xffffff00)==badArg);
 assert(!call(H264DECInitParam,ld32(0x2000),base));assert(!call(H264DECOpen,base));
 st32(0x2000,42); assert(!call(H264DECSetParam_USER_MEMORY,base,0x2000));
 assert(!call(H264DECSetParam_FPTR_OUTPUT,base,0x2000050));
 assert(!call(H264DECSetParam_OUTPUT_PER_FRAME,base,0));
 assert(!call(H264DECBegin,base));assert(call(H264DECExecute,base,buf)==badArg);
 AVFormatContext* fmt=nullptr; assert(!avformat_open_input(&fmt,argv[1],nullptr,nullptr));
 assert(avformat_find_stream_info(fmt,nullptr)>=0);
 int id=av_find_best_stream(fmt,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0);assert(id>=0);
 AVBSFContext* filter=nullptr;assert(!av_bsf_alloc(av_bsf_get_by_name("h264_mp4toannexb"),&filter));
 assert(!avcodec_parameters_copy(filter->par_in,fmt->streams[id]->codecpar));
 filter->time_base_in=fmt->streams[id]->time_base;assert(!av_bsf_init(filter));
 auto* pkt=av_packet_alloc();unsigned count=0;
 sha=av_sha_alloc();av_sha_init(sha,256);
 while(av_read_frame(fmt,pkt)>=0){
   if(pkt->stream_index!=id){av_packet_unref(pkt);continue;}
   assert(!av_bsf_send_packet(filter,pkt));
   while(av_bsf_receive_packet(filter,pkt)==0){
     assert(pkt->size<(4<<20));memcpy(mem::ptr(buf),pkt->data,pkt->size);
     c.f[1].ps0=pkt->pts*1000.*av_q2d(filter->time_base_out);
     assert(!call(H264DECSetBitstream,base,buf,pkt->size));
     assert(call(H264DECExecute,base,(40+(count%8)*2)<<20)==0xe4);
     ++count;av_packet_unref(pkt);
   }
 }
 assert(!call(H264DECEnd,base));assert(!call(H264DECClose,base));assert(call(H264DECOpen,base)==badArg);
 assert(count==2500 && count==outputs);
 unsigned char hash[32];av_sha_final(sha,hash);
 for(unsigned char b:hash)printf("%02x",b);puts("");
 av_free(sha);av_packet_free(&pkt);av_bsf_free(&filter);avformat_close_input(&fmt);
}
