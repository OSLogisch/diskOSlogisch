/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_epoch.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
int main(void){
    lqe_epoch e=LQE_INIT;assert(lqe_read(&e)==0);
    const char *commands[]={"0100001000000005","0102000C0001","0103001000000000",
        "0201000C0000","0201000C0001","0201000C0002","0666000C0002",
        "0657000C0008","0642000C0000","06b3001D","0806000C0001",
        "0687000C0001","0820000C0000","0821000C0001","0822000C0000"};
    for(unsigned i=0;i<sizeof commands/sizeof commands[0];i++){
        assert(lqe_frame(commands[i]));
        lqe_note_frame(&e,commands[i]);assert(lqe_read(&e)==i+1);
    }
    assert(lqe_soft_frame("0201000C0000"));
    assert(lqe_soft_frame("0103001000001388"));
    assert(!lqe_soft_frame("010300100000zzzz") && !lqe_soft_frame("01030010"));
    assert(!lqe_soft_frame("0201000C0001") && !lqe_soft_frame("0201000C0002") &&
           !lqe_soft_frame("0102000C0001") && !lqe_soft_frame("0100001000000005"));
    unsigned before=lqe_read(&e);
    const char *probes[]={"02020008","0715000C0030","0647000C0001","a202","",NULL};
    for(unsigned i=0;i<sizeof probes/sizeof probes[0];i++){
        assert(!lqe_frame(probes[i]));lqe_note_frame(&e,probes[i]);
        assert(lqe_read(&e)==before);
    }
    lqe_bump(&e);assert(lqe_read(&e)==before+1);
    lqe_epoch soft=LQE_INIT;
    lqe_note_external(&e,&soft,1);
    assert(lqe_read(&e)==before+2 && lqe_read(&soft)==1);
    lqe_note_external(&e,&soft,0);
    assert(lqe_read(&e)==before+3 && lqe_read(&soft)==1);
    const unsigned gestures[][2]={{252,251},{267,266},{262,263}};
    for(unsigned settings=0;settings<8;settings++){
        int single=settings&1,dbl=(settings>>1)&1,lng=(settings>>2)&1;
        for(unsigned gesture=0;gesture<3;gesture++){
            int volume=(settings>>gesture)&1;
            for(int i=0;i<2;i++){
                unsigned code=gestures[gesture][i];
                int expected=volume?0:i?-1:1;
                assert(lqe_key_navigation(1,code,1,single,dbl,lng)==expected);
                assert(lqe_key_navigation(1,code,2,single,dbl,lng)==expected);
                assert(!lqe_key_navigation(1,code,0,single,dbl,lng));
                assert(!lqe_key_navigation(0,code,1,single,dbl,lng));
                assert(!lqe_key_navigation(1,code,1,-1,-1,-1));
            }
        }
    }
    assert(!lqe_key_navigation(1,250,1,0,0,0));
    atomic_store(&e.value,UINT_MAX);lqe_bump(&e);assert(lqe_read(&e)==0);
    puts("queue transport epoch: navigation, mode, route, external intent and wrap passed");
    return 0;
}
