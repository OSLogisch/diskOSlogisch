/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_perf.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    lqp_report r={0};
    assert(lqp_report_changed(&r,1,10,5,1));
    for(int i=0;i<100000;i++)assert(!lqp_report_changed(&r,1,10,5,1));
    assert(lqp_report_changed(&r,1,11,5,1));
    assert(lqp_report_changed(&r,1,11,5,0));
    assert(lqp_report_changed(&r,1,11,6,0));
    assert(lqp_report_changed(&r,2,11,6,0));
    lqp_mode m={0};assert(lqp_mode_due(&m,1,5,0));
    lqp_mode_store(&m,1,5,100,1);
    assert(!lqp_mode_due(&m,1,5,5099));assert(lqp_mode_due(&m,1,5,5100));
    assert(lqp_mode_due(&m,1,6,101));assert(lqp_mode_due(&m,2,5,101));
    lqp_mode_store(&m,1,5,100,-1);
    assert(!lqp_mode_due(&m,1,5,1099));assert(lqp_mode_due(&m,1,5,1100));
    lqp_mode_store(&m,1,5,UINT32_MAX-100,0);assert(!lqp_mode_due(&m,1,5,100));
    lqb_ack a={.result=LQB_WAIT,.sampled=1,.at=100,.row=3,.token=9,.generation=1,.transport=2,.library=3,.media=4,.last_seq=11,.position=500,.target={.song={.path="/x"}}};
    lqb_observation o={.local=1,.confirmed=1,.playing=1,.row_id=3,.token=9,.generation=1,.transport=2,.library=3,.media=4,.pos_seq=11,.path_seq=10,.position_ms=500,.path="/x"};
    assert(lqp_ack_duplicate(&a,&o,500));
    assert(!lqp_ack_duplicate(&a,&o,100+LQB_ACK_MS));
    for(int i=0;i<13;i++){
        lqb_observation x=o;
        switch(i){case 0:x.pos_seq++;break;case 1:x.token++;break;case 2:x.row_id++;break;case 3:x.playing=0;break;case 4:x.provisional=1;break;case 5:x.position_ms++;break;case 6:x.path="/y";break;case 7:x.flags=1;break;case 8:x.generation++;break;case 9:x.transport++;break;case 10:x.library++;break;case 11:x.media++;break;case 12:x.path_seq=x.pos_seq;break;}
        assert(!lqp_ack_duplicate(&a,&x,500));
    }
    puts("queue performance guards: 100000 repeated reports + cache and ACK checks passed");return 0;
}
