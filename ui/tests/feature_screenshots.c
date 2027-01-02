/* Headless LVGL screenshots of the production feature screen functions.
 * Host fixture: stock IPC, fonts fallback, media data and shared chrome are
 * supplied locally. No claim of device screenshot or stock player emulation. */
#include "../screens.h"
#include "../music_order.h"
#include "../theme.h"
#include "../theme_kit.h"
#include "../indic.h"
#include "../release_catalog.h"
#include "../ui_dialog.h"
#include "../sdio.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <math.h>
#include "fixture_default_palettes.h"
#include "../theme_presets.inc"
/* Actual theme_defs.c is linked, including the original bundled font faces.
 * Component-kit callbacks remain host stubs (the complete device UI is not linked). */
const theme_kit_t theme_kit_something={0};
const theme_kit_t theme_kit_hifi={0};
const theme_kit_t theme_kit_term={0};
const theme_kit_t theme_kit_bauh={0};
const theme_kit_t theme_kit_blue={0};
const theme_kit_t theme_kit_stone={0};
const theme_kit_t theme_kit_zine={0};
#define action bj_action
#include "../blackjack.c"
#undef action
#include "../artist_page.c"
#include "../albumwall_layout.h"
#include "../albumwall_labels.h"
#define LS_DB "/tmp/diskos-screenshot-listening.db"
#include "../listening_stats.c"
#include "../apps.c"
#include "../font_icons_28.c"
LV_FONT_DECLARE(font_icons_20)

