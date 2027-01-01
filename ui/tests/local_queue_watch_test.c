/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_watch.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    assert(lq_key_pending(100,1,1,0)==LQ_KEY_WAIT);
    assert(lq_key_pending(1501,1,1,0)==LQ_KEY_REFUSE);
    assert(lq_key_pending(1501,1,1,1)==LQ_KEY_CLEAR);
    assert(lq_key_pending(1501,1,0,1)==LQ_KEY_REFUSE);
    assert(lq_key_pending(100,0,1,1)==LQ_KEY_REFUSE);
    assert(lq_key_report_after(10000,10001,5,5)); /* report processed before evdev */
    assert(!lq_key_report_after(10000,9999,4,5)); /* stale STOP */
    assert(!lq_key_report_after(10000,11501,4,5));
    assert(!lq_key_report_after(0,10001,5,5));
    assert(lq_key_report_after(0,10001,~0u,0));  /* serial wrap */
    assert(lq_key_restarted(10000,10100,10,11,850,0));
    assert(lq_key_restarted(10000,10100,~0u,1,3500,100));
    assert(!lq_key_restarted(0,10100,10,11,850,0)); /* no monotonic key clock */
    assert(!lq_key_restarted(10000,9999,10,11,850,0)); /* A103 predated key */
    assert(!lq_key_restarted(10000,11501,10,11,850,0)); /* unrelated later rewind */
    assert(!lq_key_restarted(10000,10100,10,10,850,0)); /* repeated position */
    assert(!lq_key_restarted(10000,10100,11,10,850,0)); /* regressed seq */
    assert(!lq_key_restarted(10000,10100,10,11,850,900)); /* still playing */
    assert(!lq_key_restarted(10000,10100,10,11,850,750)); /* negligible jitter */

    assert(lq_key_noop(10000,11500,10,11,850,2150));
    assert(!lq_key_noop(10000,10999,10,11,850,1400));
    assert(!lq_key_noop(10000,11500,10,11,850,0));
    assert(!lq_key_noop(10000,11500,10,11,850,900));
    assert(!lq_key_noop(10000,11500,10,11,850,7000));
    assert(!lq_key_noop(10000,12501,10,11,850,2150));
    assert(!lq_key_noop(10000,11500,10,10,850,2150));
    assert(!lq_key_noop(0,11500,10,11,850,2150));

    lql_anchor a={.generation=1,.transport=2,.library=3,.media=4,.token=5,.mode=0,.row_id=1,.playing=1,.pos_seq=99,.path_seq=90,.position_ms=9800,.duration_ms=10000,.path="/a"};
    lql_anchor b=a;b.token++;b.row_id++;b.path_seq=100;b.pos_seq=101;b.position_ms=200;strcpy(b.path,"/b");
    lql_anchor paused=a;paused.playing=0;paused.paused=1;
    assert(lqw_key_anchor_valid(&paused) && !lqw_valid(&paused) && lqw_key_next_candidate(&paused,&b));
    lqw w={0};lql_anchor prev;
    assert(!lqw_feed(&w,&a,100,&prev));
    assert(!lqw_feed(&w,NULL,200,&prev));
    assert(lqw_feed(&w,&b,300,&prev) && lql_same(&a,&prev));
    assert(!lqw_feed(&w,&b,301,&prev));
    lqw_reset(&w);assert(!lqw_feed(&w,&a,100,&prev));
    lqw_fence(&w,a.generation,a.transport+1);
    assert(!w.valid && !lqw_feed(&w,NULL,200,&prev));
    assert(!lqw_feed(&w,&b,300,&prev)); /* old near-end evidence is gone */
    lqw_reset(&w);assert(!lqw_feed(&w,&a,100,&prev));
    lqw_fence(&w,a.generation,a.transport);
    assert(w.valid && lqw_feed(&w,&b,200,&prev));
    for(unsigned i=0;i<8;i++){
        lqw_reset(&w);assert(!lqw_feed(&w,&a,100,&prev));
        lql_anchor x=b;
        switch(i){case 0:x.transport++;break;case 1:x.media++;break;case 2:x.library++;break;case 3:x.generation++;break;case 4:x.mode=1;break;case 5:x.row_id=a.row_id;break;case 6:x.position_ms=LQ_BOUNDARY_START_MS+1;break;case 7:x.pos_seq=x.path_seq;break;}
        assert(!lqw_feed(&w,&x,200,&prev));
    }
    lqw_reset(&w);assert(!lqw_feed(&w,&a,100,&prev));
    assert(!lqw_feed(&w,&a,2900,&prev)); /* repeated stale reports do not refresh */
    assert(!lqw_feed(&w,&a,5200,&prev)); /* expired duplicate must not rearm */
    assert(!lqw_feed(&w,&b,5300,&prev));
    lqw_reset(&w);assert(!lqw_feed(&w,&a,UINT32_MAX-100,&prev));
    assert(lqw_feed(&w,&b,100,&prev)); /* tick wrap */
    lqw_reset(&w);a.mode=b.mode=1;strcpy(b.path,a.path);
    assert(!lqw_feed(&w,&a,100,&prev));assert(lqw_feed(&w,&b,200,&prev));
    lqw_reset(&w);a.position_ms=5999;
    assert(!lqw_feed(&w,&a,100,&prev));assert(!lqw_feed(&w,&b,200,&prev));
    assert(lqw_key_next_candidate(&a,&b));
    lql_anchor physical=b;physical.transport++;
    assert(!lqw_key_next_candidate(&a,&physical));
    physical=b;physical.row_id=a.row_id;assert(!lqw_key_next_candidate(&a,&physical));
    physical=b;physical.position_ms=LQ_BOUNDARY_START_MS+1;
    assert(!lqw_key_next_candidate(&a,&physical));
    lqw_reset(&w);a.position_ms=6000;b.position_ms=LQ_BOUNDARY_START_MS;
    assert(!lqw_feed(&w,&a,100,&prev));assert(lqw_feed(&w,&b,5000,&prev));
    lqw_reset(&w);a.position_ms=9800;
    assert(!lqw_feed(&w,&a,100,&prev));
    lql_anchor ended=a;ended.playing=0;ended.pos_seq++;ended.position_ms=10000;
    assert(lqw_end_candidate(&w,&ended,200));
    ended.paused=1;assert(!lqw_end_candidate(&w,&ended,200));ended.paused=0;
    lql_anchor malformed=ended;malformed.position_ms=malformed.duration_ms+1;
    assert(!lqw_end_candidate(&w,&malformed,200));
    malformed=ended;malformed.duration_ms++;
    assert(!lqw_end_candidate(&w,&malformed,200));
    lqw altered=w;
    lqw_defer(&altered,&a,&ended,200,1);
    lql_anchor renewed=a;renewed.path_seq++;renewed.pos_seq++;
    assert(!lqw_feed(&altered,&renewed,201,&prev) && !altered.pending);
    assert(!lqw_end_candidate(&altered,&ended,202));
    lql_anchor same_pos=a;same_pos.playing=0;
    assert(lqw_end_candidate(&w,&same_pos,200));
    same_pos.position_ms--;assert(!lqw_end_candidate(&w,&same_pos,200));
    assert(!lqw_end_candidate(&w,&ended,6000));
    ended.transport++;assert(!lqw_end_candidate(&w,&ended,200));ended.transport--;
    ended.row_id++;assert(!lqw_end_candidate(&w,&ended,200));ended.row_id--;
    ended.playing=1;assert(!lqw_end_candidate(&w,&ended,200));
    /* A durable edit crosses the first fresh boundary report. The pair
     * can be taken once after the worker finishes, even with no new report. */
    lqw_reset(&w);a.position_ms=9800;b.position_ms=200;
    assert(!lqw_feed(&w,&a,100,&prev));
    assert(lqw_feed(&w,&b,200,&prev));
    lqw_defer(&w,&prev,&b,200,0);
    lql_anchor fresh=b;fresh.pos_seq++;fresh.position_ms=700;
    assert(!lqw_feed(&w,&fresh,300,&prev));
    assert(lqw_take(&w,&fresh,400,&prev)==1 && lql_same(&prev,&a));
    assert(!lqw_take(&w,&fresh,401,&prev));
    lqw_defer(&w,&a,&b,200,0);fresh.position_ms=LQ_BOUNDARY_START_MS+1;
    assert(!lqw_take(&w,&fresh,400,&prev));
    lqw_defer(&w,&a,&b,200,0);fresh=b;fresh.transport++;
    lqw_fence(&w,fresh.generation,fresh.transport);
    assert(!w.pending && !lqw_take(&w,&fresh,400,&prev));
    lqw_defer(&w,&a,&b,200,0);fresh=b;fresh.token++;
    assert(!lqw_take(&w,&fresh,400,&prev));
    lqw_defer(&w,&a,&b,200,0);
    assert(!lqw_take(&w,&b,5201,&prev));
    lqw_reset(&w);assert(!lqw_feed(&w,&a,100,&prev));
    ended=a;ended.playing=0;ended.pos_seq++;ended.position_ms=10000;
    assert(lqw_end_candidate(&w,&ended,200));
    lqw_defer(&w,&a,&ended,200,1);
    assert(lqw_take(&w,&ended,300,&prev)==2);
    lqw_defer(&w,&a,&ended,200,1);ended.playing=1;
    assert(!lqw_take(&w,&ended,300,&prev));
    puts("queue observation history tests passed");return 0;
}
