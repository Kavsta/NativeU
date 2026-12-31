#include "swap_receipt.h"
#include <cassert>
int main(){
    static_assert(SwapReceipt::realFrame(false,false));
    static_assert(SwapReceipt::realFrame(true,false));
    static_assert(SwapReceipt::realFrame(false,true));
    static_assert(!SwapReceipt::realFrame(true,true));
    constexpr long long step=33366666LL, t=2000000000LL;
    for(unsigned scenario=0;scenario!=13;++scenario){
        SwapReceipt s;
        s.returned(scenario==1?30:31,scenario==2?2:1,t-(scenario==3?step-1:scenario==4?step*4:step));
        s.record(32,29,scenario==5?29:scenario==6?31:30,scenario==7?2:1,t-(scenario==8?1000001:0),scenario!=9);
        auto result=s.take(scenario==10?33:32,30,1,t-(scenario==11?1:0),step,scenario!=12);
        assert(result==(scenario==0));
        assert(!s.take(32,30,1,t,step,true));
    }
    SwapReceipt t1;
    t1.record(1,0,1,1,t,true);
    assert(!t1.take(1,1,1,t,step,true));
    for (unsigned i=0;i<100000;i++) {
        const auto now=t+1LL*i*step;
        t1.record(i+3,i,i+1,1,now,true);
        assert(t1.take(i+3,i+1,1,now,step,true)==(i>0));
        t1.returned(i+3,1,now);
    }
}
