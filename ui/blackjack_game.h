/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_BLACKJACK_GAME_H
#define DISKOS_BLACKJACK_GAME_H
#include <stdint.h>
#include <string.h>
/* One 52-card deck, no money, bets or persistent account. Dealer stands on
 * all 17s. Cards encode suit * 13 + rank (ace=0). No heap or timers. */
enum { BJ_PLAY, BJ_WIN, BJ_LOSS, BJ_PUSH };
typedef struct { uint8_t card[52], n; } bj_hand;
typedef struct { bj_hand player,dealer; uint8_t deck[52],next; int result; } bj_game;
static inline int bj_value(const bj_hand *h){
    int v=0,aces=0;
    for(unsigned i=0;i<h->n;i++){
        int r=h->card[i]%13;
        v+=r==0?1:r>=9?10:r+1;aces+=r==0;
    }
    return aces && v<=11?v+10:v;
}
static inline uint32_t bj_random(uint32_t *s){
    uint32_t x=*s?*s:0x9e3779b9u;
    x^=x<<13;x^=x>>17;x^=x<<5;return *s=x;
}
static inline void bj_shuffle(uint8_t deck[52],uint32_t *seed){
    for(unsigned i=0;i<52;i++)deck[i]=(uint8_t)i;
    for(unsigned i=51;i>0;i--){
        unsigned j=bj_random(seed)%(i+1);
        uint8_t t=deck[i];deck[i]=deck[j];deck[j]=t;
    }
}
static inline int bj_draw(bj_game *g,bj_hand *h){
    if(g->next>=52 || h->n>=52)return 0;
    h->card[h->n++]=g->deck[g->next++];return 1;
}
static inline void bj_stand(bj_game *g){
    if(g->result!=BJ_PLAY)return;
    int p=bj_value(&g->player),d=bj_value(&g->dealer);
    while(d<17 && bj_draw(g,&g->dealer))d=bj_value(&g->dealer);
    g->result=d>21 || p>d?BJ_WIN:p<d?BJ_LOSS:BJ_PUSH;
}
static inline void bj_deal(bj_game *g,const uint8_t deck[52]){
    memset(g,0,sizeof *g);memcpy(g->deck,deck,52);
    bj_draw(g,&g->player);bj_draw(g,&g->dealer);
    bj_draw(g,&g->player);bj_draw(g,&g->dealer);
    int p=bj_value(&g->player),d=bj_value(&g->dealer);
    if(p==21 || d==21)g->result=p==d?BJ_PUSH:p==21?BJ_WIN:BJ_LOSS;
}
static inline void bj_hit(bj_game *g){
    if(g->result!=BJ_PLAY || !bj_draw(g,&g->player))return;
    int p=bj_value(&g->player);
    if(p>21)g->result=BJ_LOSS;
    else if(p==21)bj_stand(g);
}
#endif
