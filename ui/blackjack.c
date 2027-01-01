/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "screens.h"
#include "theme.h"
#include "theme_kit.h"
#include "config.h"
#include "blackjack_game.h"
#include "blackjack_suits.h"
#include <stdio.h>
#include <time.h>

/* Fixed, semantic table palette lives in theme.c, alongside QR colours. */
#define INK BJ_COLOR_INK
#define MUTED BJ_COLOR_MUTED
#define GOLD BJ_COLOR_GOLD
#define GREEN BJ_COLOR_GREEN
#define MINT BJ_COLOR_MINT
#define RED BJ_COLOR_RED
#define ROSE BJ_COLOR_ROSE
#define PANEL BJ_COLOR_PANEL
static lv_obj_t *bj_body,*balance,*dealer_score,*dealer_cards,*player_score,*player_cards;
static lv_obj_t *second_score,*second_cards,*bet,*deal,*deal_text,*hit,*stand,*split,*dbl;
static lv_obj_t *dealer_label,*bet_fill,*highscore,*bet_prompt,*bet_amount,*side_play[2],*side_bet[2];
static lv_obj_t *hit_arc,*stand_arc,*media_title,*media_artist,*media_cover,*media_fallback,*media_progress,*media_pp;
static bj_game game;
static bj_points points;
static uint32_t seed;
enum { BJ_UI_BET, BJ_UI_PLAY, BJ_UI_RESULT };
static int phase, selected_bet=BJ_BET, saved_best;
static int started,media_play=-1,media_pos=-1,media_dirty=1;
static const lv_font_t *font(theme_font_role_t id){return theme_blackjack_font(id);}
static lv_obj_t *box(lv_obj_t *p,int x,int y,int w,int h,theme_blackjack_role_t color,int radius){
    lv_obj_t *o=lv_obj_create(p);lv_obj_remove_style_all(o);
    lv_obj_set_pos(o,x,y);lv_obj_set_size(o,w,h);
    lv_obj_set_style_bg_color(o,theme_blackjack_color(color),0);lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);
    lv_obj_set_style_radius(o,radius,0);
    lv_obj_clear_flag(o,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    return o;
}
static lv_obj_t *label(lv_obj_t *p,int x,int y,int w,const char *s,const lv_font_t *f,theme_blackjack_role_t color,int align){
    lv_obj_t *l=lv_label_create(p);
    lv_obj_set_pos(l,x,y);lv_obj_set_width(l,w);lv_obj_set_height(l,LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(l,f,0);lv_obj_set_style_text_color(l,theme_blackjack_color(color),0);
    lv_obj_set_style_text_align(l,align,0);lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);
    lv_label_set_text(l,s);lv_obj_clear_flag(l,LV_OBJ_FLAG_CLICKABLE);return l;
}
static lv_obj_t *center(lv_obj_t *p,int x,int y,int w,const char *s,theme_font_role_t f,theme_blackjack_role_t c){
    return label(p,x,y,w,s,font(f),c,LV_TEXT_ALIGN_CENTER);
}
/* Use actual parent geometry and the font's content height, not y offsets.
 * This also sticks to the centre when DEAL changes size on result screens. */