static uint32_t fb[360*360];
static lv_display_t *display;
static int active_screen;
static uint32_t fixture_accent=0xff375f;
static int fixture_light;
static int fixture_preset;
int theme_preset(void){return fixture_preset;}
static int fixture_size=1;
static const uint32_t *fixture_palette;
static const theme_def_t *fixture_def;
static const char *fixture_prefix="";
static const struct {const char *name;const uint32_t *dark,*light;} fixture_themes[]={
    {"halo",DEFAULT_DARK,DEFAULT_LIGHT},THEME_PRESETS_GENERATED
};
_Static_assert(sizeof fixture_themes/sizeof fixture_themes[0]==THEME_PRESET_COUNT,"theme matrix out of sync");
static rc_release demo[7];
static void flush(lv_display_t *d,const lv_area_t *a,uint8_t *p){(void)a;(void)p;lv_display_flush_ready(d);}
static void capture(const char *name){
    lv_obj_update_layout(lv_screen_active());lv_obj_invalidate(lv_screen_active());
    lv_refr_now(display);
    char path[256];snprintf(path,sizeof path,"screenshots/%s%s.ppm",fixture_prefix,name);
    FILE *f=fopen(path,"wb");assert(f);fprintf(f,"P6\n360 360\n255\n");
    for(int y=0;y<360;y++)for(int x=0;x<360;x++){
        uint32_t c=fb[y*360+x];unsigned char rgb[]={c>>16,c>>8,c};
        fwrite(rgb,1,3,f);
    }
    fclose(f);
}
lv_color_t theme_color(theme_color_role_t role){
    if(fixture_palette)return lv_color_hex(fixture_palette[role]);
    uint32_t rgb=0xffffff;
    switch(role){
    case THEME_CLR_CANVAS:rgb=fixture_light?0xffffff:0;break;
    case THEME_CLR_TEXT_PRIMARY:rgb=fixture_light?0:0xffffff;break;
    case THEME_CLR_SURFACE:case THEME_CLR_LIST_PRESSED:rgb=fixture_light?0xf2f2f7:0x1c1c1e;break;
    case THEME_CLR_SURFACE_RAISED:case THEME_CLR_SURFACE_PRESSED:case THEME_CLR_ART_WALL_FRONT:rgb=fixture_light?0xe5e5ea:0x2c2c2e;break;
    case THEME_CLR_TEXT_SECONDARY:rgb=fixture_light?0x3a3a3c:0xc7c7cc;break;
    case THEME_CLR_TEXT_MUTED:rgb=fixture_light?0x5e5e63:0x8e8e93;break;
    case THEME_CLR_ACCENT_PRIMARY:rgb=fixture_accent;break;
    case THEME_CLR_STATUS_DANGER_STRONG:rgb=fixture_light?0xa50e18:0xff6961;break;
    default:break;
    }return lv_color_hex(rgb);
}
lv_color_t theme_color_from_rgb(uint32_t rgb){return lv_color_hex(rgb);}
const lv_font_t *theme_font_fixed(theme_font_role_t r){
    if(fixture_def && fixture_def->font[r].face)return fixture_def->font[r].face;
    switch(r){
    case THEME_FONT_UI_24:return &lv_font_montserrat_24;
    case THEME_FONT_ICON_28:return &font_icons_28;
    case THEME_FONT_ICON_20:return &font_icons_20;
    case THEME_FONT_UI_12:return &lv_font_montserrat_12;
    case THEME_FONT_UI_14:case THEME_FONT_USER_14:return &lv_font_montserrat_14;
    case THEME_FONT_HEADER:case THEME_FONT_UI_18:case THEME_FONT_USER_18:return &lv_font_montserrat_18;
    case THEME_FONT_UI_20:case THEME_FONT_USER_20:return &lv_font_montserrat_20;
    default:return &lv_font_montserrat_16;
    }
}
LV_FONT_DECLARE(font_intl_14)
const lv_font_t *theme_font(theme_font_role_t r){
    if(r==THEME_FONT_UI_14){
        static lv_font_t face;
        face=*theme_font_fixed(r);
        face.fallback=&font_intl_14;
        return &face;
    }
    if(r==THEME_FONT_USER_18)r=fixture_size==0?THEME_FONT_USER_16:fixture_size==2?THEME_FONT_USER_20:r;
    else if(r==THEME_FONT_USER_16&&fixture_size==0)r=THEME_FONT_USER_14;
    return theme_font_fixed(r);
}
int indic_line_height(const char *s,const lv_font_t *font){(void)s;return lv_font_get_line_height(font);}
const lv_font_t *theme_font_base(int px){return px==14?&lv_font_montserrat_14:px==16?&lv_font_montserrat_16:px==18?&lv_font_montserrat_18:&lv_font_montserrat_20;}
int theme_coverflow_radius(void){return fixture_def?fixture_def->coverflow_radius:12;}
void kit_button(lv_obj_t *o){(void)o;}void kit_keep(lv_obj_t *o){(void)o;}
void kit_section(lv_obj_t *o){(void)o;}void kit_pass(lv_obj_t *o){(void)o;}
void kit_settings_row(lv_obj_t *o){(void)o;}
void ui_on(lv_obj_t *o,lv_event_cb_t cb,lv_event_code_t code,void *ud,const char *a,ui_tier_t t){
    (void)a;(void)t;lv_obj_add_event_cb(o,cb,code,ud);
}
lv_obj_t *indic_label_create(lv_obj_t *o){return lv_label_create(o);}
lv_obj_t *ui_header(lv_obj_t *root,const char *title){
    lv_obj_t *back=lv_label_create(root);lv_label_set_text(back,LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(back,theme_font_base(20),0);lv_obj_set_style_text_color(back,TC(TEXT_SECONDARY),0);
    lv_obj_set_pos(back,58,32);
    lv_obj_t *l=lv_label_create(root);lv_label_set_text(l,title);
    const lv_font_t *face=TF(HEADER);lv_point_t measured;
    lv_text_get_size(&measured,title,face,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
    if(measured.x>222 || measured.y>38){
        const lv_font_t *small=fixture_def && fixture_def->font[THEME_FONT_HEADER_SM].face?fixture_def->font[THEME_FONT_HEADER_SM].face:TF(UI_18);
        face=small;lv_text_get_size(&measured,title,face,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
        if(measured.x>222 || measured.y>38)face=TF(UI_14);
    }
    lv_obj_set_pos(l,78,30);lv_obj_set_size(l,230,40);
    lv_obj_set_style_text_font(l,face,0);lv_obj_set_style_text_color(l,TC(TEXT_PRIMARY),0);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);return l;
}
/* Default shared row chrome: host equivalent, not the full theme kit. */
lv_obj_t *ui_menu_list_row(lv_obj_t *p,const char *t,const char *s,const char *v,theme_color_role_t tone,
                         lv_event_cb_t cb,void *ud,const char *a){
    int sub=s && *s;
    lv_obj_t *r=lv_button_create(p);lv_obj_remove_style_all(r);lv_obj_set_size(r,LV_PCT(100),sub?52:44);
    lv_obj_set_style_radius(r,10,0);lv_obj_set_style_bg_color(r,TC(SURFACE),0);lv_obj_set_style_bg_opa(r,LV_OPA_70,0);
    lv_obj_t *l=lv_label_create(r);lv_label_set_text(l,t);lv_obj_set_pos(l,12,sub?6:12);lv_obj_set_width(l,176);
    lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);lv_obj_set_style_text_font(l,TF(USER_16),0);lv_obj_set_style_text_color(l,theme_color(tone),0);
    if(sub){l=lv_label_create(r);lv_label_set_text(l,s);lv_obj_set_pos(l,12,28);lv_obj_set_width(l,176);
        lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);lv_obj_set_style_text_font(l,TF(USER_14),0);lv_obj_set_style_text_color(l,TC(TEXT_MUTED),0);}
    if(v && *v){l=lv_label_create(r);lv_label_set_text(l,v);lv_obj_set_width(l,76);lv_obj_align(l,LV_ALIGN_RIGHT_MID,-10,0);
        lv_obj_set_style_text_font(l,TF(UI_12),0);lv_obj_set_style_text_color(l,TC(TEXT_MUTED),0);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_RIGHT,0);}
    if(cb)ui_on(r,cb,LV_EVENT_CLICKED,ud,a,UI_CORE);return r;
}
static int shortcut_pressed=-1;
void bt_shortcut_activate(int slot){shortcut_pressed=slot;}
const char *cfg_get_str(const char *key,const char *def){
    if(!strcmp(key,"bt_shortcut_left")) return "AA:BB:CC:DD:EE:FF";
    if(!strcmp(key,"bt_shortcut_right")) return "11:22:33:44:55:66";
    return def;
}
const char *ui_route_mac(void){return "AA:BB:CC:DD:EE:FF";}
void app_launch(const char *exec){(void)exec;}
void lastfm_open(void){}
void screen_show(int s){active_screen=s;}int screen_current(void){return active_screen;}
int cfg_get_int(const char *key,int def){(void)key;return def;}
int cfg_set_int(const char *key,int v){(void)key;(void)v;return 0;}
void screen_back(void){}
int ui_transport_command(const char *cmd){(void)cmd;return -1;}
int ui_transport_playing(void){return 0;}
int ui_pp_icon_playing(int playing){return playing;}
void ui_pp_glyph(lv_obj_t *l,int playing){lv_label_set_text(l,playing?LV_SYMBOL_PAUSE:LV_SYMBOL_PLAY);}
void ui_toast(const char *s){(void)s;}void ui_set_workmode(int m){(void)m;}
int mdb_artist_view_plan(const char *s,mdb_plan_t *p){(void)s;(void)p;return 0;}
int ui_play_plan(mdb_plan_t *p,int id){(void)p;(void)id;return 0;}
void mdb_plan_free(mdb_plan_t *p){free(p->ids);}
int mdb_artist_mode(void){return 1;}
int mdb_ui_read_begin(void){return 1;}void mdb_ui_read_end(void){}
int mdb_artist_release_keys(const char *s,mdb_album_key_t **out){
    (void)s;*out=malloc(sizeof(mdb_album_key_t)*7);assert(*out);
    for(int i=0;i<7;i++)(*out)[i]=demo[i].key;
    qsort(*out,7,sizeof **out,ap_key_cmp);return 7;
}
int release_catalog_get(const rc_release **r){*r=demo;return 7;}
void release_catalog_retry(void){}
unsigned artcache_gen(void){return 1;}
void art_spec_cancel(void){}
void ui_decode_lock(void){}
void ui_decode_unlock(void){}
int ui_decode_speculative(unsigned *token){*token=0;return 1;}
int art_make_image_exact(const char *path,const char *cover,const char *thumb,const char *bg,int owner,unsigned gen){(void)path;(void)cover;(void)thumb;(void)bg;(void)owner;(void)gen;return -1;}
uint64_t ipc_library_epoch(void){return 1;}
uint64_t sd_io_media_generation(void){return 1;}
uint64_t sd_io_generation(void){return 1;}
int sd_io_allowed(void){return 1;}
int sd_io_begin(void){return 1;}void sd_io_end(void){}
int sd_write_begin(void){return 1;}void sd_write_end(void){}
int wifi_connectivity(void){return 0;}
void proc_cancel(unsigned handle){(void)handle;}
int ao_name_valid(const char *s){return s&&*s;}
int ao_search(const char *s,ao_candidate out[AO_RESULTS],atomic_uint *handle,const atomic_int *cancel){(void)s;(void)out;(void)handle;(void)cancel;return -1;}
int ao_download(const ao_candidate *c,unsigned char **data,size_t *n,atomic_uint *handle,const atomic_int *cancel){(void)c;(void)data;(void)n;(void)handle;(void)cancel;return 0;}
int ao_store(const char *root,const char *artist_name,const ao_candidate *c,const unsigned char *data,size_t n){(void)root;(void)artist_name;(void)c;(void)data;(void)n;return 0;}
int ao_managed_read(const char *root,const char *artist_name,unsigned char **data,size_t *n){(void)root;(void)artist_name;*data=NULL;*n=0;return 0;}
int ao_managed_store(const char *root,const char *artist_name,const ao_candidate *c,const unsigned char *data,size_t n){(void)root;(void)artist_name;(void)c;(void)data;(void)n;return 0;}
void library_artist_page_all(void){}
void library_artist_page_release(const mdb_album_key_t *k){(void)k;}
/* Real sprite install/render path, using generated test artwork instead of
 * copyrighted cover images or a physical SD card. */
static void sample(ap_card *c,int w,int h,int color,int portrait_image){
    uint8_t *p=calloc((size_t)w*h,4);assert(p);
    int base=portrait_image?AP_PORTRAIT:AP_W;
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        uint8_t *d=p+(y*w+x)*4;
        if(y>=base && y<base+AP_GAP)continue;
        int yy=y<base?y:2*base+AP_GAP-1-y;
        int band=(x*3+yy*2+color*17)/19%4;
        d[0]=(uint8_t)(color*57+band*14);d[1]=(uint8_t)(color*31+band*22);d[2]=(uint8_t)(color*83+band*10);
        d[3]=y<base?255:45;
    }
    aw_round_sprite(p,w,base,portrait_image?0:AP_GAP,portrait_image?0:AP_REFL,portrait_image?40:theme_coverflow_radius()*AP_W/AP_SRC);
    install(c,p,w,h);
}
/* Compare every output byte to the original per-pixel sampling formula,
 * including dimmed neighbours, reflections and rounded corners. */
