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
    /* 8s split: hand 1 busts, hand 2 beats the dealer. */
    uint8_t pairs[52]={7,5,20,9,8,12,11,23};
    bj_deal(&g,pairs);assert(bj_can_split(&g) && bj_split(&g));
    assert(g.hands==2 && g.active==0 && g.next==6 && !bj_can_split(&g));
    bj_hit(&g);assert(g.result==BJ_PLAY && g.active==1 && g.next==7 && bj_value(&g.player)>21);
    bj_stand(&g);assert(g.result==BJ_MIXED);
    assert(g.hand_result[0]==BJ_LOSS && g.hand_result[1]==BJ_WIN && g.next==8);
    /* Split aces get exactly one card; dealer resolves once. */
    uint8_t aces[52]={0,9,13,6,12,11};
    bj_deal(&g,aces);assert(bj_split(&g) && g.result==BJ_WIN && g.next==6);
    assert(g.player.n==2 && g.second.n==2 && g.hand_result[1]==BJ_WIN);
    /* Same value (different face ranks) is a legal split. */
    uint8_t tens[52]={10,6,12,9,0,5};
    bj_deal(&g,tens);assert(bj_split(&g) && g.active==1 && g.done[0]);
    bj_stand(&g);assert(g.hand_result[0]==BJ_WIN && g.hand_result[1]==BJ_LOSS && g.result==BJ_MIXED);
    /* Double consumes exactly one card, ends the hand and doubles the stake. */
    bj_points p;bj_points_reset(&p);assert(bj_points_deal(&p,50)&&p.points==950);
    uint8_t doubles[52]={4,9,5,6,9};bj_deal(&g,doubles);
    assert(bj_can_double(&g)&&bj_points_double(&p,&g));
    assert(g.next==5&&g.result==BJ_WIN&&p.stake[0]==100&&p.points==900);
    bj_points_settle(&p,&g);assert(p.points==1100&&p.wins==1);
    bj_points_settle(&p,&g);assert(p.points==1100&&p.wins==1);
    assert(!bj_points_double(&p,&g));
    bj_points_reset(&p);assert(bj_points_deal(&p,50));
    bj_deal(&g,pairs);assert(bj_points_split(&p,&g)&&p.points==900&&p.stake[1]==50);
    assert(bj_points_double(&p,&g)&&g.active==1&&p.stake[0]==100);
    bj_stand(&g);bj_points_settle(&p,&g);
    assert(p.points==950&&p.losses==1&&p.wins==1);
    assert(p.best==1000);
    bj_points_reset(&p);assert(p.points==1000&&p.best==1000&&p.settled);
    assert(bj_bet_adjust(&p,50,0)==50&&bj_bet_adjust(&p,50,1)==100);
    assert(bj_bet_adjust(&p,1000,1)==1000&&bj_bet_clamp(&p,5000)==1000);
    assert(!bj_points_deal(&p,0)&&!bj_points_deal(&p,1001)&&!bj_points_deal(&p,49));
    assert(bj_points_deal(&p,300)&&p.points==700);
    assert(!bj_points_deal(&p,50));bj_deal(&g,pairs);assert(bj_points_split(&p,&g)&&p.points==400&&p.stake[1]==300);
    assert(bj_points_double(&p,&g)&&p.points==100&&p.stake[0]==600);
    assert(!bj_points_double(&p,&g));bj_stand(&g);bj_points_settle(&p,&g);
    assert(p.points==700&&p.best==1000);
    bj_points_reset(&p);assert(bj_points_deal(&p,1000));bj_deal(&g,doubles);
    assert(!bj_points_double(&p,&g));bj_stand(&g);bj_points_settle(&p,&g);
    assert(p.points==0&&!bj_points_deal(&p,50));
    p.best=2400;bj_points_restart(&p);assert(p.points==1000&&p.best==2400&&p.settled);
    assert(bj_points_deal(&p,1000));bj_deal(&g,deck);bj_points_settle(&p,&g);
    assert(p.points==2000&&p.best==2400);
    p.points=25;assert(bj_bet_clamp(&p,50)==25&&bj_points_deal(&p,25));
    bj_deal(&g,loss);bj_points_settle(&p,&g);assert(p.points==0);
    uint32_t seed=123;
    for(int j=0;j<10000;j++){
        bj_shuffle(deck,&seed);uint64_t seen=0;
        for(int i=0;i<52;i++){assert(deck[i]<52);seen|=UINT64_C(1)<<deck[i];}
        assert(seen==(UINT64_C(1)<<52)-1);
        bj_deal(&g,deck);
        if(bj_can_split(&g))assert(bj_split(&g));
        while(g.result==BJ_PLAY){if(bj_value(bj_active(&g))<17)bj_hit(&g);else bj_stand(&g);}
        assert(g.next==g.player.n+g.second.n+g.dealer.n && g.next<=52);
    }
    puts("blackjack: aces, natural 21, push, bust, dealer soft 17 and 10000 decks passed");return 0;
}