static void caption_center(lv_obj_t *l,int width){
    lv_obj_set_width(l,width);
    lv_obj_center(l);
}
static lv_obj_t *caption(lv_obj_t *p,int width,const char *text,theme_font_role_t f,theme_blackjack_role_t color){
    lv_obj_t *l=center(p,0,0,width,text,f,color);
    caption_center(l,width);return l;
}
static void score_height(lv_obj_t *l,int height,const lv_font_t *f){
    lv_obj_set_style_text_font(l,f,0);
    lv_obj_set_height(l,height);
    int pad=(height-f->line_height)/2;
    lv_obj_set_style_pad_top(l,pad>0?pad:0,0);
}
static void set_text(lv_obj_t *l,const char *s){if(strcmp(lv_label_get_text(l),s))lv_label_set_text(l,s);}
static void bj_set_visible(lv_obj_t *o,int on){if(on)lv_obj_clear_flag(o,LV_OBJ_FLAG_HIDDEN);else lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN);}
static void enabled(lv_obj_t *o,int on){if(on)lv_obj_clear_state(o,LV_STATE_DISABLED);else lv_obj_add_state(o,LV_STATE_DISABLED);}
static lv_obj_t *button(lv_obj_t *p,int x,int y,int w,int h,theme_blackjack_role_t color,int transparent){
    lv_obj_t *b=lv_button_create(p);lv_obj_remove_style_all(b);lv_obj_set_pos(b,x,y);lv_obj_set_size(b,w,h);
    lv_obj_set_style_radius(b,h/2,0);lv_obj_set_style_bg_color(b,theme_blackjack_color(color),0);
    lv_obj_set_style_bg_opa(b,transparent?LV_OPA_TRANSP:LV_OPA_COVER,0);
    lv_obj_set_style_bg_opa(b,transparent?LV_OPA_TRANSP:LV_OPA_70,LV_STATE_PRESSED);
    lv_obj_set_style_opa(b,LV_OPA_40,LV_STATE_DISABLED);lv_obj_clear_flag(b,LV_OBJ_FLAG_SCROLLABLE);return b;
}
static const char *outcome(int r){return r==BJ_WIN?"WIN":r==BJ_LOSS?"LOSS":r==BJ_PUSH?"PUSH":"COMPLETE";}
static void cards(lv_obj_t *row,const bj_hand *h,int hide,int narrow){
    static const char *rank[]={"A","2","3","4","5","6","7","8","9","10","J","Q","K"};
    static const char *suit[]={"\xE2\x99\xA0","\xE2\x99\xA5","\xE2\x99\xA6","\xE2\x99\xA3"};
    lv_obj_clean(row);
    int rw=narrow?110:228, n=h->n;
    if(!n)return;
    int compact=narrow||n>4,cw=compact?(narrow?16:20):44,ch=compact?26:55;
    int cols=compact?rw/(cw+2):n, gap=compact?2:5;
    for(int i=0;i<n;i++){
        int line=i/cols,first=line*cols,num=n-first;
        if(num>cols)num=cols;
        int x=(rw-(num*cw+(num-1)*gap))/2+(i-first)*(cw+gap);
        lv_obj_t *c=box(row,x,line*(ch+1)+(compact?0:2),cw,ch,i==1&&hide?BJ_COLOR_CARD_BACK:BJ_COLOR_CARD_FACE,compact?4:6);
        if(i==1&&hide){
            lv_obj_set_style_border_width(c,1,0);lv_obj_set_style_border_color(c,theme_blackjack_color(BJ_COLOR_CARD_BORDER),0);
            if(!compact){lv_obj_t *in=box(c,3,3,cw-6,ch-6,BJ_COLOR_CARD_BACK,4);lv_obj_set_style_border_width(in,1,0);lv_obj_set_style_border_color(in,theme_blackjack_color(BJ_COLOR_CARD_INSET),0);}
            lv_obj_t *l=label(c,0,0,cw,suit[0],compact?&bj_suit_compact_font:&bj_suit_large_font,BJ_COLOR_CARD_MARK,LV_TEXT_ALIGN_CENTER);lv_obj_center(l);
        }else{
            unsigned v=h->card[i];if(v>=52)continue;
            theme_blackjack_role_t ink=(v/13==1||v/13==2)?BJ_COLOR_CARD_RED:BJ_COLOR_CARD_BLACK;
            label(c,compact?0:5,compact?0:2,cw-(compact?0:7),rank[v%13],font(compact?THEME_FONT_UI_10:THEME_FONT_UI_16),ink,compact?LV_TEXT_ALIGN_CENTER:LV_TEXT_ALIGN_LEFT);
            label(c,0,compact?10:23,cw,suit[v/13],compact?&bj_suit_compact_font:&bj_suit_large_font,ink,LV_TEXT_ALIGN_CENTER);
        }
        if(!compact&&n==2&&!narrow){
            lv_obj_set_style_transform_pivot_x(c,cw/2,0);lv_obj_set_style_transform_pivot_y(c,ch/2,0);
            lv_obj_set_style_transform_rotation(c,i?45:-45,0);
        }
    }
}
static void active_score(lv_obj_t *l,const bj_hand *h,int i){
    char s[40];int active=game.result==BJ_PLAY&&game.active==i;
    if(game.hands==1)snprintf(s,sizeof s,"%d",bj_value(h));
    else snprintf(s,sizeof s,"%s%d %s",active?"> ":"",bj_value(h),game.result==BJ_PLAY?(game.done[i]?"DONE":""):outcome(game.hand_result[i]));
    set_text(l,s);
    lv_obj_set_style_text_color(l,theme_blackjack_color(active?MINT:game.result!=BJ_PLAY&&game.hand_result[i]==BJ_WIN?MINT:game.result!=BJ_PLAY&&game.hand_result[i]==BJ_LOSS?ROSE:INK),0);
}
static void format_chips(char *s,size_t n,int amount,int compact){
    if(compact&&amount>=1000000)snprintf(s,n,"%d.%dM",amount/1000000,(amount/100000)%10);
    else if(compact&&amount>=100000)snprintf(s,n,"%dk",amount/1000);
    else if(amount>=1000000)snprintf(s,n,"%d,%03d,%03d",amount/1000000,(amount/1000)%1000,amount%1000);
    else if(amount>=1000)snprintf(s,n,"%d,%03d",amount/1000,amount%1000);
    else snprintf(s,n,"%d",amount);
}
static void refresh(void){
    char s[48];int betting=phase==BJ_UI_BET;
    if(!betting&&game.result!=BJ_PLAY){
        bj_points_settle(&points,&game);phase=BJ_UI_RESULT;
        if(points.best>saved_best && cfg_set_int("blackjack_best",points.best)==0)saved_best=points.best;
    }
    int playing=phase==BJ_UI_PLAY;
    format_chips(s,sizeof s,points.points,0);
    lv_obj_set_style_text_font(balance,font(strlen(s)>10?THEME_FONT_UI_16:strlen(s)>7?THEME_FONT_UI_18:THEME_FONT_UI_24),0);set_text(balance,s);
    format_chips(s,sizeof s,points.best,1);set_text(highscore,s);
    bj_set_visible(dealer_label,!betting);bj_set_visible(dealer_cards,!betting);bj_set_visible(dealer_score,!betting);
    bj_set_visible(player_cards,!betting);bj_set_visible(player_score,!betting);
    bj_set_visible(bet_prompt,betting);bj_set_visible(bet_amount,betting);bj_set_visible(bet_fill,playing);
    bj_set_visible(bet,playing);bj_set_visible(deal,!playing);
    bj_set_visible(dbl,!betting);bj_set_visible(split,!betting);
    for(int i=0;i<2;i++){bj_set_visible(side_play[i],!betting);bj_set_visible(side_bet[i],betting);}
    lv_obj_set_style_arc_color(hit_arc,theme_blackjack_color(betting?RED:GREEN),LV_PART_MAIN);
    lv_obj_set_style_arc_color(stand_arc,theme_blackjack_color(betting?GREEN:RED),LV_PART_MAIN);
    if(betting){
        selected_bet=bj_bet_clamp(&points,selected_bet);
        format_chips(s,sizeof s,selected_bet,0);
        lv_obj_set_style_text_font(bet_amount,font(strlen(s)>9?THEME_FONT_UI_18:strlen(s)>6?THEME_FONT_UI_24:THEME_FONT_UI_32),0);set_text(bet_amount,s);
        lv_obj_set_pos(deal,108,188);lv_obj_set_size(deal,144,42);
        lv_obj_set_style_text_font(deal_text,font(THEME_FONT_UI_14),0);set_text(deal_text,"DEAL");caption_center(deal_text,136);
        lv_obj_set_style_bg_color(deal,theme_blackjack_color(GREEN),0);enabled(deal,selected_bet>0);
        bj_set_visible(second_cards,0);bj_set_visible(second_score,0);
        int minus=selected_bet>bj_bet_clamp(&points,BJ_BET),plus=selected_bet<points.points;
        enabled(hit,minus);enabled(stand,plus);
        lv_obj_set_style_opa(hit_arc,minus?LV_OPA_COVER:LV_OPA_40,0);
        lv_obj_set_style_opa(stand_arc,plus?LV_OPA_COVER:LV_OPA_40,0);
        return;
    }
    snprintf(s,sizeof s,"%d",playing?bj_rank_value(game.dealer.card[0])==1?11:bj_rank_value(game.dealer.card[0]):bj_value(&game.dealer));
    set_text(dealer_score,s);cards(dealer_cards,&game.dealer,playing,0);
    int two=game.hands==2;
    lv_obj_set_pos(player_cards,two?67:66,178);lv_obj_set_width(player_cards,two?110:228);
    lv_obj_set_pos(player_score,two?67:158,two?233:241);lv_obj_set_width(player_score,two?110:44);
    score_height(player_score,two?16:25,font(two?THEME_FONT_UI_12:THEME_FONT_UI_18));
    cards(player_cards,&game.player,0,two);active_score(player_score,&game.player,0);
    bj_set_visible(second_cards,two);bj_set_visible(second_score,two);
    lv_obj_set_pos(dbl,71,two?251:241);lv_obj_set_pos(split,211,two?251:241);
    if(two){cards(second_cards,&game.second,0,1);active_score(second_score,&game.second,1);}
    else lv_obj_clean(second_cards);
    if(playing){snprintf(s,sizeof s,"BET %d",points.stake[0]+points.stake[1]);set_text(bet,s);}
    else {
        snprintf(s,sizeof s,"%s · %s",outcome(game.result),points.points==0?"RESTART":"NEXT");
        set_text(deal_text,s);lv_obj_set_pos(deal,107,148);lv_obj_set_size(deal,146,24);
        lv_obj_set_style_text_font(deal_text,font(THEME_FONT_UI_12),0);caption_center(deal_text,138);
        lv_obj_set_style_bg_color(deal,theme_blackjack_color(PANEL),0);enabled(deal,1);
    }
    bj_set_visible(bet,playing);bj_set_visible(deal,!playing);
    enabled(hit,playing);enabled(stand,playing);
    enabled(split,bj_can_split(&game)&&points.points>=points.stake[0]);
    enabled(dbl,bj_can_double(&game)&&points.points>=points.stake[game.active]);
    lv_obj_set_style_opa(hit_arc,playing?LV_OPA_COVER:LV_OPA_40,0);
    lv_obj_set_style_opa(stand_arc,playing?LV_OPA_COVER:LV_OPA_40,0);
}
static void new_round(void){
    uint8_t deck[52];
    if(phase!=BJ_UI_BET || !bj_points_deal(&points,selected_bet))return;
    if(!seed)seed=(uint32_t)time(NULL)^lv_tick_get();
    bj_shuffle(deck,&seed);bj_deal(&game,deck);phase=BJ_UI_PLAY;refresh();
}
static void action(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    intptr_t op=(intptr_t)lv_event_get_user_data(e);
    if(phase==BJ_UI_BET){
        if(op==0||op==1){selected_bet=bj_bet_adjust(&points,selected_bet,op==1);refresh();}
        else if(op==2)new_round();
        return;
    }
    if(phase==BJ_UI_RESULT){
        if(op==2){
            if(points.points==0){bj_points_restart(&points);selected_bet=BJ_BET;}
            phase=BJ_UI_BET;refresh();
        }
        return;
    }
    if(game.result!=BJ_PLAY)return;
    if(op==0)bj_hit(&game);else if(op==1)bj_stand(&game);
    else if(op==3)bj_points_split(&points,&game);else if(op==4)bj_points_double(&points,&game);
    refresh();
}
static lv_obj_t *pill(int x,int y,int w,const char *s,int op){
    lv_obj_t *b=button(bj_body,x,y,w,25,BJ_COLOR_BUTTON,0);
    caption(b,w-8,s,THEME_FONT_UI_12,INK);
    ui_on(b,action,LV_EVENT_CLICKED,(void*)(intptr_t)op,"blackjack.action",UI_CORE);return b;
}
/* Static round-ended arcs. Hit-testing is confined to their own side of the
 * glass; decorative arcs never receive focus or react to dragging. */