static void test_artist_sprite(void){
    char path[]="/tmp/diskos-artist-test-XXXXXX";
    int fd=mkstemp(path);assert(fd>=0);
    FILE *f=fdopen(fd,"wb");assert(f);
    unsigned char header[54]={0};
    header[0]='B';header[1]='M';header[10]=54;
    header[18]=header[22]=AP_SRC;header[28]=24;
    size_t src_size=AP_SRC*AP_SRC*3;
    uint8_t *src=malloc(src_size);assert(src);
    for(size_t i=0;i<src_size;i++)src[i]=(uint8_t)(i*37u+i/11u);
    assert(fwrite(header,1,sizeof header,f)==sizeof header);
    assert(fwrite(src,1,src_size,f)==src_size);
    assert(fclose(f)==0);
    const int widths[]={AP_W,42,AP_PORTRAIT};
    for(int i=0;i<3;i++){
        int w=widths[i],p=i==2,h=p?AP_PORTRAIT:AP_W,oh=p?h:AP_H;
        int radius=p?40:8*w/AP_W;
        size_t size=(size_t)w*oh*4;
        uint8_t *ref=calloc(1,size),*got=read_sprite(path,w,p,radius);
        assert(ref && got);
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            const uint8_t *s=src+((AP_SRC-1-y*AP_SRC/h)*AP_SRC+x*AP_SRC/w)*3;
            uint8_t *d=ref+(y*w+x)*4;
            for(int k=0;k<3;k++)d[k]=(uint8_t)(!p && w!=AP_W?s[k]*174/256:s[k]);
            d[3]=255;
        }
        if(!p)for(int y=0;y<AP_REFL;y++)for(int x=0;x<w;x++){
            uint8_t *d=ref+((h+AP_GAP+y)*w+x)*4;
            memcpy(d,ref+((h-1-y)*w+x)*4,3);d[3]=(uint8_t)(64-64*y/(AP_REFL-1));
        }
        aw_round_sprite(ref,w,h,p?0:AP_GAP,p?0:AP_REFL,radius);
        assert(!memcmp(ref,got,size));
        free(ref);free(got);
    }
    assert(!read_sprite(path,0,0,0));
    assert(!read_sprite(path,AP_W+1,0,0));
    unlink(path);free(src);
    assert(release_row(RELEASE_ALBUM)==0 && release_row(RELEASE_EP)==1);
    assert(release_row(RELEASE_PODCAST)==4);
    assert(release_row(RELEASE_SINGLE)==2 && release_row(RELEASE_UNKNOWN)==3);
    assert(release_row(RELEASE_CONFLICT)==3 && release_row((enum release_kind)99)==-1);
    puts("Artist sprite sampling: byte-identical center, neighbour and portrait");
}
static lv_obj_t *fresh(void){
    lv_obj_t *r=lv_screen_active();lv_obj_clean(r);lv_obj_remove_style_all(r);
    lv_obj_set_style_bg_color(r,TC(CANVAS),0);lv_obj_set_style_bg_opa(r,LV_OPA_COVER,0);
    lv_obj_clear_flag(r,LV_OBJ_FLAG_SCROLLABLE);return r;
}
/* Check small suits and labels against every actual built-in palette. */
static double lum(uint32_t rgb){
    double out=0;const double weights[]={0.2126,0.7152,0.0722};
    for(int i=0;i<3;i++){
        double c=((rgb>>(16-i*8))&255)/255.0;
        out+=weights[i]*(c<=0.04045?c/12.92:pow((c+0.055)/1.055,2.4));
    }return out;
}
static double contrast(uint32_t a,uint32_t b){
    double x=lum(a),y=lum(b);return (fmax(x,y)+0.05)/(fmin(x,y)+0.05);
}
/* Real production overlay creation, drawing, style and rotation functions;
 * only input, source art and player IPC are supplied by the host. */
