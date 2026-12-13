/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "screens.h"
#include "theme.h"
#include "theme_kit.h"
#include "blackjack_game.h"
#include "blackjack_suits.h"
#include <stdio.h>
#include <time.h>

static lv_obj_t *dealer_score,*dealer_cards,*player_score,*player_cards,*second_score,*second_cards,*result,*hit,*stand,*split,*deal;
static lv_obj_t *bj_body;
static bj_game game;
static uint32_t seed;
static int started;
/* Body text may share a font with the theme header. Explicitly preserve
 * its role and fit its height to the compact score rows. */
static const lv_font_t *score_font(void){
    const lv_font_t *f=TF(UI_14);
    return lv_font_get_line_height(f)<=20?f:theme_font_fixed(THEME_FONT_UI_12);
}
static lv_obj_t *label(lv_obj_t *root,int y,int w,const char *s,int large){
    lv_obj_t *l=lv_label_create(root);lv_label_set_text(l,s);
    lv_obj_set_width(l,w);lv_obj_align(l,LV_ALIGN_TOP_MID,0,y);
    lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(l,large?TF(UI_16):score_font(),0);kit_keep(l);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_set_style_text_color(l,TC(TEXT_PRIMARY),0);return l;
}
/* The rank stays in the active theme font; only the suit is a dedicated
 * compact glyph. Spans allow red hearts/diamonds without coloring the rank. */
