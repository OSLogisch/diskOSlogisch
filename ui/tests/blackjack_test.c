/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../blackjack_game.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    bj_hand h={{0,13,8},3};assert(bj_value(&h)==21);
    h.card[h.n++]=12;assert(bj_value(&h)==21);
    h.card[h.n++]=25;assert(bj_value(&h)==31);
    bj_game g;
    uint8_t deck[52]={0,5,12,9};bj_deal(&g,deck);assert(g.result==BJ_WIN && g.next==4);
    uint8_t push[52]={0,13,12,25};bj_deal(&g,push);assert(g.result==BJ_PUSH);
    uint8_t loss[52]={9,0,7,25};bj_deal(&g,loss);assert(g.result==BJ_LOSS);
    uint8_t bust[52]={9,5,7,8,10};bj_deal(&g,bust);assert(g.result==BJ_PLAY);
    bj_hit(&g);assert(g.result==BJ_LOSS && g.next==5);bj_hit(&g);assert(g.next==5);
    uint8_t dealer[52]={9,5,8,6,12};bj_deal(&g,dealer);bj_stand(&g);assert(g.result==BJ_WIN && g.next==5);
    uint8_t soft[52]={9,0,8,18};bj_deal(&g,soft);bj_stand(&g);assert(g.result==BJ_WIN && g.next==4);
    uint32_t seed=123;
    for(int j=0;j<10000;j++){
        bj_shuffle(deck,&seed);uint64_t seen=0;
        for(int i=0;i<52;i++){assert(deck[i]<52);seen|=UINT64_C(1)<<deck[i];}
        assert(seen==(UINT64_C(1)<<52)-1);
        bj_deal(&g,deck);
        while(g.result==BJ_PLAY && bj_value(&g.player)<17)bj_hit(&g);
        bj_stand(&g);assert(g.result!=BJ_PLAY && g.next==g.player.n+g.dealer.n && g.next<=52);
    }
    puts("blackjack: aces, natural 21, push, bust, dealer soft 17 and 10000 decks passed");return 0;
}