#include "../immersive_scrub.h"
#include "../immersive_vinyl.h"
static lv_obj_t *fsart,*fsart_img,*fsart_title,*fsart_artist,*fsart_vinyl_layer,*fsart_scrim;
static int fsart_period=9000;
static int fsart_on,fsart_immersive,fsart_rotatable,fsart_spinning,fsart_art_d;
static int fsart_mode,fsart_metadata_visible,fsart_dragging;
static uint32_t *fsart_vinyl_pixels;
static lv_image_dsc_t fsart_vinyl_dsc;
static void fsart_click_cb(lv_event_t *e){(void)e;}
static void fsart_touch_cb(lv_event_t *e){(void)e;}
void kit_isolate(lv_obj_t *o){(void)o;}
#include "../player_gestures.h"
#include "fixture_immersive.h"
static uint32_t sample_cover[360*360];
static const lv_image_dsc_t sample_cover_dsc={
    .header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_ARGB8888,.w=360,.h=360,.stride=1440},
    .data_size=sizeof sample_cover,.data=(const uint8_t*)sample_cover
};
static int fixture_has_cover;
const void *ui_current_cover_dsc(void){return fixture_has_cover?&sample_cover_dsc:NULL;}
const char *ui_current_thumb_src(void){return NULL;}
static lv_obj_t *g_status_arc,*g_status,*g_clock,*g_clock_sub,*g_home_bg,*g_home_scrim;
static lv_obj_t *g_np_capsule,*g_np_thumb,*g_np_art_img,*g_np_thumb_glyph,*g_np_title,*g_np_artist,*g_np_state,*g_grid;
static lv_color_t g_accent;
static void nav_event_cb(lv_event_t *e){(void)e;}
static void pp_event_cb(lv_event_t *e){(void)e;}
static lv_obj_t *g_az_btn;
static void grid_bg_cb(lv_event_t *e){(void)e;}
static void letter_cb(lv_event_t *e){(void)e;}
#define tr(s) (s)
#define ui_header_cb(root,title,cb) ui_header(root,title)
#define theme_list_row(row) ((void)(row))
#define theme_trait(trait) 0
static void cat_cb(lv_event_t *e){(void)e;}
void cfg_begin(void){}
int cfg_commit(void){return 0;}
int cfg_set_str_deferred(const char *key,const char *value){(void)key;(void)value;return 0;}
int library_at_menu(void){return 0;}
void library_refresh(void){}
/* Exercise production fitting for Latin text with default header geometry. */
static void header_back_deleted(lv_event_t *e){(void)e;}
const char theme_title_tag=0;
static const theme_kit_t header_kit={.id="default"};
#define theme_kit() (&header_kit)
#define indic_scripts(s) 0
#define indic_text(s) 0
#define indic_boundary(s,i,font) 1
#define indic_text_get_size lv_text_get_size
#include "fixture_header.h"
#undef indic_text_get_size
#undef indic_boundary
#undef indic_text
#undef indic_scripts
#undef theme_kit
static int menu_target;
static void menu_cb(lv_event_t *e){menu_target=(int)(uintptr_t)lv_event_get_user_data(e);}
#define indic_row_fit(r,t,s) ((void)0)
#define kit_row_value(r,t,s,v,k) ((void)0)
#include "fixture_browse.h"
#undef indic_row_fit
#undef kit_row_value
#undef ui_header_cb
#undef theme_list_row
#undef theme_trait
#undef tr
static void render_immersive(void){
    const uint32_t *old_palette=fixture_palette;
    if(!fixture_palette)fixture_palette=DEFAULT_DARK;
    lv_obj_t *root=fresh();
    fixture_fsart_create(root);
    fsart_on=fsart_immersive=fsart_rotatable=fsart_metadata_visible=1;
    fsart_dragging=fsart_spinning=0;
    /* Asymmetric synthetic landscape, so an incorrect rotation is visible. */
    for(int y=0;y<360;y++)for(int x=0;x<360;x++){
        int dx=x-251,dy=y-91;
        int hill=230-abs(x-107)*3/4;
        uint32_t c=0xff000000u | ((uint32_t)(190-y/5)<<16) | ((uint32_t)(120-y/6)<<8) | (82+y/10);
        if(dx*dx+dy*dy<32*32)c=0xffffdc99;
        if(y>360-hill)c=0xff344a54;
        if(y>260+abs(x-260)/3)c=0xff1b343b;
        sample_cover[y*360+x]=c;
    }
    fsart_geometry(360,256);lv_image_set_src(fsart_img,&sample_cover_dsc);
    lv_label_set_text(fsart_title,"Dior 2001");lv_label_set_text(fsart_artist,"RIN");
    lv_obj_clear_flag(fsart,LV_OBJ_FLAG_HIDDEN);
    fsart_metadata_apply();
    fsart_mode=IMM_COVER_VINYL;fsart_style();
    assert(fsart_vinyl_pixels && !lv_obj_has_flag(fsart_vinyl_layer,LV_OBJ_FLAG_HIDDEN));
    lv_image_set_rotation(fsart_img,350);
    capture("immersive-vinyl");
    fsart_mode=immersive_cover_next(fsart_mode);fsart_style();
    assert(lv_obj_has_flag(fsart_vinyl_layer,LV_OBJ_FLAG_HIDDEN));
    fsart_period=cover_period(0);ui_np_immersive_spin(1);assert(!fsart_spinning);
    fsart_period=cover_period(2);ui_np_immersive_spin(1);assert(fsart_spinning);
    lv_image_set_rotation(fsart_img,350);
    capture("immersive-spinning");
    fsart_mode=immersive_cover_next(fsart_mode);fsart_style();
    assert(!fsart_spinning && lv_image_get_rotation(fsart_img)==0 && !fsart_vinyl_pixels);
    ui_np_immersive_spin(1);assert(!fsart_spinning && lv_image_get_rotation(fsart_img)==0);
    capture("immersive-static");
    fsart_metadata_visible=0;fsart_metadata_apply();
    assert(lv_obj_has_flag(fsart_title,LV_OBJ_FLAG_HIDDEN));
    capture("immersive-static-clean");
    fsart_mode=immersive_cover_next(fsart_mode);fsart_style();
    assert(fsart_mode==IMM_COVER_VINYL && fsart_vinyl_pixels);
    ui_np_immersive_spin(0);fsart_vinyl_release();
    lv_image_set_src(fsart_img,NULL);lv_image_cache_drop(&sample_cover_dsc);
    lv_obj_delete(fsart);fsart=fsart_img=fsart_vinyl_layer=NULL;fsart_on=0;
    fixture_palette=old_palette;
    puts("production immersive overlay: three modes, animation stop, texture release, metadata passed");
}
/* Real lyrics layout and timed rendering; media/IPC are fixture inputs. */
#include "../lyrics_backdrop.h"
#include "../lyrics_view_state.h"
#include "../lrc.h"
#define LY_MAXL 400
static lv_obj_t *g_lyrics_bg,*g_scroll,*g_text,*g_lines_box;
static fc_lyrics_ink g_lyrics_ink;
static int g_lyrics_plain,g_lyrics_ink_dirty;
static char g_lyrics_src[48];
static uint64_t g_lyrics_bound_rev,g_lyrics_raw_rev;
static lrc_line_t g_ll[LY_MAXL];
static char g_ltext[16384],g_lplain[16384];
static int g_nll,g_lcur,g_holding;
static uint32_t g_hold_until;
static int32_t g_scroll_target;
static long fixture_position;
static long lyrics_position(void){return fixture_position;}
static void scroll_cb(lv_event_t *e){(void)e;}
static void show_text(const char *txt,int message){(void)message;lv_label_set_text(g_text,txt);}
#include "fixture_lyrics.h"
static void test_lyrics_lifecycle(void){
    assert(!ly_view_idle(1,0,0,0,0)); /* startup DB fallback */
    assert(!ly_view_idle(1,0,1,1,0)); /* provisional gap */
    assert(ly_view_idle(1,0,1,0,0));  /* stopped after known identity */
    assert(ly_view_idle(1,0,0,0,1));  /* unavailable path */
    assert(ly_view_idle(0,0,0,0,0));  /* remote unloaded */
    assert(!ly_view_idle(1,1,1,0,0)); /* loaded, including pause */
    assert(!ly_view_worker_current(1,7,7));
    assert(!ly_view_worker_current(0,8,7));
    assert(ly_view_worker_current(0,8,8));
    ly_clock c={0};
    assert(ly_clock_step(&c,0,1,2,3,10000,100,1)==10000);
    assert(ly_clock_step(&c,0,1,2,3,10000,300,1)==10200);
    assert(ly_clock_step(&c,0,1,2,3,10000,400,0)==10300);
    assert(ly_clock_step(&c,0,1,2,3,10000,100000,0)==10300);
    assert(ly_clock_step(&c,0,1,2,3,10000,100100,1)==10300);
    assert(ly_clock_step(&c,0,1,2,3,10000,100300,1)==10500);
    assert(ly_clock_step(&c,0,1,2,3,10000,104000,1)==11500);
    assert(ly_clock_step(&c,0,2,2,3,10000,104100,1)==10000);
    assert(ly_clock_step(&c,0,2,2,4,500,104200,1)==500);
    assert(ly_clock_step(&c,1,2,2,4,500,104300,1)==500);
    fc_range black={0,0};
    fc_lyrics_ink ink=fc_lyrics_colors(0x888888,0xffffff,black);
    assert(ink.underline); /* inactive ink is brighter, not the active line */
}
static void assert_ly_ink(fc_range raw,int has){
    uint32_t tint=lv_color_to_u32(TC(IMAGE_TINT))&0xffffffu;
    uint32_t canvas=lv_color_to_u32(TC(CANVAS))&0xffffffu;
    fc_range range=has?fc_tint(raw,tint,LV_OPA_50):(fc_range){canvas,canvas};
    if(g_lyrics_ink.opacity)range=fc_tint(range,g_lyrics_ink.plate,g_lyrics_ink.opacity);
    assert(fc_ratio(g_lyrics_ink.active,range)>=4.49f);
    assert(fc_ratio(g_lyrics_ink.muted,range)>=4.49f);
}
static void render_lyrics(void){
    const uint32_t *old_palette=fixture_palette;
    if(!fixture_palette)fixture_palette=DEFAULT_DARK;
    lv_obj_t *root=fresh();lyrics_create(root);
    assert(lv_obj_get_child(root,0)==g_lyrics_bg);
    assert(lv_obj_has_flag(g_lyrics_bg,LV_OBJ_FLAG_HIDDEN));
    assert(!lv_obj_has_flag(g_lyrics_bg,LV_OBJ_FLAG_CLICKABLE));
    assert(!lv_obj_has_flag(g_lyrics_bg,LV_OBJ_FLAG_SCROLLABLE));
    assert(lv_obj_get_style_image_recolor_opa(g_lyrics_bg,0)==LV_OPA_50);
    /* Smooth synthetic blurred cover: no additional production blur pass. */
    unsigned low[3]={255,255,255},high[3]={0,0,0};
    for(int y=0;y<360;y++)for(int x=0;x<360;x++){
        double a=exp(-((x-85)*(x-85)+(y-85)*(y-85))/15000.0);
        double b=exp(-((x-270)*(x-270)+(y-260)*(y-260))/21000.0);
        sample_cover[y*360+x]=0xff000000u|((uint32_t)(45+190*a)<<16)|
            ((uint32_t)(45+100*a+50*b)<<8)|(uint32_t)(60+150*b);
        for(int i=0;i<3;i++){unsigned v=sample_cover[y*360+x]>>(i*8)&255;
            if(v<low[i])low[i]=v;if(v>high[i])high[i]=v;}
    }
    fc_range sample={low[0]|low[1]<<8|low[2]<<16,high[0]|high[1]<<8|high[2]<<16};
    assert(ly_bg_publish(g_lyrics_bg,&g_lyrics_bound_rev,&sample_cover_dsc,1));
    assert(!ly_bg_publish(g_lyrics_bg,&g_lyrics_bound_rev,&sample_cover_dsc,1));
    assert(ly_bg_publish(g_lyrics_bg,&g_lyrics_bound_rev,&sample_cover_dsc,2));
    assert(!lv_obj_has_flag(g_lyrics_bg,LV_OBJ_FLAG_HIDDEN));
    assert(lv_image_get_src(g_lyrics_bg)==&sample_cover_dsc);
    lyrics_apply_ink(sample,1);assert_ly_ink(sample,1);
    assert(show_timed("[00:00]A quiet night\n[00:04]The city lights\n[00:08]We follow the sound\n[00:12]Until the morning\n[00:16]A new day begins"));
    fixture_position=9000;lyrics_follow();assert(g_lcur==2);
    lv_obj_scroll_to_y(g_scroll,g_scroll_target,LV_ANIM_OFF);
    capture("lyrics-blur");
    assert(ly_bg_publish(g_lyrics_bg,&g_lyrics_bound_rev,NULL,0));
    assert(!ly_bg_publish(g_lyrics_bg,&g_lyrics_bound_rev,NULL,0));
    assert(lv_obj_has_flag(g_lyrics_bg,LV_OBJ_FLAG_HIDDEN));
    assert(lv_image_get_src(g_lyrics_bg)==NULL);
    lyrics_apply_ink((fc_range){0,0},0);assert_ly_ink((fc_range){0,0},0);
    capture("lyrics-no-cover");
    assert(ly_bg_publish(g_lyrics_bg,&g_lyrics_bound_rev,&sample_cover_dsc,2));
    assert(!lv_obj_has_flag(g_lyrics_bg,LV_OBJ_FLAG_HIDDEN));
    assert(g_lcur==2);
    /* Bounds include both black and white even on an adverse custom palette.
     * The global cover tint remains exactly 50%, including the fallback. */
    fc_range full={0,0xffffffu};
    lyrics_apply_ink(full,1);assert_ly_ink(full,1);
    for(int i=0;i<5;i++){
        lv_obj_t *label=lv_obj_get_child(g_lines_box,i);
        assert((lv_color_to_u32(lv_obj_get_style_text_color(label,0))&0xffffffu)==
            (i==g_lcur?g_lyrics_ink.active:g_lyrics_ink.muted));
    }
    for(int y=0;y<360;y++)for(int x=0;x<360;x++){
        unsigned v=(unsigned)(255*x/359);
        sample_cover[y*360+x]=0xff000000u|v<<16|v<<8|v;
    }
    lv_image_cache_drop(&sample_cover_dsc);
    capture("lyrics-extreme-cover");
    assert(lv_obj_get_style_image_recolor_opa(g_lyrics_bg,0)==LV_OPA_50);
    assert(ly_bg_publish(g_lyrics_bg,&g_lyrics_bound_rev,NULL,0));lv_image_cache_drop(&sample_cover_dsc);
    fixture_palette=old_palette;
    puts("lyrics backdrop: real layout, timed lines, hide, rebind and touch flags passed");
}
/* The real menu draw callback must match Home at zero and preserve
 * the unmodified theme canvas when fully dimmed or outside Halo. */
