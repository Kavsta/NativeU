// Read-only host validation of compressed PortArea archive members.
// Prefixes at +4 have the LZ11 header. The EU guest loop consumes the body at +8.
#include "runtime/lz.h"
#include "pmcs_lz.h"
#include <random>
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>
using namespace nwii::runtime;
int main(int argc,char**argv) {
 size_t large=0,count=0,compound=0,other=0,raw=0,packed=0;
 double elapsed=0;
 for(int i=1;i<argc;++i) {
  std::ifstream f(argv[i],std::ios::binary);
  std::vector<unsigned char> b((std::istreambuf_iterator<char>(f)),{});
  assert(b.size()>=12);
  auto u32=[&](size_t k)->uint32_t{assert(k+4<=b.size());return (uint32_t(b[k])<<24)|(uint32_t(b[k+1])<<16)|(uint32_t(b[k+2])<<8)|b[k+3];};
  assert(u32(0)==b.size());
  if(b.size()<160)continue;
  const size_t table=u32(0x8c);assert(table<=b.size());
  for(size_t off=0x8c;off<0x8c+0x94*u32(8);off+=0x94) {
   size_t start=u32(off),bytes=u32(off+4),len=u32(off+16);
   assert(start>=table && start+bytes<=b.size());
   if(bytes==len){++raw;continue;}
   if(len>lz::kMaxOutput || !pmcs_lz::matches(&b[start],bytes,len)){++other;continue;}
   auto in=std::span<const uint8_t>(b.data()+start,bytes);
   std::vector<uint8_t> ref(len);
   auto expected=lz::lz11_decode_body(in.subspan(8),ref.data(),len,0);assert(expected.ok);
   if(len>=16777216)large++;
   std::vector<uint8_t> out(len);
   auto t=std::chrono::steady_clock::now();
   auto result=pmcs_lz::decode(in.data(),bytes,out.data(),len);
   elapsed+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
   assert(result && ref==out);
   count++;compound+=len;packed+=bytes;
  }
 }
 std::mt19937 g(904);
 for(int i=0;i<40000;i++){
   unsigned n=g()%900+1, m=8+g()%120;
   std::vector<uint8_t> in(m),out(n),ref(n);
   for(auto& c:in)c=g();
   in[0]=19;in[4]=17;in[5]=n;in[6]=n>>8;in[7]=0;
   auto expect=lz::lz11_decode_body(std::span<const uint8_t>(in).subspan(8),ref.data(),n,0);
   bool ok=pmcs_lz::decode(in.data(),m,out.data(),n);
   assert(ok==expect.ok && (!ok||ref==out));
 }
 printf("fuzz=40000 large=%zu ",large);
 printf("validated=%zu packed=%zu expanded=%zu stored=%zu other=%zu host_only_ms=%.2f\n",count,packed,compound,raw,other,elapsed);
}
