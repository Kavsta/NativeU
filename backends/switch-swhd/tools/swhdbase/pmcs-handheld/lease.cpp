#include "movie_assets.h"
#include <cstdio>
#include <cassert>
using namespace pmcs_assets;
int main(){
 for(unsigned flags=0;flags<128;++flags){
    Lease z{bool(flags&1),bool(flags&2)};
    bool movie=flags&4,running=flags&8,busy=flags&16,enabled=flags&32,main=flags&64;
    const Action d=z.poll(movie,running,busy,enabled,main);
    if(d==enable) assert(main && movie && running && !busy && !enabled && !z.declined && z.owned);
    if(d==restore) assert(!movie && (flags&1) && !busy && running && enabled && !z.owned);
    if(busy || !running)assert(d==keep);
    if(!movie && !(flags&1))assert(d==keep);
 }
 Lease z;
 assert(z.poll(true,true,false,false,true)==enable);
 assert(z.poll(true,true,true,true,true)==keep);
 assert(z.poll(false,true,true,true,true)==keep);
 assert(z.poll(false,true,false,true,false)==restore);
 assert(z.poll(true,true,false,false,true)==enable);
 z.guest_request(true);
 assert(z.poll(true,true,false,false,true)==keep);
 assert(z.poll(false,true,false,true,true)==keep);
 assert(z.poll(true,true,false,true,true)==keep);
 assert(z.poll(false,true,false,true,true)==keep);
 puts("128 state checks, drain while busy, explicit guest request and pre-enabled mode passed");
}
