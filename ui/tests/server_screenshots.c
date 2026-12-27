/* Native LVGL framebuffer capture of the actual experimental layout.
 * The shell/header fixture and source evidence are simulated, not a Disc. */
#include "../screens.h"
#include "../theme.h"
#include "../theme_kit.h"
#include "../indic.h"
#include "../ui_dialog.h"
#include "../modes.h"
#include "../server_preview_process.h"
#include <assert.h>
#include <stdio.h>
#include <sys/stat.h>
#include "fixture_default_palettes.h"
static uint32_t fb[360*360];
static lv_display_t *display;
static int sp_sd=0,sp_exiting=0,sp_sd_error=0,sp_native=0,sp_sd_write=0,sp_sd_library=0;
static int sp_network_lost;
static sp_process sp;
static lv_obj_t *sp_dialog,*sp_status,*sp_choice,*sp_heading;
static uint32_t sp_battery_at;
int power_battery_capacity(void){return 73;}
static void sp_choice_deleted(lv_event_t *e){(void)e;sp_choice=NULL;}
static void sp_choice_close(lv_event_t *e){(void)e;if(sp_choice)lv_obj_delete(sp_choice);}
static void sp_choice_start(lv_event_t *e){(void)e;}
static void sp_dialog_deleted(lv_event_t *e){(void)e;sp_dialog=sp_status=sp_heading=NULL;}
static void sp_exit_cb(lv_event_t *e){(void)e;}
static void row_cb(lv_event_t *e){(void)e;}
int cfg_get_int(const char *key,int def){(void)key;return def;}
int cfg_set_int(const char *key,int v){(void)key;(void)v;return 0;}
int receiver_available(void){return 1;}
const char *tr(const char *s){return s;}
int theme_preset(void){return 0;}
lv_color_t theme_color(theme_color_role_t role){return lv_color_hex(DEFAULT_DARK[role]);}
lv_color_t theme_qr_color(int dark){return lv_color_hex(dark?0:0xffffff);}
lv_color_t ui_current_accent(void){return TC(ACCENT_PRIMARY);}
const lv_font_t *theme_font(theme_font_role_t r){
    switch(r){
    case THEME_FONT_UI_12:return &lv_font_montserrat_12;
    case THEME_FONT_UI_14:return &lv_font_montserrat_14;
    case THEME_FONT_UI_18:case THEME_FONT_HEADER:return &lv_font_montserrat_18;
    case THEME_FONT_UI_20:return &lv_font_montserrat_20;
    default:return &lv_font_montserrat_16;
    }
}
void kit_pass(lv_obj_t *o){(void)o;}
/* Same Latin LVGL text path as the device; no Indic shaping or full theme kit in this host fixture. */
static const theme_kit_t fixture_kit={.id="default"};
const theme_kit_t *theme_kit(void){return &fixture_kit;}
static lv_obj_t *menu_rows[8];static int menu_flags[8];static unsigned menu_count;
void kit_menu_row(lv_obj_t *o,int flags){assert(menu_count<8);menu_rows[menu_count]=o;menu_flags[menu_count++]=flags;}
int kit_menu_row_flags(const lv_obj_t *o){for(unsigned i=0;i<menu_count;i++)if(menu_rows[i]==o)return menu_flags[i];return -1;}
lv_obj_t *indic_label_create(lv_obj_t *o){return lv_label_create(o);}
int indic_line_height(const char *t,const lv_font_t *f){(void)t;return f->line_height;}
void indic_text_get_size(lv_point_t *sz,const char *t,const lv_font_t *f,int32_t tracking,int32_t gap,int32_t w,lv_text_flag_t flags){lv_text_get_size(sz,t,f,tracking,gap,w,flags);}
void ui_on(lv_obj_t *o,lv_event_cb_t cb,lv_event_code_t code,void *ud,const char *a,ui_tier_t t){
    (void)a;(void)t;lv_obj_add_event_cb(o,cb,code,ud);
}
/* Same host header approach as the existing feature screenshot fixture. */
lv_obj_t *ui_header(lv_obj_t *root,const char *title){
    lv_obj_t *back=lv_label_create(root);lv_label_set_text(back,LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(back,TF(UI_20),0);lv_obj_set_style_text_color(back,TC(TEXT_SECONDARY),0);
    lv_obj_set_pos(back,58,54);
    lv_obj_t *l=lv_label_create(root);lv_label_set_text(l,title);
    lv_obj_set_pos(l,65,54);lv_obj_set_width(l,230);
    lv_obj_set_style_text_font(l,TF(HEADER),0);lv_obj_set_style_text_color(l,TC(TEXT_PRIMARY),0);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);return l;
}
#include "../server_preview_hotspot_view.h"
#include "fixture_server_ui.h"
static void flush(lv_display_t *d,const lv_area_t *a,uint8_t *p){(void)a;(void)p;lv_display_flush_ready(d);}
static void capture(const char *name){
    ui_dialog_pass();lv_obj_update_layout(lv_screen_active());lv_obj_update_layout(lv_layer_top());
    lv_obj_invalidate(lv_screen_active());lv_obj_invalidate(lv_layer_top());lv_refr_now(display);
    char path[200];snprintf(path,sizeof path,"screenshots/%s.ppm",name);
    FILE *f=fopen(path,"wb");assert(f);fprintf(f,"P6\n360 360\n255\n");
    for(int y=0;y<360;y++)for(int x=0;x<360;x++){
        uint32_t c=fb[y*360+x];unsigned char rgb[]={c>>16,c>>8,c};fwrite(rgb,1,3,f);
    }
    fclose(f);
}
int main(void){
    mkdir("screenshots",0755);lv_init();display=lv_display_create(360,360);
    lv_display_set_color_format(display,LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(display,fb,NULL,sizeof fb,LV_DISPLAY_RENDER_MODE_FULL);lv_display_set_flush_cb(display,flush);
    lv_obj_t *root=lv_screen_active();lv_obj_remove_style_all(root);
    lv_obj_set_style_bg_color(root,TC(CANVAS),0);lv_obj_set_style_bg_opa(root,LV_OPA_COVER,0);
    lv_obj_set_style_text_color(root,TC(TEXT_PRIMARY),0);
    lv_obj_set_style_text_color(lv_layer_top(),TC(TEXT_PRIMARY),0);
    lv_obj_clear_flag(root,LV_OBJ_FLAG_SCROLLABLE);modes_create(root);
    lv_obj_update_layout(root);
    for(int j=0;j<N_MODES;j++)if(g_row[j]&&MODES[j].action!=0&&MODES[j].action!=2){
        lv_area_t a,b,row;lv_obj_get_coords(lv_obj_get_child(g_row[j],0),&a);lv_obj_get_coords(lv_obj_get_child(g_row[j],1),&b);lv_obj_get_coords(g_row[j],&row);
        assert(b.y1-a.y2>=4&&b.y2<row.y2);
    }
    capture("server-source-top");
    int i=mode_row(0x302);assert(i>=0&&g_row[i]);
    lv_obj_scroll_to_view(g_row[i],LV_ANIM_OFF);lv_obj_update_layout(root);
    lv_area_t row,view;lv_obj_get_coords(g_row[i],&row);lv_obj_get_coords(lv_obj_get_parent(g_row[i]),&view);
    assert(row.y1>=view.y1&&row.y2<=view.y2);
    capture("server-source");
    fixture_choice_open();assert(sp_choice&&menu_count==3);capture("server-suite");for(unsigned k=0;k<menu_count;k++){lv_area_t a,r,view;lv_obj_get_coords(lv_obj_get_child(menu_rows[k],0),&a);lv_obj_get_coords(menu_rows[k],&r);lv_obj_get_coords(lv_obj_get_parent(lv_obj_get_parent(menu_rows[k])),&view);assert(a.y1>=r.y1&&a.y2<=r.y2&&a.x1>=r.x1&&a.x2<=r.x2);assert(r.y1>=view.y1&&r.y2<=view.y2);}lv_obj_delete(sp_choice);assert(!sp_choice);
    fixture_dialog_open();assert(sp_heading&&strstr(lv_label_get_text(sp_heading),"73%"));mark_pending(i);
    sp.state=SP_RUNNING;sp.pid=123;
    snprintf(sp.url,sizeof sp.url,"http://192.168.1.24:8080/");
    snprintf(sp.code,sizeof sp.code,"a81f26b9e174c0829b375fd28061ac42");
    fixture_dialog_update();assert(sp_status&&strstr(lv_label_get_text(sp_status),"Server running"));
    capture("server-running");
    sp_sd=1;fixture_dialog_update();capture("server-running-sd");
    sp_sd_write=1;fixture_dialog_update();assert(strstr(lv_label_get_text(sp_status),"SD test / write"));capture("server-running-sd-write");sp_sd_write=0;
    sp_sd=0;sp_native=1;fixture_dialog_update();assert(strstr(lv_label_get_text(sp_status),"Native playlists"));capture("server-running-native");
    sp_native=0;sp.state=SP_IDLE;sp.pid=0;sp_network_lost=1;fixture_dialog_update();
    assert(strstr(lv_label_get_text(sp_status),"Wi-Fi lost or changed"));capture("server-network-lost");
    lv_obj_delete(sp_dialog);
    /* Actual hotspot credential formatter and QR widget, with a fake password. */
    const ui_dialog_cfg_t cfg={.width=248,.margin=6,.scrim=1,.actions=1,.fit_width=0};
    ui_dialog_t d=ui_dialog_create(lv_layer_top(),&cfg);
    char text[240];const char *pw="0123456789abcdef01234567";
    sp_hotspot_text(text,sizeof text,pw,"a81f26b9e174c0829b375fd28061ac42");
    assert(strstr(text,"diskOS-Disc")&&strstr(text,"0123456789ab\ncdef01234567"));
    lv_obj_t *heading=ui_dialog_label(&d,"Server Mode");lv_obj_set_style_text_font(heading,TF(UI_18),0);
    lv_obj_t *label=ui_dialog_label(&d,text);lv_obj_set_style_text_font(label,TF(UI_14),0);
    lv_obj_set_style_pad_row(d.content,6,0);
    lv_obj_t *qr=sp_hotspot_make_qr(d.content,pw);assert(qr);
    (void)ui_dialog_button(&d,"Exit",THEME_CLR_TEXT_PRIMARY,sp_exit_cb,"server.hotspot.exit");
    ui_dialog_finalize(&d);capture("server-hotspot-credentials");
    lv_obj_scroll_to_view_recursive(qr,LV_ANIM_OFF);capture("server-hotspot-qr");
    lv_area_t q,v;lv_obj_get_coords(qr,&q);lv_obj_get_coords(d.viewport,&v);
    assert(q.y1>=v.y1&&q.y2<=v.y2&&q.x1>=v.x1&&q.x2<=v.x2);
    lv_obj_delete(d.scrim);lv_display_delete(display);lv_deinit();
    puts("PASS: native LVGL source list and server dialog rendered");return 0;
}
