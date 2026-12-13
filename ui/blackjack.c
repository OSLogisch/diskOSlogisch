/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "screens.h"
#include "theme.h"
#include "theme_kit.h"
#include "blackjack_game.h"
#include <stdio.h>
#include <time.h>

static lv_obj_t *dealer_score,*player_score,*dealer_cards,*player_cards,*result,*hit,*stand,*deal;
static bj_game game;
static uint32_t seed;
static int started;
static lv_obj_t *label(lv_obj_t *root,int y,int w,const char *s,int large){
    lv_obj_t *l=lv_label_create(root);lv_label_set_text(l,s);
    lv_obj_set_width(l,w);lv_obj_align(l,LV_ALIGN_TOP_MID,0,y);
    lv_label_set_long_mode(l,LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l,large?TF(UI_20):TF(UI_14),0);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_set_style_text_color(l,TC(TEXT_PRIMARY),0);return l;
}
static void cards(lv_obj_t *l,const bj_hand *h,int hide){
    static const char *rank[]={"A","2","3","4","5","6","7","8","9","10","J","Q","K"};
    static const char suit[]="SHDC";
    char b[320]={0};size_t off=0;
    for(unsigned i=0;i<h->n && off<sizeof b;i++){
        unsigned c=h->card[i];int n;
        if(i==1 && hide)n=snprintf(b+off,sizeof b-off,"  [?]");
        else n=snprintf(b+off,sizeof b-off,"%s%s%c",i?"  ":"",rank[c%13],suit[c/13]);
        if(n<0 || (size_t)n>=sizeof b-off)break;
        off+=(size_t)n;
    }
    lv_label_set_text(l,b);
}
static void refresh(void){
    char b[40];
    int playing=game.result==BJ_PLAY;
    if(playing)lv_label_set_text(dealer_score,"Dealer");
    else {snprintf(b,sizeof b,"Dealer | %d",bj_value(&game.dealer));lv_label_set_text(dealer_score,b);}
    snprintf(b,sizeof b,"You | %d",bj_value(&game.player));lv_label_set_text(player_score,b);
    cards(dealer_cards,&game.dealer,playing);cards(player_cards,&game.player,0);
    lv_label_set_text(result,playing?"Hit or stand":game.result==BJ_PUSH?"Push":game.result==BJ_WIN?
        "You win":bj_value(&game.player)>21?"Bust - dealer wins":"Dealer wins");
    lv_obj_set_style_text_color(result,game.result==BJ_WIN?TC(ACCENT_PRIMARY):
        game.result==BJ_LOSS?TC(STATUS_DANGER_STRONG):TC(TEXT_PRIMARY),0);
    if(playing){lv_obj_clear_state(hit,LV_STATE_DISABLED);lv_obj_clear_state(stand,LV_STATE_DISABLED);lv_obj_add_state(deal,LV_STATE_DISABLED);}
    else{lv_obj_add_state(hit,LV_STATE_DISABLED);lv_obj_add_state(stand,LV_STATE_DISABLED);lv_obj_clear_state(deal,LV_STATE_DISABLED);}
}
static void new_round(void){
    uint8_t deck[52];
    if(!seed)seed=(uint32_t)time(NULL)^lv_tick_get();
    bj_shuffle(deck,&seed);bj_deal(&game,deck);started=1;refresh();
}
static void action(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    intptr_t op=(intptr_t)lv_event_get_user_data(e);
    if(op==2){if(game.result!=BJ_PLAY)new_round();return;}
    if(op==0)bj_hit(&game);else bj_stand(&game);
    refresh();
}
static lv_obj_t *button(lv_obj_t *root,int x,int y,int w,const char *name,int op){
    lv_obj_t *b=lv_button_create(root);lv_obj_remove_style_all(b);kit_button(b);
    lv_obj_set_pos(b,x,y);lv_obj_set_size(b,w,44);
    lv_obj_set_style_radius(b,12,0);
    lv_obj_set_style_bg_color(b,TC(SURFACE_RAISED),0);lv_obj_set_style_bg_opa(b,LV_OPA_COVER,0);
    lv_obj_set_style_bg_color(b,TC(SURFACE_PRESSED),LV_STATE_PRESSED);
    lv_obj_set_style_opa(b,LV_OPA_40,LV_STATE_DISABLED);
    lv_obj_t *l=lv_label_create(b);lv_label_set_text(l,name);lv_obj_center(l);
    lv_obj_set_style_text_font(l,TF(UI_16),0);lv_obj_set_style_text_color(l,TC(TEXT_PRIMARY),0);
    ui_on(b,action,LV_EVENT_CLICKED,(void*)(intptr_t)op,"blackjack.action",UI_CORE);return b;
}
void blackjack_create(lv_obj_t *root){
    lv_obj_set_style_bg_color(root,TC(CANVAS),0);lv_obj_set_style_bg_opa(root,LV_OPA_COVER,0);
    ui_header(root,"Blackjack");
    dealer_score=label(root,77,216,"Dealer",0);
    dealer_cards=label(root,98,234,"",1);
    player_score=label(root,148,240,"You",0);
    player_cards=label(root,169,246,"",1);
    result=label(root,219,250,"",0);
    hit=button(root,65,244,110,"Hit",0);stand=button(root,185,244,110,"Stand",1);
    deal=button(root,115,294,130,"New hand",2);
}
void blackjack_open(void){
    if(!started)new_round();
    screen_show(SCR_BLACKJACK);
}
