#include "swap_receipt.h"
#include <random>
#include <cassert>
#include <cstdio>
int main(){
    constexpr int64_t dt=33366666;
    uint64_t hits=0;
    std::mt19937 gen(0x52c6);
    for(unsigned i=0;i<500000;++i) {
        const auto serial=uint64_t(100 + i);
        const int64_t base=100000000000LL + int64_t(i)*dt;
        const auto wait=dt-20000000 + gen() % (5*dt);
        const auto observed=base+wait;
        const int64_t offset=gen()%1300000;
        const bool one=(gen()%8!=0), same=(gen()%5!=0), prior=(gen()%6!=0);
        const bool swapon=(gen()%8!=0),waiton=(gen()%7!=0);
        SwapReceipt s;
        s.returned(serial-(prior?1:2),17,base);
        s.record(serial,serial-10,serial-(one?9:8),17,observed-offset,swapon);
        auto allowed=s.take(serial,serial-(one?9:8),same?17:19,observed,dt,waiton);
        assert(allowed==(one && same && prior && swapon && waiton && offset<=1000000 && wait>=dt && wait<4*dt));
        assert(!s.take(serial,serial-(one?9:8),17,observed,dt,true));
        hits+=allowed;
    }
    printf("500000 generated intervals passed, %llu eligible, zero double uses\n",(unsigned long long)hits);
}
