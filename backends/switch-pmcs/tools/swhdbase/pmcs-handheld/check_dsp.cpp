#include "dsp_block.h"
#include <random>
#include <cassert>
#include <cstdio>
int main(){
 std::mt19937 rng(9827);
 for(unsigned test=0;test<80000;test++) {
    uint8_t d[8]; for(auto& x:d)x=rng();
    int16_t a=rng(),b=rng(),prev=rng(),prev2=rng(),s[15]={};
    unsigned n=1+rng()%14;
    pmcs::dsp_block(d,d[0],a,b,prev,prev2,s,n);
    for(unsigned i=0;i<n;i++) {
       int value=int8_t(d[i/2+1]<<(i&1?4:0))>>4;
       double x=std::ldexp(double(value),d[0]&15)+(double(a)*prev+double(b)*prev2)/2048.;
       prev2=prev;prev=std::clamp(std::floor(x+0.5),-32768.,32767.);
       assert(s[i]==prev);
    }
    assert(!s[n]);
 }
 puts("80000 DSP blocks passed, lengths 1-14, signed rounding and clipping");
}