static void test_menu_dimming(void){
    for(int light=0;light<2;light++){
        fixture_light=light;
        fixture_palette=light?DEFAULT_LIGHT:DEFAULT_DARK;
        fixture_preset=0;
        for(size_t i=0;i<360u*360u;i++)sample_cover[i]=0xff808080u;
        lv_image_cache_drop(&sample_cover_dsc);
        lv_obj_t *page=fresh();
        lv_obj_add_event_cb(page,menu_art_draw,LV_EVENT_DRAW_MAIN_END,NULL);
        const int values[]={0,60,100};
        const int expected[]={light?191:64,light?230:26,light?255:0};
        for(int i=0;i<3;i++){
            s_menu_art_opa=menu_dim_opacity(values[i]);
            char name[48];snprintf(name,sizeof name,"menu-dim-%s-%d",light?"light":"dark",values[i]);
            capture(name);
            int rendered=(fb[180*360+180]>>16)&255;
            assert(abs(rendered-expected[i])<=2);
        }
        s_menu_art_opa=menu_dim_opacity(0);
        fixture_preset=1;
        capture(light?"menu-dim-other-light":"menu-dim-other-dark");
        assert(((fb[180*360+180]>>16)&255)==(light?255:0));
        lv_obj_remove_event_cb(page,menu_art_draw);
    }
    fixture_light=0;fixture_palette=NULL;fixture_preset=0;
    s_menu_art_opa=menu_dim_opacity(MENU_DIM_DEFAULT);
    lv_image_cache_drop(&sample_cover_dsc);
    puts("Menu backdrop: Home match, unchanged default, no-art endpoint and non-Halo bypass");
}

