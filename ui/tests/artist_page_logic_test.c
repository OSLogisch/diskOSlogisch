/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../artist_page_logic.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
int main(void){
    assert(ap_step(0,0,1)==0);
    assert(ap_step(0,1,1)==0 && ap_step(0,1,-1)==0);
    assert(ap_step(0,3,-1)==0 && ap_step(0,3,1)==1);
    assert(ap_step(2,3,1)==2 && ap_step(2,3,-1)==1);
    assert(ap_step(2,4,3)==3 && ap_step(2,4,-3)==0);
    assert(ap_fling_steps(-40,0)==-1 && ap_fling_steps(-40,-50)==-2);
    assert(ap_fling_steps(100,400)==3 && ap_fling_steps(40,-50)==1);
    int positions[4]={0,1,2,0};
    positions[1]=ap_step(positions[1],5,1);
    assert(positions[0]==0 && positions[1]==2 && positions[2]==2 && positions[3]==0);
    assert(ap_release_action(-60,6,140)==AP_FORWARD);
    assert(ap_release_action(60,6,140)==AP_BACK);
    assert(ap_release_action(10,60,140)==AP_NO_ACTION);
    assert(ap_release_action(40,40,140)==AP_NO_ACTION);
    assert(ap_release_action(0,0,45)==AP_BACK);
    assert(ap_release_action(0,0,140)==AP_OPEN);
    assert(ap_release_action(0,0,230)==AP_FORWARD);
    assert(ap_release_action(0,0,-1)==AP_NO_ACTION);
    assert(ap_release_action(0,0,286)==AP_NO_ACTION);
    mdb_album_key_t keys[]={
        {.owner="Artist B",.album="Shared"},
        {.owner="Artist A",.album="Shared"},
        {.owner="",.album="Shared",.owner_null=1},
        {.owner="",.album="Shared",.owner_null=0},
        {.owner="Artist A",.album="Other"}
    };
    qsort(keys,5,sizeof keys[0],ap_key_cmp);
    for(int i=1;i<5;i++)assert(ap_key_cmp(&keys[i-1],&keys[i])<0);
    mdb_album_key_t probe={.owner="Artist B",.album="Shared"};
    assert(bsearch(&probe,keys,5,sizeof keys[0],ap_key_cmp));
    snprintf(probe.owner,sizeof probe.owner,"Artist C");
    assert(!bsearch(&probe,keys,5,sizeof keys[0],ap_key_cmp));
    ap_song_slot slots[]={{91,0},{5,1},{27,2},{12,3}};
    qsort(slots,4,sizeof slots[0],ap_song_slot_cmp);
    assert(ap_song_slot_find(slots,4,91)==0 && ap_song_slot_find(slots,4,5)==1);
    assert(ap_song_slot_find(slots,4,27)==2 && ap_song_slot_find(slots,4,12)==3);
    assert(ap_song_slot_find(slots,4,8)==-1);
    puts("artist page: independent bounded strips, swipe/tap and exact release keys passed");
    return 0;
}
