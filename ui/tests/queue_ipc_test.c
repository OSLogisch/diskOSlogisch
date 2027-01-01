/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../ipc.c"
#include <assert.h>

static void report(int state){
    char frame[512];
    int n=snprintf(frame,sizeof frame,
        "a2020000{\"state\":%d,\"song\":\"{\\\"id\\\":5,\\\"pos_id\\\":1,"
        "\\\"is_cue\\\":0,\\\"is_sacd\\\":0,\\\"song_file_path\\\":\\\"/x\\\"}\"}",state);
    assert(n>8 && n<(int)sizeof frame);
    char len[5];snprintf(len,sizeof len,"%04X",(unsigned)n);
    memcpy(frame+4,len,4);
    parse_frame(frame,n);
}
static int started(void){
    track_state_t s;unsigned tx,soft;int proof;
    assert(ipc_queue_follow_snapshot(&s,&tx,&soft,&proof));
    assert(s.have_track && s.pos_id==1 && !strcmp(s.path,"/x"));
    return proof;
}
int main(void){
    g_state.player_generation=g_generation=1;
    report(0);
    queue_start_generation=g_generation;
    queue_start_epoch=ipc_queue_epoch();
    queue_start_seq=g_state.seq;
    parse_frame("a103001000000010",16);
    assert(!started());
    report(0);
    assert(!started());
    parse_frame("a103001000000020",16);
    assert(started());
    report(0); /* a second metadata update before the owner wakes */
    assert(started());
    report(2);report(0);
    assert(!started());
    parse_frame("a103001000000030",16);
    assert(started());
    lqe_bump(&g_queue_epoch);
    assert(!started());
}
