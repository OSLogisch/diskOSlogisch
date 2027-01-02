/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_live.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void){
    lql_anchor plain={.row_id=1,.pos_seq=2,.path_seq=1,.mode=0,.playing=1,.path="/music.flac",.duration_ms=10000};
    lqc_sample sample;
    assert(lql_sample(&plain,&sample) && sample.e.track==-1 && sample.e.path==sample.path && sample.e.confirmed);
    plain.flags=1;assert(!lql_sample(&plain,&sample));
    plain.flags=2;assert(!lql_sample(&plain,&sample));
    for(int flags=1;flags<=2;flags++){
        plain.flags=flags;plain.track=3;plain.position_ms=100;
        assert(lql_sample(&plain,&sample) && sample.e.track==3 && sample.e.flags==flags);
        lql_anchor other=plain;other.track++;
        assert(lql_dispatch_current(&plain,&plain,1));
        assert(!lql_dispatch_current(&plain,&other,1));
    }
    plain.flags=0;plain.pos_seq=1;assert(!lql_sample(&plain,&sample));
    lql_anchor a={.generation=3,.transport=9,.token=5,.library=7,.media=8,.mode=1,.row_id=42,.flags=1,.path="/cue.flac",.pos_seq=20,.path_seq=18,.playing=1};
    lql_anchor b=a;
    assert(lql_same(&a,&b));
    b.pos_seq++;b.playing=0;assert(lql_same(&a,&b));
    b=a;b.token++;assert(!lql_same(&a,&b));
    b=a;b.row_id++;assert(!lql_same(&a,&b));
    b=a;b.mode=0;assert(!lql_same(&a,&b));
    b=a;b.transport++;assert(!lql_same(&a,&b));
    b=a;b.generation++;assert(!lql_same(&a,&b));
    b=a;b.library++;assert(!lql_same(&a,&b));
    b=a;b.media++;assert(!lql_same(&a,&b));
    b=a;b.flags=0;assert(!lql_same(&a,&b));
    b=a;strcpy(b.path,"/other");assert(!lql_same(&a,&b));
    b=a;b.path[0]=0;assert(!lql_same(&a,&b));
    memset(a.path,'x',sizeof a.path);b=a;assert(!lql_same(&a,&b));
    assert(!lql_position_fresh(0,18));assert(!lql_position_fresh(18,18));
    assert(!lql_position_fresh(17,18));assert(lql_position_fresh(19,18));
    assert(lql_position_fresh(1,UINT32_MAX));assert(!lql_position_fresh(0,UINT32_MAX));
    /* Manual Next works mid-track; natural handoff remains early only. */
    assert(lq_dispatch_position(0,1,2500,5000));
    assert(!lq_dispatch_position(0,1,2501,10000));
    assert(!lq_dispatch_position(0,1,2500,4500));
    assert(lq_dispatch_position(1,1,9000,10000));
    assert(!lq_dispatch_position(1,0,9000,10000));
    assert(!lq_dispatch_position(1,1,10000,10000));
    assert(!lq_dispatch_position(1,1,-1,10000));
    plain.pos_seq=20;plain.path_seq=18;plain.position_ms=5000;
    b=plain;assert(lql_next_current(&plain,&b));
    b.pos_seq++;assert(lql_next_current(&plain,&b));
    b=plain;b.playing=0;assert(!lql_next_current(&plain,&b));
    b=plain;b.pos_seq--;assert(!lql_next_current(&plain,&b));
    b=plain;b.path_seq--;assert(!lql_next_current(&plain,&b));
    b=plain;b.transport++;assert(!lql_next_current(&plain,&b));
    b=plain;b.position_ms=b.duration_ms;assert(!lql_next_current(&plain,&b));
    b=plain;b.mode=plain.mode=1;assert(!lql_next_current(&plain,&b));
    assert(lql_dispatch_current(&plain,&b,1));
    assert(!lql_dispatch_current(&plain,&b,0));
    b.position_ms=1000;assert(lql_dispatch_current(&plain,&b,0));
    b.path_seq--;assert(!lql_dispatch_current(&plain,&b,0));
    plain.generation=5;plain.transport=9;plain.library=12;plain.media=4;plain.token=17;plain.mode=0;
    lql_gap(&plain,&sample);
    assert(sample.e.local && !sample.e.confirmed && !sample.e.row_id && !sample.path[0]);
    assert(sample.e.generation==5 && sample.e.transport==9 && sample.e.library==12 &&
           sample.e.media==4 && sample.e.token==17 && sample.mode==0);
    assert(lql_experiment_parse("copy\n",5)==LQL_EXPERIMENT_COPY);
    assert(lql_experiment_parse("editable\n",9)==LQL_EXPERIMENT_EDITABLE);
    assert(lql_experiment_parse("copy",4)==LQL_EXPERIMENT_OFF);
    assert(lql_experiment_parse("copy\nx",6)==LQL_EXPERIMENT_OFF);
    assert(lql_experiment_parse(NULL,5)==LQL_EXPERIMENT_OFF);
    assert(lql_experiment_parse("1\n",2)==LQL_EXPERIMENT_OFF);
    assert(lql_saved_mode(NULL)==-1&&lql_saved_mode("0")==LQL_EXPERIMENT_OFF);
    assert(lql_saved_mode("1")==LQL_EXPERIMENT_COPY&&lql_saved_mode("2")==LQL_EXPERIMENT_EDITABLE);
    assert(lql_saved_mode("-1")==-2&&lql_saved_mode("1bad")==-2&&lql_saved_mode("")==-2);
    assert(lql_start_mode(257,lql_saved_mode("1bad"),LQL_EXPERIMENT_COPY)==LQL_EXPERIMENT_OFF);
    assert(lql_start_mode(257,-1,LQL_EXPERIMENT_COPY)==LQL_EXPERIMENT_COPY);
    assert(lql_start_mode(257,LQL_EXPERIMENT_OFF,LQL_EXPERIMENT_COPY)==LQL_EXPERIMENT_OFF);
    assert(lql_start_mode(257,LQL_EXPERIMENT_EDITABLE,LQL_EXPERIMENT_COPY)==LQL_EXPERIMENT_COPY);
    assert(lql_start_mode(257,-1,LQL_EXPERIMENT_EDITABLE)==LQL_EXPERIMENT_COPY);
    assert(lql_start_mode(257,99,LQL_EXPERIMENT_COPY)==LQL_EXPERIMENT_OFF);
    assert(lql_start_mode(240,LQL_EXPERIMENT_COPY,LQL_EXPERIMENT_COPY)==LQL_EXPERIMENT_OFF);
    puts("live queue identity and intent-specific dispatch tests passed");return 0;
}