static lv_obj_t *card_row(lv_obj_t *root,int y,int w){
    lv_obj_t *g=lv_spangroup_create(root);lv_obj_remove_style_all(g);kit_keep(g);
    lv_obj_set_size(g,w,26);lv_obj_align(g,LV_ALIGN_TOP_MID,0,y);
    lv_obj_clear_flag(g,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    lv_spangroup_set_mode(g,LV_SPAN_MODE_FIXED);
    lv_spangroup_set_align(g,LV_TEXT_ALIGN_CENTER);
    lv_spangroup_set_overflow(g,LV_SPAN_OVERFLOW_ELLIPSIS);
    return g;
}
static void card_span(lv_obj_t *g,const char *text,const lv_font_t *font,lv_color_t color){
    lv_span_t *s=lv_spangroup_new_span(g);if(!s)return;
    lv_span_set_text_static(s,text);
    lv_style_set_text_font(lv_span_get_style(s),font);
    lv_style_set_text_color(lv_span_get_style(s),color);
}
static void cards(lv_obj_t *g,const bj_hand *h,int hide){
    static const char *rank[]={"A","2","3","4","5","6","7","8","9","10","J","Q","K"};
    static const char *spaced[]={" A"," 2"," 3"," 4"," 5"," 6"," 7"," 8"," 9"," 10"," J"," Q"," K"};
    static const char *suit[]={"\xE2\x99\xA0","\xE2\x99\xA5","\xE2\x99\xA6","\xE2\x99\xA3"};
    const lv_font_t *face=h->n>9?TF(UI_12):h->n>7?TF(UI_14):TF(UI_16);
    if(lv_font_get_line_height(face)>26)face=theme_font_fixed(THEME_FONT_UI_14);
    while(lv_spangroup_get_span_count(g))lv_spangroup_delete_span(g,lv_spangroup_get_child(g,0));
    for(unsigned i=0;i<h->n;i++){
        unsigned c=h->card[i];if(c>=52)continue;
        if(i==1 && hide){card_span(g," [?]",face,TC(TEXT_MUTED));continue;}
        card_span(g,i?spaced[c%13]:rank[c%13],face,TC(TEXT_PRIMARY));
        card_span(g,suit[c/13],&bj_suit_font,c/13==1 || c/13==2?TC(STATUS_DANGER_STRONG):TC(TEXT_PRIMARY));
    }
    lv_spangroup_refr_mode(g);lv_obj_invalidate(g);
}
static const char *outcome(int r){return r==BJ_WIN?"Win":r==BJ_LOSS?"Loss":r==BJ_PUSH?"Push":"";}
static void enabled(lv_obj_t *b,int on){if(on)lv_obj_clear_state(b,LV_STATE_DISABLED);else lv_obj_add_state(b,LV_STATE_DISABLED);}
static void hand(lv_obj_t *score,lv_obj_t *row,const bj_hand *h,int i,int playing){
    char b[64];int active=playing && game.active==i;
    snprintf(b,sizeof b,"%s%s | %d%s%s",active?"> ":"",game.hands==1?"You":i?"Hand 2":"Hand 1",bj_value(h),
        playing?(game.done[i]?(bj_value(h)>21?" | Bust":bj_value(h)==21?" | 21":" | Done"):""):" | ",playing?"":outcome(game.hand_result[i]));
    lv_label_set_text(score,b);
    /* Suit red is independent of the accent. A neutral score, explicit > and
     * text underline identify the active hand even if both reds are equal. */
    lv_obj_set_style_text_color(score,TC(TEXT_PRIMARY),0);
    lv_obj_set_style_text_decor(score,active?LV_TEXT_DECOR_UNDERLINE:LV_TEXT_DECOR_NONE,0);
    cards(row,h,0);
}
static void refresh(void){
    char b[40];int playing=game.result==BJ_PLAY;
    if(playing)lv_label_set_text(dealer_score,"Dealer");
    else {snprintf(b,sizeof b,"Dealer | %d",bj_value(&game.dealer));lv_label_set_text(dealer_score,b);}
    cards(dealer_cards,&game.dealer,playing);
    hand(player_score,player_cards,&game.player,0,playing);
    if(game.hands==2){
        lv_obj_clear_flag(second_score,LV_OBJ_FLAG_HIDDEN);lv_obj_clear_flag(second_cards,LV_OBJ_FLAG_HIDDEN);
        hand(second_score,second_cards,&game.second,1,playing);
    }else{
        lv_obj_add_flag(second_score,LV_OBJ_FLAG_HIDDEN);lv_obj_add_flag(second_cards,LV_OBJ_FLAG_HIDDEN);
        while(lv_spangroup_get_span_count(second_cards))lv_spangroup_delete_span(second_cards,lv_spangroup_get_child(second_cards,0));
    }
    lv_label_set_text(result,playing?game.hands==2?(game.active?"Play hand 2":"Play hand 1"):"Hit, stand or split":
        game.result==BJ_MIXED?"Round complete":game.result==BJ_PUSH?"Push":game.result==BJ_WIN?"You win":"Dealer wins");
    /* Never use the accent to mean win: a red theme is not a loss. */
    lv_obj_set_style_text_color(result,TC(TEXT_PRIMARY),0);
    enabled(hit,playing);enabled(stand,playing);enabled(split,bj_can_split(&game));enabled(deal,!playing);
}
static void new_round(void){
    uint8_t deck[52];if(!seed)seed=(uint32_t)time(NULL)^lv_tick_get();
    bj_shuffle(deck,&seed);bj_deal(&game,deck);started=1;refresh();
}
static void action(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    intptr_t op=(intptr_t)lv_event_get_user_data(e);
    if(op==2){if(game.result!=BJ_PLAY)new_round();return;}
    if(op==0)bj_hit(&game);else if(op==1)bj_stand(&game);else bj_split(&game);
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
    /* Keep the button label from being mistaken for a page title. */
    lv_point_t sz;lv_text_get_size(&sz,name,TF(UI_16),1,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
    if(sz.x>w-8)lv_obj_set_style_text_font(l,theme_font_fixed(THEME_FONT_UI_14),0);
    kit_keep(l);
    ui_on(b,action,LV_EVENT_CLICKED,(void*)(intptr_t)op,"blackjack.action",UI_CORE);return b;
}
void blackjack_create(lv_obj_t *root){
    lv_obj_set_style_bg_color(root,TC(CANVAS),0);lv_obj_set_style_bg_opa(root,LV_OPA_COVER,0);
    ui_header(root,"Blackjack");
    /* Header fitting can consume extra space (e.g. Bauhaus). The shared
     * header fitter shrinks this vertical viewport instead of pushing the
     * action buttons outside the 360px glass. No timers or extra framebuffer. */
    bj_body=lv_obj_create(root);lv_obj_remove_style_all(bj_body);kit_keep(bj_body);
    lv_obj_set_pos(bj_body,30,72);lv_obj_set_size(bj_body,300,264);
    lv_obj_set_scroll_dir(bj_body,LV_DIR_VER);lv_obj_add_flag(bj_body,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(bj_body,LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_pad_bottom(bj_body,16,0);
    dealer_score=label(bj_body,0,216,"Dealer",0);dealer_cards=card_row(bj_body,20,234);
    player_score=label(bj_body,48,240,"You",0);player_cards=card_row(bj_body,68,246);
    second_score=label(bj_body,96,240,"",0);second_cards=card_row(bj_body,116,246);
    result=label(bj_body,144,250,"",0);
    hit=button(bj_body,28,167,78,"Hit",0);stand=button(bj_body,111,167,78,"Stand",1);
    split=button(bj_body,194,167,78,"Split",3);deal=button(bj_body,85,219,130,"New hand",2);
}
lv_obj_t *blackjack_scroller(void){return bj_body;}
void blackjack_open(void){if(!started)new_round();else refresh();screen_show(SCR_BLACKJACK);}