/* Glyph centres and tangent angles on the 157.5 px arc centreline.
 * Angles are LVGL tenths of a degree. Both words have one reading direction:
 * HIT top-to-bottom, STAND bottom-to-top. Icons have their own clear space. */
typedef struct { int16_t x,y,angle; } bj_arc_glyph;
static const bj_arc_glyph hit_glyphs[]={{23,178,907},{23,192,856},{25,206,805}};
static const bj_arc_glyph stand_glyphs[]={{333,219,-757},{336,204,-812},{337,189,-867},{337,174,-922},{336,159,-977}};
static lv_obj_t *side(int right,lv_obj_t **arc){
    *arc=lv_arc_create(bj_body);lv_obj_remove_style_all(*arc);lv_obj_set_pos(*arc,8,8);lv_obj_set_size(*arc,344,344);
    lv_arc_set_rotation(*arc,right?332:152);lv_arc_set_bg_angles(*arc,0,56);
    lv_obj_set_style_arc_width(*arc,29,LV_PART_MAIN);lv_obj_set_style_arc_color(*arc,theme_blackjack_color(right?RED:GREEN),LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(*arc,1,LV_PART_MAIN);lv_obj_set_style_arc_opa(*arc,LV_OPA_COVER,LV_PART_MAIN);
    lv_obj_set_style_arc_opa(*arc,LV_OPA_TRANSP,LV_PART_INDICATOR);
    lv_obj_clear_flag(*arc,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
    int bx=right?304:4,by=102;
    lv_obj_t *b=button(bj_body,bx,by,52,156,0,1);
    lv_obj_t *face=side_play[right]=box(b,0,0,52,156,0,0);
    lv_obj_set_style_bg_opa(face,LV_OPA_TRANSP,0);
    const char *word=right?"STAND":"HIT";
    const bj_arc_glyph *path=right?stand_glyphs:hit_glyphs;
    const lv_font_t *f=font(THEME_FONT_UI_14);
    const int h=f->line_height,w=18;
    for(int i=0;i<(right?5:3);i++){
        char s[2]={word[i],0};
        lv_obj_t *l=label(face,path[i].x-bx-w/2,path[i].y-by-h/2,w,s,f,right?ROSE:MINT,LV_TEXT_ALIGN_CENTER);
        lv_obj_set_height(l,h);
        lv_obj_set_style_transform_pivot_x(l,w/2,0);lv_obj_set_style_transform_pivot_y(l,h/2,0);
        lv_obj_set_style_transform_rotation(l,path[i].angle,0);
    }
    if(right){
        lv_obj_t *icon=box(face,331-bx-6,136-by-6,12,12,ROSE,3);
        lv_obj_set_style_transform_pivot_x(icon,6,0);lv_obj_set_style_transform_pivot_y(icon,6,0);
        lv_obj_set_style_transform_rotation(icon,-160,0);
    }else{
        lv_obj_t *icon=box(face,25-bx-8,151-by-8,16,16,0,0);
        lv_obj_set_style_bg_opa(icon,LV_OPA_TRANSP,0);
        box(icon,0,6,16,4,MINT,2);box(icon,6,0,4,16,MINT,2);
        lv_obj_set_style_transform_pivot_x(icon,8,0);lv_obj_set_style_transform_pivot_y(icon,8,0);
        lv_obj_set_style_transform_rotation(icon,106,0);
    }
    lv_obj_t *bet_side=side_bet[right]=box(b,0,0,52,156,0,0);
    lv_obj_set_style_bg_opa(bet_side,LV_OPA_TRANSP,0);
    int x=right?34:18;
    box(bet_side,x-9,76,18,4,right?MINT:ROSE,2);
    if(right)box(bet_side,x-2,69,4,18,MINT,2);
    ui_on(b,action,LV_EVENT_CLICKED,(void*)(intptr_t)right,"blackjack.action",UI_CORE);
    return b;
}
static void back_cb(lv_event_t *e){(void)e;screen_back();}
static void stats_cb(lv_event_t *e){
    (void)e;char s[128];snprintf(s,sizeof s,"Best %d · %d wins / %d losses / %d pushes",points.best,points.wins,points.losses,points.pushes);ui_toast(s);
}
static void transport(lv_event_t *e){
    const char *cmd=lv_event_get_user_data(e);
    if(ui_transport_command(cmd)>=0&&!strcmp(cmd,"0201000C0000")){
        media_play=ui_pp_icon_playing(ui_transport_playing());ui_pp_glyph(media_pp,media_play);
    }
}
static lv_obj_t *transport_button(int x,const char *glyph,const char *cmd,const char *id){
    lv_obj_t *b=button(bj_body,x,289,30,34,0,1);
    lv_obj_t *l=caption(b,30,glyph,THEME_FONT_UI_18,INK);
    ui_on(b,transport,LV_EVENT_CLICKED,(void*)cmd,id,UI_CORE);return l;
}
/* Straight 2px progress bar; the circular player background stays intact.
 * Only the filled width changes when playback progresses. */
static void progress_set(int pos){
    bj_set_visible(media_progress,pos>0);
    if(pos>0)lv_obj_set_width(media_progress,pos);
}
void blackjack_media_art(void){media_dirty=1;}
void blackjack_media_update(const track_state_t *st,int playing,int progress){
    if(!media_title)return;
    set_text(media_title,st->have_track?ipc_display_title(st):"No track");
    set_text(media_artist,st->have_track?st->artist:"");
    playing=ui_pp_icon_playing(playing);
    if(media_play!=playing){media_play=playing;ui_pp_glyph(media_pp,playing);}
    int pos=st->have_track?progress:0;if(pos<0)pos=0;if(pos>1000)pos=1000;
    pos=pos*202/1000;
    if(media_pos!=pos){media_pos=pos;progress_set(pos);}
    if(media_dirty){
        media_dirty=0;
        /* LVGL's streaming BMP decoder cannot transform the file thumb.
         * Reuse the current RAM cover, or centre-crop the native 42px BMP. */
        const lv_image_dsc_t *ram=st->have_track?ui_current_cover_dsc():NULL;
        const void *src=ram?(const void *)ram:st->have_track?ui_current_thumb_src():NULL;
        if(src){
            lv_image_set_src(media_cover,src);
            lv_image_set_scale(media_cover,ram?(36*256+ram->header.w-1)/ram->header.w:256);
            lv_obj_center(media_cover);
            lv_obj_invalidate(media_cover);
        }
        bj_set_visible(media_cover,src!=NULL);bj_set_visible(media_fallback,src==NULL);
    }
}
void blackjack_create(lv_obj_t *root){
    bj_body=box(root,0,0,360,360,BJ_COLOR_CANVAS,0);kit_isolate(bj_body);
    hit=side(0,&hit_arc);stand=side(1,&stand_arc);
    center(bj_body,100,17,160,"B L A C K J A C K",THEME_FONT_UI_10,MUTED);
    balance=center(bj_body,105,31,150,"1,000",THEME_FONT_UI_24,GOLD);
    lv_obj_t *b=button(bj_body,48,48,41,38,0,1);
    caption(b,41,LV_SYMBOL_LEFT,THEME_FONT_UI_18,MUTED);
    ui_on(b,back_cb,LV_EVENT_CLICKED,NULL,"blackjack.back",UI_CORE);
    b=button(bj_body,258,48,64,46,0,1);
    box(b,23,12,3,9,GOLD,2);box(b,30,6,3,15,GOLD,2);box(b,37,0,3,21,GOLD,2);
    highscore=center(b,0,26,64,"1,000",THEME_FONT_UI_12,GOLD);
    ui_on(b,stats_cb,LV_EVENT_CLICKED,NULL,"blackjack.stats",UI_CORE);
    dealer_label=center(bj_body,120,61,120,"D E A L E R",THEME_FONT_UI_10,MUTED);
    dealer_cards=box(bj_body,66,75,228,60,0,0);lv_obj_set_style_bg_opa(dealer_cards,LV_OPA_TRANSP,0);
    dealer_score=center(bj_body,150,134,60,"",THEME_FONT_UI_14,MUTED);
    for(int x=82;x<=278;x+=8)box(bj_body,x,159,3,1,BJ_COLOR_DIVIDER,0);
    bet_fill=box(bj_body,113,150,134,19,PANEL,10);
    bet=caption(bet_fill,126,"BET 50",THEME_FONT_UI_12,GOLD);
    bet_prompt=center(bj_body,102,82,156,"SET BET",THEME_FONT_UI_12,MUTED);
    bet_amount=center(bj_body,84,104,192,"50",THEME_FONT_UI_32,GOLD);
    deal=button(bj_body,107,148,146,24,PANEL,0);
    deal_text=caption(deal,138,"DEAL",THEME_FONT_UI_12,GOLD);
    ui_on(deal,action,LV_EVENT_CLICKED,(void*)2,"blackjack.action",UI_CORE);
    player_cards=box(bj_body,66,178,228,60,0,0);lv_obj_set_style_bg_opa(player_cards,LV_OPA_TRANSP,0);
    second_cards=box(bj_body,183,178,110,60,0,0);lv_obj_set_style_bg_opa(second_cards,LV_OPA_TRANSP,0);
    player_score=center(bj_body,158,242,44,"",THEME_FONT_UI_18,MINT);
    lv_obj_set_style_bg_color(player_score,theme_blackjack_color(GREEN),0);lv_obj_set_style_bg_opa(player_score,LV_OPA_COVER,0);lv_obj_set_style_radius(player_score,10,0);
    second_score=center(bj_body,183,233,110,"",THEME_FONT_UI_12,MINT);
    score_height(second_score,16,font(THEME_FONT_UI_12));
    dbl=pill(71,241,78,"DOUBLE",4);split=pill(211,241,78,"SPLIT",3);
    /* Split hands use the space above the two action pills; score labels move
     * up while split is active, keeping both action buttons reachable. */
    /* A clipped circle, not a floating rectangular card: the lower edge
     * exactly matches the 360px glass and spans to the bottom of the screen. */
    lv_obj_t *panel_clip=box(bj_body,0,276,360,84,0,0);
    lv_obj_set_style_bg_opa(panel_clip,LV_OPA_TRANSP,0);
    lv_obj_clear_flag(panel_clip,LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    box(panel_clip,0,-276,360,360,PANEL,LV_RADIUS_CIRCLE);
    box(bj_body,79,279,202,2,BJ_COLOR_PROGRESS_BG,1);
    media_progress=box(bj_body,79,279,1,2,BJ_COLOR_PROGRESS,1);bj_set_visible(media_progress,0);
    lv_obj_t *art=box(bj_body,88,288,36,36,BJ_COLOR_ART,5);lv_obj_set_style_clip_corner(art,1,0);
    media_fallback=caption(art,36,LV_SYMBOL_AUDIO,THEME_FONT_UI_18,GOLD);
    media_cover=lv_image_create(art);lv_obj_center(media_cover);
    bj_set_visible(media_cover,0);
    media_title=label(bj_body,131,289,67,"No track",font(THEME_FONT_USER_14),INK,LV_TEXT_ALIGN_LEFT);
    media_artist=label(bj_body,131,307,67,"",font(THEME_FONT_USER_14),MUTED,LV_TEXT_ALIGN_LEFT);
    transport_button(200,LV_SYMBOL_PREV,"0201000C0002","blackjack.prev");
    media_pp=transport_button(230,LV_SYMBOL_PLAY,"0201000C0000","blackjack.playpause");
    transport_button(260,LV_SYMBOL_NEXT,"0201000C0001","blackjack.next");
}
lv_obj_t *blackjack_scroller(void){return NULL;}
void blackjack_open(void){
    if(!started){
        bj_points_reset(&points);saved_best=cfg_get_int("blackjack_best",BJ_START_POINTS);
        if(saved_best>=BJ_START_POINTS&&saved_best<=BJ_MAX_POINTS)points.best=saved_best;
        else saved_best=BJ_START_POINTS;
        phase=BJ_UI_BET;started=1;
    }
    refresh();media_dirty=1;screen_show(SCR_BLACKJACK);
}
