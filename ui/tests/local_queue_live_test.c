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
    puts("live queue identity tests passed");return 0;
}
