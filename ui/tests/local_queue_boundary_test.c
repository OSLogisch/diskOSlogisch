/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_boundary.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    lqb_row rows[]={{1,0,0,"/a"},{2,0,0,"/b"},{3,0,0,"/a"}};
    size_t order[]={0,2,1};
    lqb_stock stock={.n=3,.current=1,.base=rows,.order=order};
    lqc_sample a={.e={.local=1,.confirmed=1,.playing=1,.generation=1,.transport=2,.library=3,.media=4,.token=5,.row_id=1,.pos_seq=99,.path_seq=90,.position_ms=9800},.path="/a",.mode=1,.duration_ms=10000};
    lqc_sample b=a;b.e.token++;b.e.row_id=3;b.e.path_seq=100;b.e.pos_seq=101;b.e.position_ms=200;
    assert(lq_boundary_forward(&a,&b,&stock)); /* shuffled duplicate path */
    lqc_sample paused=a;paused.e.playing=0;paused.paused=1;
    assert(!lq_boundary_forward(&paused,&b,&stock));
    assert(lq_boundary_forward_intent(&paused,&b,&stock,1));
    lqc_sample x=b;
    x.e.transport++;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.generation++;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.media++;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.library++;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.token=a.e.token;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.mode=0;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.playing=0;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.provisional=1;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.pos_seq=x.e.path_seq;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.pos_seq=98;x.e.path_seq=97;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.position_ms=LQ_BOUNDARY_START_MS+1;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.position_ms=LQ_BOUNDARY_START_MS;assert(lq_boundary_forward(&a,&x,&stock));
    x=b;x.duration_ms=2100;assert(!lq_boundary_forward(&a,&x,&stock));
    x=b;x.e.track=1;assert(!lq_boundary_forward(&a,&x,&stock));
    x=a;x.e.position_ms=5999;assert(!lq_boundary_forward(&x,&b,&stock));
    assert(lq_boundary_forward_intent(&x,&b,&stock,1));
    x.e.transport++;assert(!lq_boundary_forward_intent(&x,&b,&stock,1));
    x=a;x.e.position_ms=500;stock.current=2;
    assert(!lq_boundary_forward_intent(&x,&b,&stock,1));stock.current=1;
    stock.current=0;assert(!lq_boundary_forward(&a,&b,&stock));
    stock.current=2;assert(!lq_boundary_forward(&a,&b,&stock));
    stock.current=1;order[0]=1;assert(!lq_boundary_forward(&a,&b,&stock));
    order[0]=0;order[1]=1;order[2]=2;a.mode=b.mode=0;b.e.row_id=2;strcpy(b.path,"/b");
    assert(lq_boundary_forward(&a,&b,&stock));
    a.e.pos_seq=UINT32_MAX-1;a.e.path_seq=UINT32_MAX-2;b.e.path_seq=UINT32_MAX;b.e.pos_seq=1;
    assert(lq_boundary_forward(&a,&b,&stock));
    puts("natural queue boundary tests passed");return 0;
}
