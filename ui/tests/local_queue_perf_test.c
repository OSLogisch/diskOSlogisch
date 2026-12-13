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
    assert(lqp_load_due(0,0,0,0,0));
    assert(!lqp_load_due(1,UINT32_MAX,0,0,0)); /* inactive preview: explicit open only */
    assert(!lqp_load_due(1,4999,0,1,0));assert(lqp_load_due(1,5000,0,1,0));
    assert(!lqp_load_due(1,29999,0,0,1));assert(lqp_load_due(1,30000,0,0,1));
    assert(!lqp_load_due(1,100,UINT32_MAX-100,0,1));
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
    lq_item items[2]={{.occurrence=1,.song={.path="/a",.title="A",.artist="Artist",.dur_ms=1000}},
                      {.occurrence=2,.song={.path="/b",.title="B"}}};
    lq_item copy[2];memcpy(copy,items,sizeof items);
    lq_view v={.revision=4,.n=2,.items=items},w={.revision=4,.n=2,.items=copy};
    assert(lqp_view_equal(&v,&w));copy[0].song.title[5]='x';assert(lqp_view_equal(&v,&w));
    for(int i=0;i<8;i++){
        memcpy(copy,items,sizeof items);
        switch(i){case 0:copy[0].occurrence++;break;case 1:copy[0].song.path[1]='c';break;
        case 2:copy[0].song.title[0]='C';break;case 3:copy[0].song.artist[0]='Z';break;
        case 4:copy[0].song.track++;break;case 5:copy[0].song.flags++;break;
        case 6:copy[0].song.dur_ms++;break;case 7:copy[0]=items[1];copy[1]=items[0];break;}
        assert(!lqp_view_equal(&v,&w));
    }
    memcpy(copy,items,sizeof items);w.revision++;assert(!lqp_view_equal(&v,&w));w.revision--;
    w.n=1;assert(!lqp_view_equal(&v,&w));w.n=2;w.items=NULL;assert(!lqp_view_equal(&v,&w));
    lqp_row_key key={.publication=7,.index=0,.occurrence=1};
    assert(lqp_row_current(&key,7,&v));assert(!lqp_row_current(&key,8,&v));
    key.index=2;assert(!lqp_row_current(&key,7,&v));key.index=0;
    key.occurrence=2;assert(!lqp_row_current(&key,7,&v));key.occurrence=1;
    assert(!strcmp(lqp_queue_caption(0,1,1,0,0,0),"Queue unavailable - retry"));
    assert(!strcmp(lqp_queue_caption(1,1,0,0,0,0),"Saved only - playback off"));
    assert(!strcmp(lqp_queue_caption(1,0,1,1,0,0),"No manual songs queued"));
    assert(!strcmp(lqp_queue_caption(1,1,1,1,1,1),"After playback history"));
    for(int mode=-1;mode<=4;mode++){
        assert(lqp_queue_mode_supported(mode)==(mode==0 || mode==1));
        assert(!strcmp(lqp_queue_caption(1,1,1,0,0,mode),
            mode==0 || mode==1?"Manual songs play next":"Waiting for Order or Shuffle"));
    }
    assert(lqp_page_clamp(5,0)==0);
    assert(lqp_page_clamp(5,3)==0);
    assert(lqp_page_clamp(5,4)==1);
    assert(lqp_page_for(3,4)==1);
    assert(lqp_page_for(2,4)==0);
    assert(lqp_page_for(399,400)==133);
    assert(lqp_page_for(400,400)==133);
    int centres[]={45,100,170,224,290};
    assert(lqp_drag_target(centres,5,2,170)==2);
    assert(lqp_drag_target(centres,5,2,224)==2);
    assert(lqp_drag_target(centres,5,2,225)==3);
    assert(lqp_drag_target(centres,5,2,99)==1);
    assert(lqp_drag_target(centres,5,2,-10)==0);
    assert(lqp_drag_target(centres,5,0,400)==4);
    assert(lqp_drag_target(centres,5,4,-10)==0);
    assert(lqp_drag_target(centres,1,0,400)==0);
    assert(lqp_drag_target(NULL,0,0,0)==0);
    assert(lqp_drag_target(centres,5,5,0)==5);
    size_t unknown=0;assert(lqp_duration(&v,&unknown)==1000 && unknown==1);
    items[0].song.dur_ms=INT32_MAX;items[1].song.dur_ms=INT32_MAX;
    assert(lqp_duration(&v,&unknown)==UINT64_C(4294967294) && !unknown);
    assert(lqp_duration(NULL,&unknown)==0 && !unknown);
    assert(lqp_midtrack(1,1,0,12,10,5000,10000));
    assert(!lqp_midtrack(1,1,0,12,10,LQ_BOUNDARY_START_MS,10000));
    assert(!lqp_midtrack(1,1,0,12,10,10000-LQ_BOUNDARY_END_MS,10000));
    assert(!lqp_midtrack(1,1,0,12,12,5000,10000));
    assert(!lqp_midtrack(1,1,1,12,10,5000,10000));
    assert(!lqp_midtrack(1,0,0,12,10,5000,10000));
    assert(!lqp_midtrack(1,1,0,12,10,5000,0));
    puts("queue performance guards: 100000 repeated reports + cache and ACK checks passed");return 0;
}
