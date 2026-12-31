/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_BLACKJACK_GAME_H
#define DISKOS_BLACKJACK_GAME_H
#include <stdint.h>
#include <string.h>
/* Offline single deck. Dealer stands on soft 17. One split per round,
 * matching card values; split aces receive one card each. Split 21 is
 * ordinary 21. Both hands share the same deck and one dealer draw. */
enum { BJ_PLAY, BJ_WIN, BJ_LOSS, BJ_PUSH, BJ_MIXED };
typedef struct { uint8_t card[52], n; } bj_hand;
typedef struct {
    bj_hand player,second,dealer;
    uint8_t deck[52],next,hands,active,done[2];
    int result,hand_result[2];
} bj_game;
static inline int bj_rank_value(unsigned c){
    unsigned r=c%13;return r==0?1:r>=9?10:(int)r+1;
}
static inline int bj_value(const bj_hand *h){
    int v=0,aces=0;
    for(unsigned i=0;i<h->n;i++){v+=bj_rank_value(h->card[i]);aces+=h->card[i]%13==0;}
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
static inline bj_hand *bj_active(bj_game *g){return g->active?&g->second:&g->player;}
static inline int bj_can_split(const bj_game *g){
    return g->result==BJ_PLAY && g->hands==1 && g->player.n==2 &&
        g->next<=50 && bj_rank_value(g->player.card[0])==bj_rank_value(g->player.card[1]);
}
static inline int bj_compare(int p,int d){
    return p>21?BJ_LOSS:d>21 || p>d?BJ_WIN:p<d?BJ_LOSS:BJ_PUSH;
}
static inline void bj_finish(bj_game *g){
    int p=bj_value(&g->player),q=bj_value(&g->second),d=bj_value(&g->dealer);
    if(p<=21 || (g->hands==2 && q<=21))
        while(d<17 && bj_draw(g,&g->dealer))d=bj_value(&g->dealer);
    g->hand_result[0]=bj_compare(p,d);
    if(g->hands==2)g->hand_result[1]=bj_compare(q,d);
    g->result=g->hands==2 && g->hand_result[0]!=g->hand_result[1]?BJ_MIXED:g->hand_result[0];
}
static inline void bj_stand(bj_game *g){
    if(g->result!=BJ_PLAY)return;
    g->done[g->active]=1;
    if(g->hands==2 && !g->done[1]){g->active=1;return;}
    bj_finish(g);
}
static inline void bj_deal(bj_game *g,const uint8_t deck[52]){
    memset(g,0,sizeof *g);memcpy(g->deck,deck,52);g->hands=1;
    bj_draw(g,&g->player);bj_draw(g,&g->dealer);
    bj_draw(g,&g->player);bj_draw(g,&g->dealer);
    int p=bj_value(&g->player),d=bj_value(&g->dealer);
    if(p==21 || d==21){g->result=p==d?BJ_PUSH:p==21?BJ_WIN:BJ_LOSS;g->hand_result[0]=g->result;g->done[0]=1;}
}
static inline void bj_hit(bj_game *g){
    if(g->result!=BJ_PLAY || !bj_draw(g,bj_active(g)))return;
    if(bj_value(bj_active(g))>=21)bj_stand(g);
}
static inline int bj_can_double(const bj_game *g){
    const bj_hand *h=g->active?&g->second:&g->player;
    return g->result==BJ_PLAY && !g->done[g->active] && h->n==2 && g->next<52;
}
static inline int bj_double(bj_game *g){
    if(!bj_can_double(g)||!bj_draw(g,bj_active(g)))return 0;
    bj_stand(g);return 1;
}
static inline int bj_split(bj_game *g){
    if(!bj_can_split(g))return 0;
    int aces=g->player.card[0]%13==0;
    g->second.card[0]=g->player.card[1];g->second.n=1;g->player.n=1;g->hands=2;
    bj_draw(g,&g->player);bj_draw(g,&g->second);
    /* Skip hands that are already 21. Split aces are both finished. */
    if(aces || bj_value(&g->second)==21)g->done[1]=1;
    if(aces || bj_value(&g->player)==21)bj_stand(g);
    return 1;
}
/* Offline virtual chips only. One bankroll per run, high score across runs. */
enum { BJ_START_POINTS=1000, BJ_BET=50, BJ_MAX_POINTS=1000000000 };
typedef struct { int points, stake[2], settled, wins, losses, pushes, best; } bj_points;
static inline void bj_points_reset(bj_points *p){
    memset(p,0,sizeof *p);p->points=p->best=BJ_START_POINTS;p->settled=1;
}
static inline void bj_points_restart(bj_points *p){
    int best=p->best;bj_points_reset(p);if(best>p->best)p->best=best;
}
/* Final balance is always a valid all-in bet, even if below the usual step. */
static inline int bj_bet_clamp(const bj_points *p,int bet){
    if(p->points<=0)return 0;
    if(bet<BJ_BET)bet=BJ_BET;
    return bet>p->points?p->points:bet;
}
static inline int bj_bet_adjust(const bj_points *p,int bet,int up){
    int64_t next=(int64_t)bj_bet_clamp(p,bet)+(up?BJ_BET:-BJ_BET);
    if(next>p->points)next=p->points;
    return bj_bet_clamp(p,(int)next);
}
static inline int bj_points_deal(bj_points *p,int bet){
    if(!p->settled||bet<=0||bet!=bj_bet_clamp(p,bet))return 0;
    p->points-=bet;p->stake[0]=bet;p->stake[1]=0;p->settled=0;return 1;
}
static inline int bj_points_split(bj_points *p,bj_game *g){
    int stake=p->stake[0];
    if(p->settled||stake<=0||p->points<stake||!bj_split(g))return 0;
    p->points-=stake;p->stake[1]=stake;return 1;
}
static inline int bj_points_double(bj_points *p,bj_game *g){
    unsigned i=g->active;
    if(p->settled||p->stake[i]<=0||p->points<p->stake[i]||!bj_double(g))return 0;
    p->points-=p->stake[i];p->stake[i]*=2;return 1;
}
static inline void bj_points_settle(bj_points *p,const bj_game *g){
    if(p->settled||g->result==BJ_PLAY)return;
    p->settled=1;
    int64_t cash=p->points;
    for(unsigned i=0;i<g->hands;i++){
        int r=g->hand_result[i];
        if(r==BJ_WIN){cash+=(int64_t)p->stake[i]*2;p->wins++;}
        else if(r==BJ_PUSH){cash+=p->stake[i];p->pushes++;}
        else p->losses++;
    }
    p->points=cash>BJ_MAX_POINTS?BJ_MAX_POINTS:(int)cash;
    if(p->points>p->best)p->best=p->points;
}
#endif
