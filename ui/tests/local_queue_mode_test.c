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
typedef struct {int value,fail,writes;} journal;
static int persist(void *ctx,int marker){
    journal *j=ctx;j->writes++;
    if(j->fail)return -1;
    j->value=marker;return 0;
}
typedef struct {int mode,marker,rc,calls;} preference_journal;
static int persist_pair(void *ctx,int mode,int marker){
    preference_journal *j=ctx;j->calls++;
    if(j->rc==-1)return -1;
    j->mode=mode;j->marker=marker;return j->rc;
}
int main(void){
    assert(lqm_near_end(96000,100000) && !lqm_near_end(95999,100000));
    assert(!lqm_near_end(0,0) && !lqm_near_end(11000,10000));
    assert(lqm_start_command(0,1)==4 && lqm_start_command(1,1)==4);
    assert(lqm_start_command(4,1)==0 && lqm_start_command(4,0)==1);
    for(int order=0;order<=1;order++){
        journal log={.fail=1};lqm_debt debt={0};
        assert(!lqm_before_single(&debt,order,persist,&log) && !debt.pending);
        log.fail=0;
        assert(lqm_before_single(&debt,order,persist,&log));
        assert(lqm_before_single(&debt,0,persist,&log) && log.writes==2);
        lqm_recover(&debt,log.value);
        assert(lqm_restore_target(&debt,-1)==order);
    }
    wire w={0};int result=9;
    assert(lqm_send_start(0,send,&w,&result)==0 && w.n==1 && result==LQM_UNTOUCHED);
    assert(!strcmp(w.frames[0],"0100001000000005"));
    w=(wire){0};assert(lqm_send_start(1,send,&w,&result)==0 && w.n==2 && result==LQM_SEQUENTIAL);
    assert(!strcmp(w.frames[0],"0102000C0000") && !strcmp(w.frames[1],"0100001000000005"));
    w=(wire){.fail=1};assert(lqm_send_start(1,send,&w,&result)==-1 && w.n==1 && result==LQM_UNKNOWN);
    w=(wire){.fail=2};assert(lqm_send_start(1,send,&w,&result)==-1 && w.n==2 && result==LQM_SEQUENTIAL);
    w=(wire){0};assert(lqm_send_start(2,send,&w,&result)==-1 && !w.n && result==LQM_UNTOUCHED);
    const char *replacement="0100001000000001";
    for(int mode=0;mode<=4;mode++){
        w=(wire){0};
        assert(lqm_send_replacement(mode,replacement,send,&w,&result)==0 && w.n==2 && result==mode);
        assert(w.frames[0][11]=='0'+mode && !strcmp(w.frames[1],replacement));
        w=(wire){.fail=1};
        assert(lqm_send_replacement(mode,replacement,send,&w,&result)==-1 && w.n==1 && result==LQM_UNKNOWN);
        w=(wire){.fail=2};
        assert(lqm_send_replacement(mode,replacement,send,&w,&result)==-1 && w.n==2 && result==mode);
    }
    w=(wire){0};assert(lqm_send_replacement(5,replacement,send,&w,&result)==-1 && !w.n && result==LQM_UNTOUCHED);
    lqm_debt debt={0};assert(lqm_restore_target(&debt,1)==-1);
    lqm_note(&debt,0,LQM_UNTOUCHED);assert(!debt.pending);
    lqm_note(&debt,1,LQM_UNKNOWN);assert(debt.pending);
    assert(lqm_restore_target(&debt,-1)==1 && lqm_restore_target(&debt,3)==3);
    lqm_note(&debt,0,LQM_UNTOUCHED);assert(debt.pending);
    lqm_mode_accepted(&debt);assert(lqm_restore_target(&debt,1)==-1);
    lqm_note(&debt,1,LQM_SEQUENTIAL);assert(lqm_restore_target(&debt,0)==0);
    journal j={0};lqm_recover(&debt,j.value);assert(!debt.pending);
    assert(lqm_before_override(&debt,0,persist,&j) && !j.writes);
    j.fail=1;assert(!lqm_before_override(&debt,1,persist,&j) && !debt.pending && !j.value);
    j.fail=0;assert(lqm_before_override(&debt,1,persist,&j) && debt.pending && j.value==1);
    /* Process dies before/during send; recovery must still owe the restore. */
    lqm_recover(&debt,j.value);assert(lqm_restore_target(&debt,-1)==1);
    assert(lqm_restore_target(&debt,4)==4); /* latest preference wins */
    j.fail=1;assert(!lqm_restore_accepted(&debt,persist,&j) && debt.pending && j.value==1);
    j.fail=0;assert(lqm_restore_accepted(&debt,persist,&j) && !debt.pending && !j.value);
    lqm_recover(&debt,j.value);assert(!debt.pending);
    preference_journal p={0};
    for(int mode=0;mode<=4;mode++){
        assert(lqm_defer_preference(&debt,mode,persist_pair,&p)==0);
        assert(p.mode==mode && p.marker==mode+2 && lqm_restore_target(&debt,-1)==mode);
        lqm_recover(&debt,p.marker);
        assert(debt.pending && lqm_restore_target(&debt,-1)==mode);
    }
    p.rc=-1;assert(lqm_defer_preference(&debt,0,persist_pair,&p)==-1);
    assert(lqm_restore_target(&debt,-1)==4 && p.marker==6);
    p.rc=-2;assert(lqm_defer_preference(&debt,1,persist_pair,&p)==-2);
    assert(lqm_restore_target(&debt,-1)==1 && p.marker==3);
    lqm_recover(&debt,5); /* deferred Repeat All survives a partial restore/start */
    assert(lqm_before_override(&debt,1,persist,&j) && j.value==5);
    lqm_note(&debt,1,LQM_UNKNOWN);
    assert(lqm_restore_target(&debt,-1)==3);
    lqm_recover(&debt,7);assert(!debt.pending);
    puts("queue mode: ordered wire pair, partial failures, persistent recovery and restoration debt passed");return 0;
}
