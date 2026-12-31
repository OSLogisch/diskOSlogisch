/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "screens.h"
#include "theme.h"
#include "theme_kit.h"
#include "blackjack_game.h"
#include "blackjack_suits.h"
#include <stdio.h>
#include <time.h>

#define INK 0xf4f3ee
#define MUTED 0xa0a09e
#define GOLD 0xe4bd7d
#define GREEN 0x16382b
#define MINT 0xa4d9bd
#define RED 0x432529
#define ROSE 0xe6a9ad
#define PANEL 0x161616
static lv_obj_t *bj_body,*balance,*dealer_score,*dealer_cards,*player_score,*player_cards;
static lv_obj_t *second_score,*second_cards,*bet,*deal,*deal_text,*hit,*stand,*split,*dbl;
static lv_obj_t *hit_arc,*stand_arc,*media_title,*media_artist,*media_cover,*media_fallback,*media_progress,*media_pp;
static bj_game game;
static bj_points points;
static uint32_t seed;
static int started,media_play=-1,media_pos=-1,media_dirty=1;
static const lv_font_t *font(theme_font_role_t id){return theme_font_fixed(id);}
static lv_obj_t *box(lv_obj_t *p,int x,int y,int w,int h,unsigned color,int radius){
    lv_obj_t *o=lv_obj_create(p);lv_obj_remove_style_all(o);
    lv_obj_set_pos(o,x,y);lv_obj_set_size(o,w,h);
    lv_obj_set_style_bg_color(o,lv_color_hex(color),0);lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);
    lv_obj_set_style_radius(o,radius,0);
    lv_obj_clear_flag(o,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    return o;
}
static lv_obj_t *label(lv_obj_t *p,int x,int y,int w,const char *s,const lv_font_t *f,unsigned color,int align){
    lv_obj_t *l=lv_label_create(p);
    lv_obj_set_pos(l,x,y);lv_obj_set_width(l,w);lv_obj_set_height(l,LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(l,f,0);lv_obj_set_style_text_color(l,lv_color_hex(color),0);
    lv_obj_set_style_text_align(l,align,0);lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);
    lv_label_set_text(l,s);lv_obj_clear_flag(l,LV_OBJ_FLAG_CLICKABLE);return l;
}
static lv_obj_t *center(lv_obj_t *p,int x,int y,int w,const char *s,theme_font_role_t f,unsigned c){
    return label(p,x,y,w,s,font(f),c,LV_TEXT_ALIGN_CENTER);
}
static void set_text(lv_obj_t *l,const char *s){if(strcmp(lv_label_get_text(l),s))lv_label_set_text(l,s);}
static void visible(lv_obj_t *o,int on){if(on)lv_obj_clear_flag(o,LV_OBJ_FLAG_HIDDEN);else lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN);}
static void enabled(lv_obj_t *o,int on){if(on)lv_obj_clear_state(o,LV_STATE_DISABLED);else lv_obj_add_state(o,LV_STATE_DISABLED);}
static lv_obj_t *button(lv_obj_t *p,int x,int y,int w,int h,unsigned color,int transparent){
    lv_obj_t *b=lv_button_create(p);lv_obj_remove_style_all(b);lv_obj_set_pos(b,x,y);lv_obj_set_size(b,w,h);
    lv_obj_set_style_radius(b,h/2,0);lv_obj_set_style_bg_color(b,lv_color_hex(color),0);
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
        lv_obj_t *c=box(row,x,line*(ch+1)+(compact?0:2),cw,ch,i==1&&hide?0x172c24:0xf1f0e8,compact?4:6);
        if(i==1&&hide){
            lv_obj_set_style_border_width(c,1,0);lv_obj_set_style_border_color(c,lv_color_hex(0x597c68),0);
            if(!compact){lv_obj_t *in=box(c,3,3,cw-6,ch-6,0x172c24,4);lv_obj_set_style_border_width(in,1,0);lv_obj_set_style_border_color(in,lv_color_hex(0x395a49),0);}
            lv_obj_t *l=label(c,0,0,cw,suit[0],compact?&bj_suit_compact_font:&bj_suit_large_font,0x91b8a2,LV_TEXT_ALIGN_CENTER);lv_obj_center(l);
        }else{
            unsigned v=h->card[i];if(v>=52)continue;
            unsigned ink=(v/13==1||v/13==2)?0xb43c41:0x111110;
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
    lv_obj_set_style_text_color(l,lv_color_hex(active?MINT:game.result!=BJ_PLAY&&game.hand_result[i]==BJ_WIN?MINT:game.result!=BJ_PLAY&&game.hand_result[i]==BJ_LOSS?ROSE:INK),0);
}
static void refresh(void){
    char s[48];int playing=game.result==BJ_PLAY;
    bj_points_settle(&points,&game);
    if(points.points>=1000)snprintf(s,sizeof s,"%d,%03d",points.points/1000,points.points%1000);
    else snprintf(s,sizeof s,"%d",points.points);
    set_text(balance,s);
    snprintf(s,sizeof s,"%d",playing?bj_rank_value(game.dealer.card[0])==1?11:bj_rank_value(game.dealer.card[0]):bj_value(&game.dealer));
    set_text(dealer_score,s);cards(dealer_cards,&game.dealer,playing,0);
    int two=game.hands==2;
    lv_obj_set_pos(player_cards,two?67:66,178);lv_obj_set_width(player_cards,two?110:228);
    lv_obj_set_pos(player_score,two?67:158,two?233:242);lv_obj_set_width(player_score,two?110:44);
    lv_obj_set_style_text_font(player_score,font(two?THEME_FONT_UI_12:THEME_FONT_UI_18),0);
    cards(player_cards,&game.player,0,two);active_score(player_score,&game.player,0);
    visible(second_cards,two);visible(second_score,two);
    lv_obj_set_pos(dbl,71,two?251:241);lv_obj_set_pos(split,211,two?251:241);
    if(two){cards(second_cards,&game.second,0,1);active_score(second_score,&game.second,1);}
    else lv_obj_clean(second_cards);
    if(playing){snprintf(s,sizeof s,"BET %d",points.stake[0]+points.stake[1]);set_text(bet,s);}
    else {snprintf(s,sizeof s,"%s · %s",outcome(game.result),points.points<BJ_BET?"RESTART":"DEAL");set_text(deal_text,s);}
    visible(bet,playing);visible(deal,!playing);
    enabled(hit,playing);enabled(stand,playing);
    enabled(split,bj_can_split(&game)&&points.points>=BJ_BET);
    enabled(dbl,bj_can_double(&game)&&points.points>=points.stake[game.active]);
    lv_obj_set_style_opa(hit_arc,playing?LV_OPA_COVER:LV_OPA_40,0);
    lv_obj_set_style_opa(stand_arc,playing?LV_OPA_COVER:LV_OPA_40,0);
}
static void new_round(void){
    uint8_t deck[52];
    if(!started||points.points<BJ_BET)bj_points_reset(&points);
    if(!bj_points_deal(&points))return;
    if(!seed)seed=(uint32_t)time(NULL)^lv_tick_get();
    bj_shuffle(deck,&seed);bj_deal(&game,deck);started=1;refresh();
}
static void action(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    intptr_t op=(intptr_t)lv_event_get_user_data(e);
    if(op==2){if(game.result!=BJ_PLAY)new_round();return;}
    if(game.result!=BJ_PLAY)return;
    if(op==0)bj_hit(&game);else if(op==1)bj_stand(&game);
    else if(op==3)bj_points_split(&points,&game);else if(op==4)bj_points_double(&points,&game);
    refresh();
}
static lv_obj_t *pill(int x,int y,int w,const char *s,int op){
    lv_obj_t *b=button(bj_body,x,y,w,25,0x252525,0);
    center(b,0,4,w,s,THEME_FONT_UI_12,INK);
    ui_on(b,action,LV_EVENT_CLICKED,(void*)(intptr_t)op,"blackjack.action",UI_CORE);return b;
}
/* Static round-ended arcs. Hit-testing is confined to their own side of the
 * glass; decorative arcs never receive focus or react to dragging. */
static lv_obj_t *side(int right,lv_obj_t **arc){
    *arc=lv_arc_create(bj_body);lv_obj_remove_style_all(*arc);lv_obj_set_pos(*arc,8,8);lv_obj_set_size(*arc,344,344);
    lv_arc_set_rotation(*arc,right?332:152);lv_arc_set_bg_angles(*arc,0,56);
    lv_obj_set_style_arc_width(*arc,29,LV_PART_MAIN);lv_obj_set_style_arc_color(*arc,lv_color_hex(right?RED:GREEN),LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(*arc,1,LV_PART_MAIN);lv_obj_set_style_arc_opa(*arc,LV_OPA_COVER,LV_PART_MAIN);
    lv_obj_set_style_arc_opa(*arc,LV_OPA_TRANSP,LV_PART_INDICATOR);
    lv_obj_clear_flag(*arc,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *b=button(bj_body,right?304:4,102,52,156,0,1);
    const char *word=right?"STAND":"HIT";
    int n=right?5:3;
    for(int i=0;i<n;i++){
        char s[2]={word[i],0};int dy=right?48-i*12:0+i*14;
        if(right)dy+=31;else dy+=55;
        int dx=right?30:18;
        lv_obj_t *l=center(b,dx-9,dy,18,s,THEME_FONT_UI_12,right?ROSE:MINT);
        lv_obj_set_style_transform_pivot_x(l,9,0);lv_obj_set_style_transform_pivot_y(l,7,0);
        lv_obj_set_style_transform_rotation(l,(right?-900:900)+(right?(i-2)*30:(i-1)*40),0);
    }
    if(right)box(b,24,29,10,10,ROSE,3);
    else {box(b,16,33,13,3,MINT,1);box(b,21,28,3,13,MINT,1);}
    ui_on(b,action,LV_EVENT_CLICKED,(void*)(intptr_t)right,"blackjack.action",UI_CORE);
    return b;
}
static void back_cb(lv_event_t *e){(void)e;screen_back();}
static void stats_cb(lv_event_t *e){
    (void)e;char s[100];snprintf(s,sizeof s,"Blackjack · %d wins / %d losses / %d pushes",points.wins,points.losses,points.pushes);ui_toast(s);
}
static void transport(lv_event_t *e){
    const char *cmd=lv_event_get_user_data(e);
    if(ui_transport_command(cmd)>=0&&!strcmp(cmd,"0201000C0000")){
        media_play=ui_pp_icon_playing(ui_transport_playing());ui_pp_glyph(media_pp,media_play);
    }
}
static lv_obj_t *transport_button(int x,const char *glyph,const char *cmd,const char *id){
    lv_obj_t *b=button(bj_body,x,289,31,34,0,1);
    lv_obj_t *l=center(b,0,6,31,glyph,THEME_FONT_UI_18,INK);
    ui_on(b,transport,LV_EVENT_CLICKED,(void*)cmd,id,UI_CORE);return l;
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
    if(media_pos!=pos){media_pos=pos;visible(media_progress,pos>0);lv_obj_set_width(media_progress,pos>0?pos:1);}
    if(media_dirty){
        media_dirty=0;const char *src=st->have_track?ui_current_thumb_src():NULL;
        if(src)lv_image_set_src(media_cover,src);
        visible(media_cover,src!=NULL);visible(media_fallback,src==NULL);
    }
}
void blackjack_create(lv_obj_t *root){
    bj_body=box(root,0,0,360,360,0x000000,0);kit_isolate(bj_body);
    hit=side(0,&hit_arc);stand=side(1,&stand_arc);
    center(bj_body,100,17,160,"B L A C K J A C K",THEME_FONT_UI_10,MUTED);
    balance=center(bj_body,105,31,150,"1,250",THEME_FONT_UI_24,GOLD);
    lv_obj_t *b=button(bj_body,48,48,41,38,0,1);
    center(b,0,7,41,LV_SYMBOL_LEFT,THEME_FONT_UI_18,MUTED);
    ui_on(b,back_cb,LV_EVENT_CLICKED,NULL,"blackjack.back",UI_CORE);
    b=button(bj_body,271,48,41,38,0,1);
    box(b,10,18,3,9,MUTED,2);box(b,17,12,3,15,MUTED,2);box(b,24,6,3,21,MUTED,2);
    ui_on(b,stats_cb,LV_EVENT_CLICKED,NULL,"blackjack.stats",UI_CORE);
    center(bj_body,120,61,120,"D E A L E R",THEME_FONT_UI_10,MUTED);
    dealer_cards=box(bj_body,66,75,228,60,0,0);lv_obj_set_style_bg_opa(dealer_cards,LV_OPA_TRANSP,0);
    dealer_score=center(bj_body,150,134,60,"",THEME_FONT_UI_14,MUTED);
    for(int x=82;x<=278;x+=8)box(bj_body,x,159,3,1,0x353535,0);
    box(bj_body,149,150,62,19,PANEL,10);
    bet=center(bj_body,149,152,62,"BET 50",THEME_FONT_UI_12,GOLD);
    deal=button(bj_body,107,148,146,24,PANEL,0);
    deal_text=center(deal,0,4,146,"DEAL",THEME_FONT_UI_12,GOLD);
    ui_on(deal,action,LV_EVENT_CLICKED,(void*)2,"blackjack.action",UI_CORE);
    player_cards=box(bj_body,66,178,228,60,0,0);lv_obj_set_style_bg_opa(player_cards,LV_OPA_TRANSP,0);
    second_cards=box(bj_body,183,178,110,60,0,0);lv_obj_set_style_bg_opa(second_cards,LV_OPA_TRANSP,0);
    player_score=center(bj_body,158,242,44,"",THEME_FONT_UI_18,MINT);
    lv_obj_set_style_bg_color(player_score,lv_color_hex(GREEN),0);lv_obj_set_style_bg_opa(player_score,LV_OPA_COVER,0);lv_obj_set_style_radius(player_score,10,0);
    second_score=center(bj_body,183,233,110,"",THEME_FONT_UI_12,MINT);
    dbl=pill(71,241,78,"DOUBLE",4);split=pill(211,241,78,"SPLIT",3);
    /* Split hands use the space above the two action pills; score labels move
     * up while split is active, keeping both action buttons reachable. */
    box(bj_body,55,276,250,58,PANEL,12);
    box(bj_body,79,278,202,2,0x3e3e3e,1);media_progress=box(bj_body,79,278,1,2,0xdcdcdc,1);
    lv_obj_t *art=box(bj_body,88,288,36,36,0x403b30,5);lv_obj_set_style_clip_corner(art,1,0);
    media_fallback=center(art,0,7,36,LV_SYMBOL_AUDIO,THEME_FONT_UI_18,GOLD);
    media_cover=lv_image_create(art);lv_obj_center(media_cover);lv_image_set_scale(media_cover,219);
    visible(media_cover,0);
    media_title=label(bj_body,131,289,72,"No track",font(THEME_FONT_USER_14),INK,LV_TEXT_ALIGN_LEFT);
    media_artist=label(bj_body,131,307,72,"",font(THEME_FONT_USER_14),MUTED,LV_TEXT_ALIGN_LEFT);
    transport_button(204,LV_SYMBOL_PREV,"0201000C0002","blackjack.prev");
    media_pp=transport_button(234,LV_SYMBOL_PLAY,"0201000C0000","blackjack.playpause");
    transport_button(264,LV_SYMBOL_NEXT,"0201000C0001","blackjack.next");
}
lv_obj_t *blackjack_scroller(void){return NULL;}
void blackjack_open(void){if(!started)new_round();else refresh();media_dirty=1;screen_show(SCR_BLACKJACK);}
