#include "queue_safety.h"
#include "yexp/yexp_fresh.h"
#include <cassert>
#include <cstdio>
using namespace queue_safety;
int main() {
 for (int i=0;i<32;++i) {
    bool r=i&1,b=i&2,d=i&4,guard=i&8,fail=i&16;
    auto status=yexp::fresh::status_of(fail?"abort()":"PMCS_PORT_COMPLETE");
    assert(restart_blocked(r,b,d,guard,status)==((r||b)&&!d&&(fail||!guard)));
    if (r&&!d) assert(restart_blocked(r,b,d,guard,yexp::fresh::status_of("watchdog: transport")));
    for (int j=0;j<8;++j) {
        auto action=decide(r,b,j);
        if (b) assert(action==Action::fail);
        else if (r) assert(action==Action::retire);
        else assert(action==(j<4?Action::retry:Action::fail));
    }
 }
 const unsigned u[]={0,1,4,16,288,292,0xfffffffeu,0xffffffffu};
 for (auto at:u)for(auto n:u)for(auto pad:u)for(auto size:u)
    assert(fits(at,n,pad,size)==(uint64_t(at)+n+pad<=size));
 puts("passed faulted semaphore, timeout, receipt, abort and stream bounds");
}