static void render_features(void){
    render_lyrics();
    render_immersive();
    if(!fixture_palette){
        lv_obj_t *page=fresh();fixture_home(page);
        lv_image_set_src(g_home_bg,&sample_cover_dsc);
        lv_obj_clear_flag(g_home_bg,LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_home_scrim,LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(g_home_scrim,lv_color_black(),0);
        lv_label_set_text(g_clock,"12:45");
        lv_label_set_text(g_np_title,"Orbit");lv_label_set_text(g_np_artist,"Luna");
        lv_image_set_src(g_np_art_img,&sample_cover_dsc);
        lv_image_set_scale(g_np_art_img,30);
        lv_obj_set_size(g_np_art_img,360,360);
        lv_obj_clear_flag(g_np_art_img,LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_np_thumb_glyph,LV_OBJ_FLAG_HIDDEN);
        capture("home-waveform");
        page=fresh();settings_create(page);
        lv_obj_add_event_cb(page,menu_art_draw,LV_EVENT_DRAW_MAIN_END,NULL);
        capture("settings-backdrop");
        if(!fixture_def){
            lv_obj_t *back=lv_obj_get_child(page,0),*title=lv_obj_get_child(page,1);
            lv_obj_set_pos(back,72,24);lv_obj_set_size(back,44,40);
            lv_obj_add_event_cb(back,header_back_deleted,LV_EVENT_DELETE,NULL);
            lv_obj_set_user_data(title,(void*)&theme_title_tag);
            lv_label_set_text(title,"Einstellungen");
            lv_obj_update_layout(page);
            ui_headers_fit(page);
            assert(!strcmp(lv_label_get_text(title),"Einstellungen"));
            assert(2*lv_obj_get_x(title)+lv_obj_get_width(title)==360);
            assert(lv_obj_get_height(title)<=lv_font_get_line_height(TF(HEADER))+3);
            lv_obj_t *list=lv_obj_get_child(page,2);
            lv_area_t bounds;lv_obj_get_coords(list,&bounds);assert(bounds.y2==359);
            capture("settings-de");
            lv_obj_clean(list);category_editor(list);
            lv_label_set_text(title,"Musikreihenfolge");ui_headers_fit(page);
            lv_obj_send_event(lv_obj_get_child(list,4),LV_EVENT_SHORT_CLICKED,NULL);
            lv_obj_send_event(lv_obj_get_child(list,0),LV_EVENT_SHORT_CLICKED,NULL);
            assert(category_order[0]=='p');
            capture("music-order");
            lv_obj_scroll_to_y(list,10000,LV_ANIM_OFF);
            lv_obj_t *reset=lv_obj_get_child(list,-1);
            lv_obj_get_coords(reset,&bounds);assert(bounds.y2<320 && bounds.y1>100);
            lv_obj_send_event(reset,LV_EVENT_SHORT_CLICKED,NULL);
            assert(!strcmp(category_order,music_default));
            capture("music-order-reset");
            lv_obj_delete(list);
            lv_label_set_text(title,"Musik");
            fixture_music(page);
            ui_headers_fit(page);
            lv_obj_get_coords(g_list,&bounds);assert(bounds.y2==359);
            capture("music-menu");
            lv_obj_t *podcast=lv_obj_get_child(g_list,4);
            lv_obj_send_event(podcast,LV_EVENT_LONG_PRESSED,NULL);
            assert(menu_target==CAT_RELEASE_PODCAST);
            menu_target=0;
            lv_obj_send_event(podcast,LV_EVENT_SHORT_CLICKED,NULL);
            assert(menu_target==CAT_RELEASE_PODCAST);
            lv_obj_scroll_to_y(g_list,10000,LV_ANIM_OFF);
            lv_obj_get_coords(lv_obj_get_child(g_list,-1),&bounds);
            assert(bounds.y2<320 && bounds.y1>100);
            capture("music-menu-end");
            lv_obj_remove_event_cb(page,menu_art_draw);
            page=fresh();settings_create(page);
            lv_obj_add_event_cb(page,menu_art_draw,LV_EVENT_DRAW_MAIN_END,NULL);
        }
        /* Verify a flat theme remains canvas-coloured, not a Halo card,
         * with an opaque fill after the theme pass. Keep its borders. */
        lv_obj_t *flat=lv_button_create(page);
        lv_obj_remove_style_all(flat);
        lv_obj_set_style_bg_opa(flat,LV_OPA_TRANSP,0);
        lv_obj_set_style_border_width(flat,1,0);
        settings_row_finish(flat,0);
        assert(lv_obj_get_style_bg_opa(flat,0)==LV_OPA_COVER);
        assert(lv_color_eq(lv_obj_get_style_bg_color(flat,0),TC(CANVAS)));
        assert(lv_obj_get_style_border_width(flat,0)==1);
        lv_obj_add_state(flat,LV_STATE_PRESSED);
        assert(lv_obj_get_style_bg_opa(flat,0)==LV_OPA_COVER);
        lv_obj_remove_state(flat,LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(flat,LV_OPA_TRANSP,0);
        settings_row_finish(flat,1); /* Stone owns its own solid drawn surface. */
        assert(lv_obj_get_style_bg_opa(flat,0)==LV_OPA_TRANSP);
        lv_obj_delete(flat);
        fixture_preset=1;
        assert(!theme_menu_release_backdrops());
        capture("settings-no-cover-backdrop");
        fixture_preset=0;
        assert(theme_menu_release_backdrops());
        lv_obj_remove_event_cb(page,menu_art_draw);
        page=fresh();
        lv_obj_t *library=lv_obj_create(page);lv_obj_add_flag(library,LV_OBJ_FLAG_HIDDEN);
        g_az_btn=alphabet_button(library,0);fixture_grid(library);
        lv_obj_set_pos(ui_header(page,"All Releases"),65,AW_TITLE_Y);library_wall_alphabet(page);
        active_screen=SCR_ALBUMWALL;
        lv_obj_t *az=lv_obj_get_child(page,-1);
        lv_obj_update_layout(page);
        assert(lv_obj_get_x(az)==158 && lv_obj_get_height(az)==44);
        assert(lv_obj_get_style_bg_opa(az,0)==LV_OPA_TRANSP);
        lv_font_glyph_dsc_t dash;
        assert(lv_font_get_glyph_dsc(TF(UI_14),&dash,0x2013,0) && !dash.is_placeholder);
        lv_obj_send_event(lv_obj_get_child(page,-1),LV_EVENT_CLICKED,NULL);
        assert(library_alphabet_open() && lv_obj_get_parent(g_grid)==page);
        capture("release-alphabet");
        library_alphabet_close();
        assert(!library_alphabet_open() && lv_obj_get_parent(g_grid)==library);
        active_screen=SCR_HOME;
        page=fresh();
        ui_header(page,"Orbit");
        lv_obj_t *row=panel(page,286,196);
        lv_obj_set_pos(row,30,70);
        static uint32_t pixels[148*148];
        static const lv_image_dsc_t cover={
            .header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_ARGB8888,.w=148,.h=148,.stride=592},
            .data_size=sizeof pixels,.data=(const uint8_t*)pixels
        };
        for(int y=0;y<148;y++)for(int x=0;x<148;x++)
            pixels[y*148+x]=sample_cover[(y*360/148)*360+x*360/148];
        /* Stand in for the cached backdrop using the device decoder's blur. */
        static uint16_t rgb[360*360*3];
        for(int i=0;i<360*360;i++)for(int c=0;c<3;c++)
            rgb[i*3+c]=((sample_cover[i]>>(8*c))&255)<<8;
        assert(!blur(rgb,360));
        for(int i=0;i<360*360;i++){
            sample_cover[i]=0xff000000;
            for(int c=0;c<3;c++)sample_cover[i]|=(uint32_t)(rgb[i*3+c]>>8)<<(8*c);
        }
        lv_image_cache_drop(&sample_cover_dsc);
        album_art_show(page,row,7,&cover,&sample_cover_dsc);
        lv_obj_t *artist=text(row,"Luna",240,16,1);
        lv_obj_align(artist,LV_ALIGN_TOP_MID,7,166);
        lv_obj_t *buttons=panel(page,286,52);
        lv_obj_set_pos(buttons,30,270);
        hdr_btn(buttons,16,LV_SYMBOL_PLAY " Play All",cat_cb);
        hdr_btn(buttons,156,LV_SYMBOL_SHUFFLE " Shuffle",cat_cb);
        capture("release-detail");
        album_art_clear();
        assert(!g_album_bg);
        fixture_preset=1;page=fresh();row=panel(page,286,196);
        album_art_show(page,row,7,&cover,&sample_cover_dsc);
        assert(!g_album_bg && lv_obj_get_child_count(row)==1);
        fixture_preset=0;
    }
    lv_obj_t *root=fresh();apps_create(root);
    /* The actual production app tile is the third built-in entry. */
    lv_obj_t *tile=lv_obj_get_child(apps_scroller(),2);
    assert(tile && !strcmp(lv_label_get_text(lv_obj_get_child(tile,1)),"Blackjack"));
    lv_font_glyph_dsc_t audio;assert(lv_font_get_glyph_dsc(theme_font_base(20),&audio,0xf001,0) && !audio.is_placeholder);
    lv_font_glyph_dsc_t hp;
    assert(lv_font_get_glyph_dsc(&bt_shortcut_font,&hp,0xe100,0) && hp.box_w==24 && hp.box_h==24 && !hp.is_placeholder);
    assert(lv_font_get_glyph_dsc(&bt_shortcut_font,&hp,0xe101,0) && hp.box_w==24 && hp.box_h==24 && !hp.is_placeholder);
    lv_obj_update_layout(root);
    lv_area_t grid,cap,buttons[2],glyphs[2];
    lv_obj_get_coords(apps_scroller(),&grid);
    lv_obj_get_coords(lv_obj_get_parent(lv_obj_get_parent(g_shortcut_icons[0])),&cap);
    assert(cap.y1==308 && cap.x2-cap.x1+1==360 && grid.y2<cap.y1);
    for(int slot=0;slot<2;slot++){
        lv_obj_get_coords(lv_obj_get_parent(g_shortcut_icons[slot]),&buttons[slot]);
        lv_obj_get_coords(g_shortcut_icons[slot],&glyphs[slot]);
        assert(buttons[slot].y1==308 && buttons[slot].y2==359);
        assert(buttons[slot].x2-buttons[slot].x1+1==100);
        assert(lv_obj_get_style_text_font(g_shortcut_icons[slot],0)==&bt_shortcut_font);
        /* All corners of the glyph box must fit both the physical circle
         * and the visible upper curve, including antialiased outlines. */
        for(int x=0;x<2;x++)for(int y=0;y<2;y++){
            int px=x?glyphs[slot].x2:glyphs[slot].x1;
            int py=y?glyphs[slot].y2:glyphs[slot].y1;
            int dx=px-180,dy=py-180,curve_y=py-(308+180);
            assert(dx*dx+dy*dy<180*180);
            assert(dx*dx+curve_y*curve_y<180*180);
        }
    }
    assert(buttons[0].x2+1==buttons[1].x1);
    assert((lv_color_to_u32(lv_obj_get_style_text_color(g_shortcut_icons[0],0))&0xffffffu)==
           (lv_color_to_u32(TC(STATUS_INFO))&0xffffffu));
    assert((lv_color_to_u32(lv_obj_get_style_text_color(g_shortcut_icons[1],0))&0xffffffu)==
           (lv_color_to_u32(TC(TEXT_PRIMARY))&0xffffffu));
    lv_obj_send_event(lv_obj_get_parent(g_shortcut_icons[0]),LV_EVENT_CLICKED,NULL);assert(shortcut_pressed==0);
    lv_obj_send_event(lv_obj_get_parent(g_shortcut_icons[1]),LV_EVENT_CLICKED,NULL);assert(shortcut_pressed==1);
    capture("apps-bluetooth-shortcuts");
    capture("apps-blackjack-entry");
    lv_obj_add_event_cb(root,menu_art_draw,LV_EVENT_DRAW_MAIN_END,NULL);
    capture("apps-backdrop");
    lv_obj_remove_event_cb(root,menu_art_draw);
    /* Initialize the game off the launcher, then invoke its production callback. */
    lv_obj_t *game_root=lv_obj_create(root);lv_obj_remove_style_all(game_root);
    lv_obj_set_size(game_root,360,360);blackjack_create(game_root);
    lv_obj_send_event(tile,LV_EVENT_CLICKED,NULL);assert(active_screen==SCR_BLACKJACK);
    root=fresh();started=0;blackjack_create(root);blackjack_open();
    assert(phase==BJ_UI_BET && lv_obj_has_flag(player_cards,LV_OBJ_FLAG_HIDDEN));
    uint8_t deck[52]={7,12,20,6,35,49,11,4};
    assert(bj_points_deal(&points,selected_bet));
    bj_deal(&game,deck);phase=BJ_UI_PLAY;refresh();
    assert(lv_obj_get_child_count(dealer_cards)==2);
    assert(lv_obj_get_child_count(player_cards)==2);
    assert(lv_obj_get_child_count(second_cards)==0);
    lv_font_glyph_dsc_t glyph;
    const uint32_t suit_codes[]={0x2660,0x2663,0x2665,0x2666};
    for(unsigned i=0;i<4;i++){
        assert(lv_font_get_glyph_dsc(&bj_suit_compact_font,&glyph,suit_codes[i],0) && glyph.box_w==12 && !glyph.is_placeholder);
        assert(lv_font_get_glyph_dsc(&bj_suit_large_font,&glyph,suit_codes[i],0) && glyph.box_w==24 && !glyph.is_placeholder);
    }
    capture("blackjack");
    track_state_t song={.have_track=1,.title="Orbit",.artist="Luna"};
    fixture_has_cover=1;blackjack_media_art();blackjack_media_update(&song,1,410);
    assert(!lv_obj_has_flag(media_cover,LV_OBJ_FLAG_HIDDEN));
    capture("blackjack-cover");
    fixture_has_cover=0;blackjack_media_art();blackjack_media_update(&song,1,420);
    assert(lv_obj_has_flag(media_cover,LV_OBJ_FLAG_HIDDEN));
    assert(bj_points_split(&points,&game));refresh();
    assert(lv_obj_get_child_count(player_cards)==2 && lv_obj_get_child_count(second_cards)==2);
    capture("blackjack-split");
    assert(lv_font_get_line_height(lv_obj_get_style_text_font(player_score,0))<=20);
    assert(!strncmp(lv_label_get_text(player_score),"> ",2));
    assert(strncmp(lv_label_get_text(second_score),"> ",2));
    if(!fixture_palette){fixture_accent=0xff6961;refresh();capture("blackjack-identical-red-accent");}
    bj_stand(&game);refresh();assert(!strncmp(lv_label_get_text(second_score),"> ",2));
    capture("blackjack-hand-two");
    if(!fixture_palette){fixture_light=1;fixture_accent=0xa50e18;root=fresh();blackjack_create(root);
        refresh();capture("blackjack-light-red-accent");fixture_light=0;fixture_accent=0xff375f;}
    lv_obj_update_layout(root);
    assert(!blackjack_scroller() && lv_obj_get_height(bj_body)==360);
    root=fresh();listening_stats_create(root);
    sqlite3 *d=open_db(1);assert(d);sqlite3_exec(d,"DELETE FROM LISTEN_LOG",NULL,NULL,NULL);
    assert(sqlite3_exec(d,"INSERT INTO LISTEN_LOG(AT,PATH,TITLE,ARTIST,ALBUM,MS,PLAYS) VALUES"
        "(strftime('%s','now'),'a','Dior 2001','RIN','Eros',86400000,320),"
        "(strftime('%s','now'),'b','Bros','RIN','Nimmerland',64800000,240),"
        "(strftime('%s','now'),'c','Fever','Example Artist','Example Album',36000000,120)",NULL,NULL,NULL)==SQLITE_OK);
    sqlite3_close(d);listening_stats_open();
    lv_obj_t *hours=lv_obj_get_child(listening_stats_scroller(),1);
    assert(hours && lv_obj_check_type(hours,&lv_label_class));
    uint32_t actual=lv_color_to_u32(lv_obj_get_style_text_color(hours,0))&0xffffffu;
    uint32_t canvas=lv_color_to_u32(TC(CANVAS))&0xffffffu;
    uint32_t accent=lv_color_to_u32(TC(ACCENT_PRIMARY))&0xffffffu;
    assert(contrast(actual,canvas)>=4.499);
    if(contrast(accent,canvas)>=4.5)assert(actual==accent);
    capture("listening-stats");
    lv_obj_scroll_to_y(listening_stats_scroller(),200,LV_ANIM_OFF);capture("listening-stats-albums");
    root=fresh();ui_header(root,"RIN");
    lv_obj_t *scroll=lv_obj_create(root);lv_obj_remove_style_all(scroll);lv_obj_set_pos(scroll,30,72);lv_obj_set_size(scroll,286,260);
    lv_obj_set_style_pad_bottom(scroll,44,0);lv_obj_set_flex_flow(scroll,LV_FLEX_FLOW_COLUMN);lv_obj_set_scroll_dir(scroll,LV_DIR_VER);
    const char *names[]={"Eros","Nimmerland","Kleinstadt","Genesis","Dior 2001","Bros","Monica Bellucci"};
    for(int i=0;i<7;i++){snprintf(demo[i].key.owner,MDB_STR,"RIN");snprintf(demo[i].key.album,MDB_STR,"%s",names[i]);demo[i].kind=i<3?RELEASE_ALBUM:i==3?RELEASE_EP:RELEASE_SINGLE;}
    artist_page_build(scroll,"RIN");
    assert(rows[0].n==3 && rows[1].n==1 && rows[2].n==3);
    for(int i=0;i<3;i++)assert(rc_key_equal(&rows[0].keys[i],&demo[i].key));
    assert(rc_key_equal(&rows[1].keys[0],&demo[3].key));
    for(int i=0;i<3;i++)assert(rc_key_equal(&rows[2].keys[i],&demo[4+i].key));
    for(int i=0;i<3;i++){if(rows[i].n>1){rows[i].cur=1;row_render(i);}
        for(int j=0;j<3;j++)if(rows[i].cards[j].idx>=0 && rows[i].cards[j].idx<rows[i].n)
            sample(&rows[i].cards[j],j==1?AP_W:42,AP_H,1+i*3+j,0);}
    sample(&portrait,AP_PORTRAIT,AP_PORTRAIT,7,1);
    capture("artist-top");
    lv_obj_scroll_to_y(scroll,233,LV_ANIM_OFF);capture("artist-albums-eps");
    lv_obj_scroll_to_y(scroll,413,LV_ANIM_OFF);capture("artist-eps-singles");
    online_n=1;online_selected=-1;
    snprintf(online_choices[0].title,sizeof online_choices[0].title,"File:Example musician live.jpg");
    snprintf(online_choices[0].author,sizeof online_choices[0].author,"Example photographer");
    snprintf(online_choices[0].license,sizeof online_choices[0].license,"CC BY 4.0");
    online_draw();lv_obj_scroll_to_view_recursive(online_panel,LV_ANIM_OFF);capture("artist-online-results");
    online_pixels=malloc(AP_PORTRAIT*AP_PORTRAIT*4);assert(online_pixels);
    memcpy(online_pixels,portrait.pixels,AP_PORTRAIT*AP_PORTRAIT*4);
    online_selected=0;online_draw();assert(online_image);lv_obj_scroll_to_view_recursive(online_panel,LV_ANIM_OFF);capture("artist-online-confirm");
    lv_obj_delete(page); /* implicit teardown (e.g. UI rebuild) */
    assert(!page && !parent && !portrait.pixels);
    for(int i=0;i<AP_ROWS;i++)assert(!rows[i].keys && !rows[i].cards[1].pixels);
    puts("feature layout and navigation checks passed");
}

static void test_stats_checkpoints(void){
    sqlite3 *db=open_db(1);assert(db);
    assert(sqlite3_exec(db,"DELETE FROM LISTEN_LOG",NULL,NULL,NULL)==SQLITE_OK);sqlite3_close(db);
    ls_event first={.path="test",.title="Checkpoint",.at=ls_period_start(time(NULL),1),.ms=100};
    pending[pending_n++]=first;persist(1000);assert(!pending_n);
    first.ms=200;first.play=1;pending[pending_n++]=first;persist(2000);assert(!pending_n);
    first.at=ls_period_start(time(NULL),2);first.ms=50;first.play=0;
    pending[pending_n++]=first;persist(3000);assert(!pending_n);
    db=open_db(0);assert(db);sqlite3_stmt *result=NULL;
    assert(sqlite3_prepare_v2(db,"SELECT COUNT(*),SUM(MS),SUM(PLAYS) FROM LISTEN_LOG",-1,&result,NULL)==SQLITE_OK);
    assert(sqlite3_step(result)==SQLITE_ROW&&sqlite3_column_int(result,0)==2&&
           sqlite3_column_int(result,1)==350&&sqlite3_column_int(result,2)==1);
    sqlite3_finalize(result);sqlite3_close(db);
}
static void render_coverflow_captions(void){
    for(fixture_size=0;fixture_size<3;fixture_size++){
        lv_obj_t *root=fresh();lv_obj_set_pos(ui_header(root,"All Releases"),65,AW_TITLE_Y);
        library_wall_alphabet(root);
        lv_obj_t *cover=panel(root,148,148);lv_obj_align(cover,LV_ALIGN_TOP_MID,0,AW_COVER_Y);
        lv_obj_set_style_bg_color(cover,TC(ART_WALL_FRONT),0);lv_obj_set_style_bg_opa(cover,LV_OPA_COVER,0);
        lv_obj_t *title=text(root,"",AW_NAME_W,16,0),*owner=text(root,"",AW_ARTIST_W,14,1);
        aw_fit_caption(title,"A very long release title with a\nsecond line and an extended edition subtitle",AW_NAME_H,THEME_FONT_USER_18,THEME_FONT_USER_16);
        aw_fit_caption(owner,"An equally long artist name from the music library",AW_ARTIST_H,THEME_FONT_USER_16,THEME_FONT_USER_14);
        lv_obj_align(title,LV_ALIGN_TOP_MID,0,AW_NAME_Y);lv_obj_align(owner,LV_ALIGN_TOP_MID,0,AW_ARTIST_Y);
        lv_obj_update_layout(root);
        assert(lv_obj_get_content_height(title)==lv_font_get_line_height(lv_obj_get_style_text_font(title,0)));
        assert(lv_obj_get_content_height(owner)==lv_font_get_line_height(lv_obj_get_style_text_font(owner,0)));
        assert(!strchr(lv_label_get_text(title),'\n'));
        char image[32];snprintf(image,sizeof image,"coverflow-captions-%d",fixture_size);capture(image);
    }
    fixture_size=1;
}
int main(void){
    mkdir("screenshots",0755);lv_init();display=lv_display_create(360,360);
    lv_display_set_color_format(display,LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(display,fb,NULL,sizeof fb,LV_DISPLAY_RENDER_MODE_FULL);lv_display_set_flush_cb(display,flush);

    test_lyrics_lifecycle();
    test_artist_sprite();
    test_stats_checkpoints();
    test_menu_dimming();
    render_features();
    for(unsigned i=0;i<sizeof fixture_themes/sizeof fixture_themes[0];i++)for(int light=0;light<2;light++){
        char prefix[64];snprintf(prefix,sizeof prefix,"%s-%s-",fixture_themes[i].name,light?"light":"dark");
        fixture_prefix=prefix;fixture_light=light;
        fixture_preset=i;
        fixture_palette=light?fixture_themes[i].light:fixture_themes[i].dark;
        fixture_def=theme_def_find(fixture_themes[i].name);
        uint32_t bg=fixture_palette[THEME_CLR_CANVAS];
        assert(contrast(bg,fixture_palette[THEME_CLR_TEXT_PRIMARY])>=4.5);
        assert(contrast(bg,fixture_palette[THEME_CLR_STATUS_DANGER_STRONG])>=3.0);
        printf("Theme matrix: %s\n",prefix);
        render_features();
        render_coverflow_captions();
    }
    lv_display_delete(display);lv_deinit();return 0;
}
