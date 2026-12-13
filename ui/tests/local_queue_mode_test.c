/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_mode.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {int n,fail;const char *frames[2];} wire;
static int send(void *ctx,const char *frame){
    wire *w=ctx;assert(w->n<2);w->frames[w->n++]=frame;
    return w->n==w->fail?-1:0;
}
int main(void){
    wire w={0};int result=9;
    assert(lqm_send_start(0,send,&w,&result)==0 && w.n==1 && result==LQM_UNTOUCHED);
    assert(!strcmp(w.frames[0],"0100001000000005"));
    w=(wire){0};assert(lqm_send_start(1,send,&w,&result)==0 && w.n==2 && result==LQM_SEQUENTIAL);
    assert(!strcmp(w.frames[0],"0102000C0000") && !strcmp(w.frames[1],"0100001000000005"));
    w=(wire){.fail=1};assert(lqm_send_start(1,send,&w,&result)==-1 && w.n==1 && result==LQM_UNKNOWN);
    w=(wire){.fail=2};assert(lqm_send_start(1,send,&w,&result)==-1 && w.n==2 && result==LQM_SEQUENTIAL);
    w=(wire){0};assert(lqm_send_start(2,send,&w,&result)==-1 && !w.n && result==LQM_UNTOUCHED);
    lqm_debt debt={0};assert(lqm_restore_target(&debt,1)==-1);
    lqm_note(&debt,0,LQM_UNTOUCHED);assert(!debt.pending);
    lqm_note(&debt,1,LQM_UNKNOWN);assert(debt.pending);
    assert(lqm_restore_target(&debt,-1)==1 && lqm_restore_target(&debt,3)==3);
    lqm_note(&debt,0,LQM_UNTOUCHED);assert(debt.pending);
    lqm_mode_accepted(&debt);assert(lqm_restore_target(&debt,1)==-1);
    lqm_note(&debt,1,LQM_SEQUENTIAL);assert(lqm_restore_target(&debt,0)==0);
    puts("queue mode: ordered wire pair, partial failures and restoration debt passed");return 0;
}
