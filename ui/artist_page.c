/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "artist_page.h"
#include "artist_page_logic.h"
#include "artist_online.h"
#include "procrun.h"
#include "wifi.h"
#include "ui_dialog.h"
#include "release_catalog.h"
#include "screens.h"
#include "theme.h"
#include "theme_kit.h"
#include "indic.h"
#include "art.h"
#include "artcache.h"
#include "sdio.h"
#include "ui_wake.h"
#include "albumwall_round.h"
#include <pthread.h>
#include <fcntl.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Four independent compact Cover Flow strips. Only current and neighbours
 * of visible strips are decoded, one request at a time. No background timer. */
#define AP_W 96
#define AP_GAP 2
#define AP_REFL 18
#define AP_H (AP_W+AP_GAP+AP_REFL)
#define AP_ROWS 5
#define AP_CARDS 3
#define AP_PORTRAIT 80
#define AP_SRC 148
#define AP_SPRITE_CACHE 6
#define AP_COV "/tmp/artist-page-cover.bmp"
#define AP_THUMB "/tmp/artist-page-thumb.bmp"
#define AP_BG "/tmp/artist-page-bg.bmp"
#define AP_DIR "/tmp/sdcard/.diskos/artists"
typedef struct {
    lv_obj_t *im,*blank;
    lv_image_dsc_t desc;
    uint8_t *pixels;
    int idx,asked;
    uint32_t retry_at;
} ap_card;
typedef struct {
    lv_obj_t *body,*label,*counter;
    mdb_album_key_t *keys;
    int n,cur;
    ap_card cards[AP_CARDS];
    int pressed;
    lv_point_t start;
    int last_x,velocity,slide;
    uint32_t last_tick;
} ap_row;
static ap_row rows[AP_ROWS];
/* Page-local bounded cache of previously rendered size variants.
 * No SD writes, no extra decode worker, at most 6*96*116*4 bytes. */
static struct {uint8_t *pixels;int row,idx,w;unsigned stamp;} sprites[AP_SPRITE_CACHE];
static unsigned sprite_stamp;
static void sprites_clear(void){
    for(int i=0;i<AP_SPRITE_CACHE;i++){free(sprites[i].pixels);sprites[i].pixels=NULL;}
    sprite_stamp=0;
}
static uint8_t *sprite_take(int row,int idx,int w){
    for(int i=0;i<AP_SPRITE_CACHE;i++)if(sprites[i].pixels&&sprites[i].row==row&&sprites[i].idx==idx&&sprites[i].w==w){
        uint8_t *p=sprites[i].pixels;sprites[i].pixels=NULL;return p;
    }
    return NULL;
}
static void sprite_save(int row,int idx,int w,uint8_t *p){
    if(!p)return;
    int slot=0;
    for(int i=0;i<AP_SPRITE_CACHE;i++){
        if(!sprites[i].pixels||(sprites[i].row==row&&sprites[i].idx==idx&&sprites[i].w==w)){slot=i;break;}
        if(sprites[i].stamp<sprites[slot].stamp)slot=i;
    }
    free(sprites[slot].pixels);sprites[slot].pixels=p;sprites[slot].row=row;
    sprites[slot].idx=idx;sprites[slot].w=w;sprites[slot].stamp=++sprite_stamp;
}
static void strip_slide(void *var,int32_t x){
    ap_row *r=var;
    if(x==r->slide)return;
    r->slide=x;
    for(int i=0;i<AP_CARDS;i++){
        if(r->cards[i].im)lv_obj_set_style_translate_x(r->cards[i].im,x,0);
        if(r->cards[i].blank)lv_obj_set_style_translate_x(r->cards[i].blank,x,0);
    }
}
static ap_card portrait;
static lv_obj_t *page,*parent,*sections,*status;
static char artist[MDB_STR],saved_artist[MDB_STR];
static mdb_album_key_t saved_key[AP_ROWS];
static int saved_valid[AP_ROWS],saved_y,saved_mode=-1;
static int indexed,waiting,mode;
static unsigned ac_gen;
static uint64_t page_lib,page_media;
static atomic_uint generation;
static atomic_int done,job_cancel;
static pthread_t worker;
static int busy;
static unsigned portrait_revision;
/* Online search is user-initiated, independent of normal cover decoding.
 * A single cancellable worker holds no card lease during network I/O. */
static lv_obj_t *online_panel;
static lv_obj_t *online_image;
static lv_image_dsc_t online_desc;
static unsigned char *online_bytes,*online_pixels;
static size_t online_size;
static ao_candidate online_choices[AO_RESULTS];
static int online_n,online_selected=-1,online_active;
static pthread_t online_thread;
static atomic_int online_cancel,online_done;
static atomic_uint online_handle;
static struct {
    unsigned gen;
    uint64_t media,lib;
    int action,result;
    char name[MDB_STR];
    ao_candidate selected,results[AO_RESULTS];
    unsigned char *bytes,*pixels;
    size_t size;
} online_job;
extern int sd_write_begin(void);
extern void sd_write_end(void);
static struct {
    unsigned gen,portrait_revision;
    uint64_t lib,media;
    int row,slot,idx,w,radius,portrait,n;
    char paths[6][TRACK_PATH_MAX];
    char name[MDB_STR];
    uint8_t *pixels;
    int retry;
} job;
static int release_row(enum release_kind kind){
    switch(kind){
    case RELEASE_ALBUM:return 0;
    case RELEASE_EP:return 1;
    case RELEASE_SINGLE:return 2;
    case RELEASE_PODCAST:return 4;
    case RELEASE_UNKNOWN:case RELEASE_CONFLICT:return 3;
    default:return -1;
    }
}
static const char *headings[AP_ROWS]={"Albums","EPs","Singles","Unclassified","Podcasts"};

static lv_obj_t *text(lv_obj_t *p,const char *s,int w,int size,int muted){
    lv_obj_t *l=indic_label_create(p);
    lv_label_set_text(l,s);lv_obj_set_width(l,w);
    lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(l,size==20?TF(USER_20):size==16?TF(USER_16):TF(USER_14),0);
    lv_obj_set_style_text_color(l,muted?TC(TEXT_MUTED):TC(TEXT_PRIMARY),0);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_clear_flag(l,LV_OBJ_FLAG_CLICKABLE);kit_keep(l);return l;
}
static lv_obj_t *panel(lv_obj_t *p,int w,int h){
    lv_obj_t *o=lv_obj_create(p);lv_obj_remove_style_all(o);lv_obj_set_size(o,w,h);
    lv_obj_clear_flag(o,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);kit_keep(o);return o;
}
static void drop(ap_card *c){
    if(c->im){lv_image_set_src(c->im,NULL);lv_obj_add_flag(c->im,LV_OBJ_FLAG_HIDDEN);}
    if(c->blank)lv_obj_clear_flag(c->blank,LV_OBJ_FLAG_HIDDEN);
    if(c->pixels)lv_image_cache_drop(&c->desc);
    free(c->pixels);c->pixels=NULL;memset(&c->desc,0,sizeof c->desc);c->asked=0;c->retry_at=0;
}
static void install(ap_card *c,uint8_t *pixels,int w,int h){
    drop(c);c->pixels=pixels;c->asked=1;
    c->desc.header.magic=LV_IMAGE_HEADER_MAGIC;c->desc.header.cf=LV_COLOR_FORMAT_ARGB8888;
    c->desc.header.w=w;c->desc.header.h=h;c->desc.header.stride=w*4;
    c->desc.data=pixels;c->desc.data_size=(uint32_t)w*h*4;
    lv_image_set_src(c->im,&c->desc);lv_obj_clear_flag(c->im,LV_OBJ_FLAG_HIDDEN);lv_obj_add_flag(c->blank,LV_OBJ_FLAG_HIDDEN);
}
static void make_card(ap_card *c,lv_obj_t *p,int x,int y,int w,int h,int radius){
    c->idx=-1;c->blank=panel(p,w,h);
    lv_obj_set_pos(c->blank,x,y);
    lv_obj_set_style_bg_color(c->blank,TC(ART_WALL_FRONT),0);lv_obj_set_style_bg_opa(c->blank,LV_OPA_COVER,0);
    lv_obj_set_style_radius(c->blank,radius,0);
    c->im=lv_image_create(p);lv_obj_set_pos(c->im,x,y);
    lv_obj_clear_flag(c->im,LV_OBJ_FLAG_CLICKABLE);lv_obj_add_flag(c->im,LV_OBJ_FLAG_HIDDEN);
}
static int job_current(void){
    return !atomic_load_explicit(&job_cancel,memory_order_acquire) &&
        job.gen==atomic_load_explicit(&generation,memory_order_acquire) &&
        job.lib==ipc_library_epoch() && job.media==sd_io_generation() && sd_io_allowed();
}
static uint8_t *read_sprite(const char *path,int w,int is_portrait,int radius){
    if(w<=0 || w>AP_W)return NULL;
    FILE *f=fopen(path,"rb");if(!f)return NULL;
    unsigned char b[54];uint8_t *src=NULL,*out=NULL;
    if(fread(b,1,54,f)!=54 || b[0]!='B' || b[1]!='M')goto end;
    uint32_t off=b[10]|(uint32_t)b[11]<<8|(uint32_t)b[12]<<16|(uint32_t)b[13]<<24;
    if(b[18]!=AP_SRC || b[19] || b[20] || b[21] || b[22]!=AP_SRC || b[23] || b[24] || b[25] ||
        b[28]!=24 || b[29] || b[30] || b[31] || b[32] || b[33] || off<54 || off>4096)goto end;
    src=malloc(AP_SRC*AP_SRC*3);
    int h=is_portrait?AP_PORTRAIT:AP_W,oh=is_portrait?h:AP_H;
    out=calloc((size_t)w*oh,4);
    if(!src || !out || fseek(f,(long)off,SEEK_SET) || fread(src,1,AP_SRC*AP_SRC*3,f)!=AP_SRC*AP_SRC*3){
        free(out);out=NULL;goto end;
    }
    /* The source column is identical for every row. Precompute it once
     * instead of performing thousands of divisions for each cover. */
    unsigned col[AP_W];
    for(int x=0;x<w;x++)col[x]=(unsigned)(x*AP_SRC/w)*3;
    int dim=!is_portrait && w!=AP_W;
    for(int y=0;y<h;y++){
        const uint8_t *row=src+(AP_SRC-1-y*AP_SRC/h)*AP_SRC*3;
        uint8_t *d=out+y*w*4;
        for(int x=0;x<w;x++,d+=4){
            const uint8_t *s=row+col[x];
            for(int k=0;k<3;k++)d[k]=(uint8_t)(dim?s[k]*174/256:s[k]);
            d[3]=255;
        }
    }
    if(!is_portrait)for(int y=0;y<AP_REFL;y++)for(int x=0;x<w;x++){
        uint8_t *d=out+((h+AP_GAP+y)*w+x)*4;
        memcpy(d,out+((h-1-y)*w+x)*4,3);d[3]=(uint8_t)(64-64*y/(AP_REFL-1));
    }
    aw_round_sprite(out,w,h,is_portrait?0:AP_GAP,is_portrait?0:AP_REFL,radius);
end:
    free(src);fclose(f);return out;
}
static int portrait_file(char *out,size_t cap,const char *name){
    if(!name[0] || !strcmp(name,".") || !strcmp(name,"..") || strchr(name,'/') || strchr(name,'\\'))return 0;
    static const char *ext[]={"jpg","jpeg","png","bmp"};
    for(unsigned i=0;i<sizeof ext/sizeof ext[0];i++){
        int n=snprintf(out,cap,AP_DIR "/%s.%s",name,ext[i]);struct stat st;
        if(n>0 && (size_t)n<cap && !lstat(out,&st) && S_ISREG(st.st_mode) && st.st_size>0 && st.st_size<=8L*1024*1024)return 1;
    }
    return 0;
}
static uint8_t *decode_portrait(const unsigned char *data,size_t size,int radius,int *retry){
    char dir[]="/tmp/.diskos-portrait-XXXXXX";
    if(!mkdtemp(dir))return NULL;
    char input[96],cover[96],thumb[96],bg[96];
    snprintf(input,sizeof input,"%s/input",dir);snprintf(cover,sizeof cover,"%s/cover.bmp",dir);
    snprintf(thumb,sizeof thumb,"%s/thumb.bmp",dir);snprintf(bg,sizeof bg,"%s/bg.bmp",dir);
    int fd=open(input,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    uint8_t *pixels=NULL;
    if(fd>=0){
        size_t at=0;
        while(at<size){
            ssize_t n=write(fd,data+at,size-at);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)break;
            at+=(size_t)n;
        }
        if(close(fd)==0&&at==size){
            ui_decode_lock();unsigned token;
            int rc=ui_decode_speculative(&token)?art_make_image_exact(input,cover,thumb,bg,3,token):-2;
            ui_decode_unlock();
            if(rc==0)pixels=read_sprite(cover,AP_PORTRAIT,1,radius);
            if(rc==-2&&retry)*retry=1;
        }
    }
    unlink(input);unlink(cover);unlink(thumb);unlink(bg);rmdir(dir);
    return pixels;
}
static void *load(void *unused){
    (void)unused;
    if(job_current() && sd_io_begin()){
        if(job.portrait){
            char path[TRACK_PATH_MAX];
            unsigned char *managed=NULL;size_t size=0;
            int state=ao_managed_read("/tmp/sdcard",job.name,&managed,&size);
            if(state==1&&job_current())job.pixels=decode_portrait(managed,size,job.radius,&job.retry);
            if(state==0&&portrait_file(path,sizeof path,job.name) && job_current()){
                ui_decode_lock();unsigned token;
                int rc=ui_decode_speculative(&token) && job_current()?art_make_image_exact(path,AP_COV,AP_THUMB,AP_BG,3,token):-2;
                ui_decode_unlock();
                if(rc==0 && job_current())job.pixels=read_sprite(AP_COV,job.w,1,job.radius);
                if(rc==-2)job.retry=1;
            }
            free(managed);
        }else for(int i=0;i<job.n && !job.pixels && job_current();i++){
            if(!job.paths[i][0])continue;
            art_resolution proof;
            ui_decode_lock();unsigned token;
            int rc=ui_decode_speculative(&token) && job_current()?
                artcache_resolve_cover(job.paths[i],AP_COV,AP_THUMB,AP_BG,3,token,NULL,&proof):-2;
            ui_decode_unlock();
            if(rc==-2){job.retry=1;break;}
            if(rc==0 && job_current() && artcache_resolution_current(job.paths[i],&proof))
                job.pixels=read_sprite(AP_COV,job.w,0,job.radius);
        }
        sd_io_end();
    }
    unlink(AP_COV);unlink(AP_THUMB);unlink(AP_BG);
    atomic_store_explicit(&done,1,memory_order_release);ui_notify(UI_WAKE_ART);return NULL;
}
static void online_stop(void){
    if(online_active&&!atomic_exchange(&online_cancel,1)){
        unsigned h=atomic_load(&online_handle);if(h)proc_cancel(h);
        if(online_job.action==2)art_spec_cancel();
    }
}
static int online_current(void){
    return !atomic_load(&online_cancel)&&online_job.gen==atomic_load(&generation)&&
        online_job.media==sd_io_media_generation()&&online_job.lib==ipc_library_epoch()&&sd_io_allowed();
}
static void *online_work(void *unused){
    (void)unused;online_job.result=online_job.action==1?-1:0;
    if(online_current()){
        if(online_job.action==1)
            online_job.result=ao_search(online_job.name,online_job.results,&online_handle,&online_cancel);
        else if(online_job.action==2){
            if(ao_download(&online_job.selected,&online_job.bytes,&online_job.size,&online_handle,&online_cancel)&&online_current())
                online_job.pixels=decode_portrait(online_job.bytes,online_job.size,AP_PORTRAIT/2,NULL);
            online_job.result=online_job.pixels!=NULL;
        }else if(sd_io_begin()){
            if(online_current()&&sd_write_begin()){
                if(online_current())online_job.result=ao_managed_store("/tmp/sdcard",online_job.name,
                    online_job.action==3?&online_job.selected:NULL,online_job.bytes,online_job.size);
                sd_write_end();
            }
            sd_io_end();
        }
    }
    atomic_store_explicit(&online_done,1,memory_order_release);ui_notify(UI_WAKE_ART);return NULL;
}
static void online_release_preview(void){
    if(online_image){lv_obj_delete(online_image);online_image=NULL;}
    if(online_pixels)lv_image_cache_drop(&online_desc);
    free(online_bytes);free(online_pixels);online_bytes=online_pixels=NULL;online_size=0;
}
static void online_message(const char *msg){
    if(!online_panel)return;
    lv_obj_clean(online_panel);
    online_image=NULL;
    lv_obj_t *l=text(online_panel,msg,250,14,1);
    lv_label_set_long_mode(l,LV_LABEL_LONG_WRAP);lv_obj_set_height(l,LV_SIZE_CONTENT);
    lv_obj_clear_flag(online_panel,LV_OBJ_FLAG_HIDDEN);
}
static void online_draw(void);
static void online_start(int op);
static void online_choose(lv_event_t *e){
    int i=(int)(intptr_t)lv_event_get_user_data(e);
    if(!online_active&&i>=0&&i<online_n){online_selected=i;online_start(2);}
}
static void online_action(lv_event_t *e);
static void online_draw(void){
    if(!online_panel)return;
    if(online_selected<0){
        online_message("Choose the matching artist photo. Search results can show other people.");
        for(int i=0;i<online_n;i++){
            ao_candidate *c=&online_choices[i];
            ui_menu_list_row(online_panel,c->title+5,c->license,">",THEME_CLR_TEXT_PRIMARY,
                online_choose,(void*)(intptr_t)i,"artist.online.choose");
        }
    }else{
        ao_candidate *c=&online_choices[online_selected];
        online_message(c->title+5);
        if(online_pixels){
            online_desc=(lv_image_dsc_t){.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_ARGB8888,
                .w=AP_PORTRAIT,.h=AP_PORTRAIT,.stride=AP_PORTRAIT*4},.data_size=AP_PORTRAIT*AP_PORTRAIT*4,.data=online_pixels};
            online_image=lv_image_create(online_panel);lv_image_set_src(online_image,&online_desc);kit_keep(online_image);
        }
        char credit[380];snprintf(credit,sizeof credit,"%s / %s",c->author,c->license);
        lv_obj_t *l=text(online_panel,credit,250,14,1);
        lv_label_set_long_mode(l,LV_LABEL_LONG_WRAP);lv_obj_set_height(l,LV_SIZE_CONTENT);
        if(online_pixels)ui_menu_list_row(online_panel,portrait.pixels?"Replace portrait":"Save this portrait","Credit saved on SD",">",THEME_CLR_TEXT_PRIMARY,
                                        online_action,(void*)(intptr_t)4,"artist.online.save");
        ui_menu_list_row(online_panel,"Back to results",NULL,">",THEME_CLR_TEXT_PRIMARY,
                         online_action,(void*)(intptr_t)6,"artist.online.back");
    }
    ui_menu_list_row(online_panel,"Cancel",NULL,NULL,THEME_CLR_TEXT_PRIMARY,
                     online_action,(void*)(intptr_t)5,"artist.online.cancel");
    kit_pass(lv_obj_get_parent(parent));
}
static void online_start(int op){
    if(online_active){ui_toast("Portrait request busy");return;}
    if(op<=2&&wifi_connectivity()!=1){ui_toast("Connect to Wi-Fi first");return;}
    if(!artist[0]||!sd_io_allowed()){ui_toast("Portrait unavailable");return;}
    memset(&online_job,0,sizeof online_job);
    online_job.gen=atomic_load(&generation);online_job.media=sd_io_media_generation();online_job.lib=ipc_library_epoch();
    online_job.action=op;snprintf(online_job.name,sizeof online_job.name,"%s",artist);
    if(op==2||op==3){
        if(online_selected<0||online_selected>=online_n)return;
        online_job.selected=online_choices[online_selected];
    }
    if(op==3){if(!online_bytes)return;online_job.bytes=online_bytes;online_job.size=online_size;}
    atomic_store(&online_cancel,0);atomic_store(&online_done,0);atomic_store(&online_handle,0);
    if(pthread_create(&online_thread,NULL,online_work,NULL)!=0){ui_toast("Portrait worker unavailable");return;}
    if(op==3){online_bytes=NULL;online_size=0;}
    online_release_preview();
    online_active=1;
    online_message(op==1?"Searching Wikimedia Commons...":op==2?"Loading image preview...":op==3?"Saving portrait...":"Removing portrait...");
    if(op<=2)ui_menu_list_row(online_panel,"Cancel",NULL,NULL,THEME_CLR_TEXT_PRIMARY,
                            online_action,(void*)(intptr_t)5,"artist.online.cancel");
    kit_pass(lv_obj_get_parent(parent));
}
static void online_action(lv_event_t *e){
    int op=(int)(intptr_t)lv_event_get_user_data(e);
    if(op==3)online_start(1);
    else if(op==4)online_start(3);
    else if(op==5){online_stop();online_release_preview();online_selected=-1;online_n=0;lv_obj_add_flag(online_panel,LV_OBJ_FLAG_HIDDEN);}
    else if(op==6){online_release_preview();online_selected=-1;online_draw();}
    else if(op==8)online_start(4);
}
static void online_poll(int visible_page){
    if(!online_active)return;
    if(!visible_page)online_stop();
    if(!atomic_load_explicit(&online_done,memory_order_acquire))return;
    pthread_join(online_thread,NULL);online_active=0;
    if(!visible_page||!online_panel||!online_current())goto end;
    if(online_job.action==1){
        online_n=online_job.result>0?online_job.result:0;online_selected=-1;
        if(online_n){memcpy(online_choices,online_job.results,(size_t)online_n*sizeof *online_choices);online_draw();}
        else online_message(online_job.result<0?"Online search unavailable":"No licensed portraits found");
    }else if(online_job.action==2){
        if(online_job.result==1){
            online_pixels=online_job.pixels;online_job.pixels=NULL;
            online_bytes=online_job.bytes;online_job.bytes=NULL;online_size=online_job.size;
            online_draw();
        }else{online_selected=-1;ui_toast("Image preview unavailable");online_draw();}
    }else if(online_job.result!=0){
        /* An earlier decode can still finish after the portrait was saved or removed. */
        portrait_revision++;
        online_n=0;online_selected=-1;drop(&portrait);
        online_message(online_job.result==-1?"Check portrait after SD error":online_job.action==3?"Portrait saved":"Portrait removed");
    }else online_message("Could not update portrait");
end:
    free(online_job.bytes);free(online_job.pixels);online_job.bytes=online_job.pixels=NULL;
}
static void remember(void){
    if(!page)return;
    snprintf(saved_artist,sizeof saved_artist,"%s",artist);saved_mode=mode;
    if(parent)saved_y=lv_obj_get_scroll_y(parent);
    for(int i=0;i<AP_ROWS;i++)if(rows[i].n && rows[i].cur>=0 && rows[i].cur<rows[i].n){
        saved_key[i]=rows[i].keys[rows[i].cur];saved_valid[i]=1;
    }else if(indexed) saved_valid[i]=0;
}
void artist_page_clear(void){
    if(!page)return;
    remember();online_stop();online_release_preview();online_panel=NULL;online_n=0;online_selected=-1;
    atomic_fetch_add_explicit(&generation,1,memory_order_release);
    if(busy && !atomic_exchange_explicit(&job_cancel,1,memory_order_acq_rel))art_spec_cancel();
    drop(&portrait);sprites_clear();
    for(int i=0;i<AP_ROWS;i++){
        lv_anim_delete(&rows[i],strip_slide);
        for(int j=0;j<AP_CARDS;j++)drop(&rows[i].cards[j]);
        free(rows[i].keys);memset(&rows[i],0,sizeof rows[i]);
    }
    memset(&portrait,0,sizeof portrait);page=parent=sections=status=NULL;indexed=waiting=0;
}
/* LVGL sends DELETE before deleting children, including on a full theme/UI
 * rebuild. Detach sprite descriptors and invalidate any worker before that. */
static void page_deleted(lv_event_t *e){
    if(lv_event_get_target(e)==page)artist_page_clear();
}
static void row_render(int row){
    ap_row *r=&rows[row];if(!r->n)return;
    for(int j=0;j<AP_CARDS;j++){
        ap_card *c=&r->cards[j];int idx=r->cur+j-1;
        if(c->idx!=idx){
            int w=j==1?AP_W:42;
            if(c->pixels){
                /* Disconnect the LVGL descriptor before transferring buffer ownership. */
                uint8_t *p=c->pixels;
                lv_image_set_src(c->im,NULL);lv_image_cache_drop(&c->desc);
                c->pixels=NULL;sprite_save(row,c->idx,w,p);
            }
            drop(c);c->idx=idx;
            if(idx>=0&&idx<r->n){
                uint8_t *p=sprite_take(row,idx,w);
                if(p)install(c,p,w,AP_H);
            }
        }
        if(idx<0 || idx>=r->n){lv_obj_add_flag(c->blank,LV_OBJ_FLAG_HIDDEN);lv_obj_add_flag(c->im,LV_OBJ_FLAG_HIDDEN);}
        else if(c->pixels){lv_obj_clear_flag(c->im,LV_OBJ_FLAG_HIDDEN);lv_obj_add_flag(c->blank,LV_OBJ_FLAG_HIDDEN);}
        else{lv_obj_clear_flag(c->blank,LV_OBJ_FLAG_HIDDEN);lv_obj_add_flag(c->im,LV_OBJ_FLAG_HIDDEN);}
    }
    lv_label_set_text(r->label,r->keys[r->cur].album);
    char b[40];snprintf(b,sizeof b,"%d / %d",r->cur+1,r->n);lv_label_set_text(r->counter,b);
}
static void strip_settle(ap_row *r,int from){
    lv_anim_delete(r,strip_slide);
    if(!from){strip_slide(r,0);return;}
    strip_slide(r,from);
    lv_anim_t a;lv_anim_init(&a);lv_anim_set_var(&a,r);lv_anim_set_exec_cb(&a,strip_slide);
    lv_anim_set_values(&a,from,0);lv_anim_set_duration(&a,from>32||from<-32?220:150);
    lv_anim_set_path_cb(&a,lv_anim_path_ease_out);lv_anim_start(&a);
}
static void move(int row,int delta){
    ap_row *r=&rows[row];int next=ap_step(r->cur,r->n,delta);
    if(next==r->cur){strip_settle(r,r->slide);return;}
    int from=r->slide+(next>r->cur?68:-68);
    r->cur=next;row_render(row);
    strip_settle(r,from);
}
static void strip_event(lv_event_t *e){
    int row=(int)(intptr_t)lv_event_get_user_data(e);
    ap_row *r=&rows[row];lv_event_code_t code=lv_event_get_code(e);
    lv_indev_t *in=lv_indev_active();lv_point_t p;
    if(code==LV_EVENT_PRESS_LOST){if(r->pressed)strip_settle(r,r->slide);r->pressed=0;return;}
    if(!in)return;
    lv_indev_get_point(in,&p);
    uint32_t now=lv_tick_get();
    if(code==LV_EVENT_PRESSED){
        lv_anim_delete(r,strip_slide);strip_slide(r,0);
        r->start=p;r->pressed=1;r->last_x=p.x;r->last_tick=now;r->velocity=0;return;
    }
    int dx=p.x-r->start.x,dy=p.y-r->start.y;
    if(code==LV_EVENT_PRESSING&&r->pressed){
        int horizontal=abs(dx)>12&&abs(dx)>2*abs(dy);
        if(horizontal)r->pressed=2;
        if(r->pressed==2){
            uint32_t elapsed=now-r->last_tick;
            if(elapsed>=16&&p.x!=r->last_x){
                r->velocity=elapsed<=100?(p.x-r->last_x)*100/(int)elapsed:0;
                r->last_x=p.x;r->last_tick=now;
            }
            int offset=dx<-68?-68:dx>68?68:dx;
            if((offset>0&&r->cur==0)||(offset<0&&r->cur==r->n-1))offset/=4;
            strip_slide(r,offset);
        }
        return;
    }
    if(code!=LV_EVENT_RELEASED || !r->pressed)return;
    r->pressed=0;
    if(p.x<0 || p.x>=360 || p.y<0 || p.y>=360 || !r->n){strip_settle(r,r->slide);return;}
    lv_area_t a;lv_obj_get_coords(r->body,&a);
    int op=ap_release_action(dx,dy,p.x-a.x1);
    if((op==AP_BACK||op==AP_FORWARD)&&abs(dx)>30){
        move(row,-ap_fling_steps(dx,now-r->last_tick<=100?r->velocity:0));
    }else if(op==AP_BACK)move(row,-1);else if(op==AP_FORWARD)move(row,1);
    else if(op==AP_OPEN){mdb_album_key_t key=r->keys[r->cur];library_artist_page_release(&key);}
    else strip_settle(r,r->slide);
}
static void action(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    int op=(int)(intptr_t)lv_event_get_user_data(e);
    if(op==2){library_artist_page_all();return;}
    if(op==3){
        if(online_active){ui_toast("Portrait request busy");return;}
        online_release_preview();online_n=0;online_selected=-1;
        online_message("Artist portrait");
        ui_menu_list_row(online_panel,"Search Wikimedia Commons",NULL,">",THEME_CLR_TEXT_PRIMARY,
                         online_action,(void*)(intptr_t)3,"artist.online.search");
        if(portrait.pixels)ui_menu_list_row(online_panel,"Remove current portrait",NULL,NULL,THEME_CLR_TEXT_PRIMARY,
                                         online_action,(void*)(intptr_t)8,"artist.online.remove");
        ui_menu_list_row(online_panel,"Close",NULL,NULL,THEME_CLR_TEXT_PRIMARY,
                         online_action,(void*)(intptr_t)5,"artist.online.close");
        kit_pass(lv_obj_get_parent(parent));return;
    }
    mdb_plan_t plan;if(!mdb_artist_view_plan(artist,&plan)){ui_toast("Couldn't play artist");return;}
    ui_set_workmode(op);
    int ok=ui_play_plan(&plan,plan.ids[op?rand()%plan.count:0]);mdb_plan_free(&plan);
    if(ok)screen_show(SCR_NOWPLAYING);
}
static void btn(lv_obj_t *p,int x,int y,int w,const char *s,int op){
    lv_obj_t *b=lv_button_create(p);lv_obj_remove_style_all(b);kit_button(b);
    lv_obj_set_pos(b,x,y);lv_obj_set_size(b,w,44);lv_obj_set_style_radius(b,10,0);
    lv_obj_set_style_bg_color(b,TC(SURFACE_RAISED),0);lv_obj_set_style_bg_opa(b,LV_OPA_COVER,0);
    lv_obj_set_style_bg_color(b,TC(SURFACE_PRESSED),LV_STATE_PRESSED);
    lv_obj_t *l=text(b,s,w-6,16,0);lv_obj_center(l);
    ui_on(b,action,LV_EVENT_CLICKED,(void*)(intptr_t)op,"artist.action",UI_CORE);
}
static void build_rows(const rc_release *all,int n){
    mdb_album_key_t *matches=NULL;
    if(!mdb_ui_read_begin()){lv_label_set_text(status,"Library busy - reopen");waiting=0;return;}
    int m=mdb_artist_release_keys(artist,&matches);mdb_ui_read_end();
    if(m<0){lv_label_set_text(status,"Library busy - reopen");waiting=0;return;}
    /* Partition in two passes over the catalog, not two per category.
     * Preserve the original catalog order and exact-sized allocations. */
    int counts[AP_ROWS]={0},incomplete=0;
    for(int j=0;m>0 && j<n;j++){
        int i=release_row(all[j].kind);
        if(i>=0 && bsearch(&all[j].key,matches,(size_t)m,sizeof *matches,ap_key_cmp))counts[i]++;
    }
    for(int i=0;i<AP_ROWS;i++)if(counts[i]){
        rows[i].keys=malloc((size_t)counts[i]*sizeof *rows[i].keys);
        if(!rows[i].keys)incomplete=1;
    }
    for(int j=0;m>0 && j<n;j++){
        int i=release_row(all[j].kind);
        if(i>=0 && rows[i].keys && bsearch(&all[j].key,matches,(size_t)m,sizeof *matches,ap_key_cmp))
            rows[i].keys[rows[i].n++]=all[j].key;
    }
    for(int i=0;i<AP_ROWS;i++){
        ap_row *r=&rows[i];
        if(!r->n)continue;
        if(saved_valid[i])for(int j=0;j<r->n;j++)if(rc_key_equal(&r->keys[j],&saved_key[i])){r->cur=j;break;}
        lv_obj_t *heading=text(sections,headings[i],266,16,0);kit_section(heading);
        r->body=panel(sections,286,160);lv_obj_add_flag(r->body,LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(r->body,LV_OBJ_FLAG_GESTURE_BUBBLE);
        int radius=theme_coverflow_radius()*AP_W/AP_SRC;
        if(radius<0)radius=0;
        if(radius>AP_W/2)radius=AP_W/2;
        make_card(&r->cards[0],r->body,42,4,42,AP_W,radius*42/AP_W);
        make_card(&r->cards[2],r->body,202,4,42,AP_W,radius*42/AP_W);
        make_card(&r->cards[1],r->body,95,0,AP_W,AP_W,radius);
        r->label=text(r->body,"",246,16,0);lv_obj_align(r->label,LV_ALIGN_TOP_MID,0,AP_H+2);
        r->counter=text(r->body,"",246,14,1);lv_obj_align(r->counter,LV_ALIGN_TOP_MID,0,AP_H+25);
        lv_obj_add_event_cb(r->body,strip_event,LV_EVENT_PRESSED,(void*)(intptr_t)i);
        lv_obj_add_event_cb(r->body,strip_event,LV_EVENT_PRESSING,(void*)(intptr_t)i);
        lv_obj_add_event_cb(r->body,strip_event,LV_EVENT_RELEASED,(void*)(intptr_t)i);
        lv_obj_add_event_cb(r->body,strip_event,LV_EVENT_PRESS_LOST,(void*)(intptr_t)i);
        row_render(i);
    }
    free(matches);waiting=0;indexed=1;
    if(incomplete)lv_label_set_text(status,"Some releases unavailable - reopen");
    else if(lv_obj_get_child_count(sections)>1)lv_obj_add_flag(status,LV_OBJ_FLAG_HIDDEN);
    else lv_label_set_text(status,"No releases found");
    kit_pass(lv_obj_get_parent(parent));
    lv_obj_update_layout(parent);lv_obj_scroll_to_y(parent,saved_y,LV_ANIM_OFF);
}
void artist_page_build(lv_obj_t *list,const char *name){
    mode=mdb_artist_mode();
    if(strcmp(saved_artist,name) || saved_mode!=mode){saved_y=0;memset(saved_valid,0,sizeof saved_valid);}
    snprintf(artist,sizeof artist,"%s",name);parent=list;
    page_lib=ipc_library_epoch();page_media=sd_io_media_generation();
    page=panel(list,286,LV_SIZE_CONTENT);lv_obj_add_event_cb(page,page_deleted,LV_EVENT_DELETE,NULL);
    lv_obj_set_flex_flow(page,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(page,6,0);
    lv_obj_t *header=panel(page,286,92);
    make_card(&portrait,header,103,0,AP_PORTRAIT,AP_PORTRAIT,AP_PORTRAIT/2);
    lv_obj_t *initial=text(portrait.blank,"?",AP_PORTRAIT,20,0);
    char init[5]={0};
    if(name[0]){
        unsigned char ch=(unsigned char)name[0];int n=ch<128?1:(ch&224)==192?2:(ch&240)==224?3:4;
        for(int i=0;i<n && name[i];i++)init[i]=name[i];
        if(ch>='a' && ch<='z')init[0]=(char)(ch-32);
        lv_label_set_text(initial,init);
    }
    lv_obj_center(initial);
    lv_obj_t *actions=panel(page,286,140);
    btn(actions,17,0,122,"Play All",0);btn(actions,147,0,122,"Shuffle",1);
    btn(actions,17,48,252,"All Songs",2);
    btn(actions,17,96,252,"Artist portrait",3);
    online_panel=panel(page,266,LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(online_panel,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(online_panel,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(online_panel,6,0);
    lv_obj_add_flag(online_panel,LV_OBJ_FLAG_HIDDEN);
    sections=panel(page,286,LV_SIZE_CONTENT);lv_obj_set_flex_flow(sections,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(sections,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(sections,6,0);
    status=text(sections,"Reading releases...",260,14,1);
    ac_gen=artcache_gen();release_catalog_retry();
    const rc_release *all=NULL;int n=release_catalog_get(&all);
    if(n>=0)build_rows(all,n);else {waiting=n==-2;if(!waiting)lv_label_set_text(status,"Release index unavailable");}
}
static int visible(lv_obj_t *o){
    if(!o || !parent)return 0;
    lv_area_t a,b;lv_obj_get_coords(o,&a);lv_obj_get_coords(parent,&b);
    return a.y2>=b.y1 && a.y1<=b.y2;
}
static void submit(int row,int slot,ap_card *card){
    memset(&job,0,sizeof job);
    job.gen=atomic_load_explicit(&generation,memory_order_acquire);job.lib=page_lib;job.media=sd_io_generation();
    job.row=row;job.slot=slot;job.idx=card->idx;job.portrait=row<0;
    job.portrait_revision=portrait_revision;
    job.w=row<0?AP_PORTRAIT:slot==1?AP_W:42;
    job.radius=row<0?AP_PORTRAIT/2:theme_coverflow_radius()*AP_W/AP_SRC;
    if(job.radius<0)job.radius=0;
    if(job.radius>AP_W/2)job.radius=AP_W/2;
    if(row>=0)job.radius=job.radius*job.w/AP_W;
    if(row<0)snprintf(job.name,sizeof job.name,"%s",artist);
    else{
        if(!mdb_ui_read_begin()){card->retry_at=lv_tick_get()+2000u;return;}
        int ids[6];int n=mdb_album_key_song_ids(&rows[row].keys[card->idx],ids,6);
        if(n>6)n=6;
        int retry=n<0;
        for(int i=0;i<n;i++){
            int found=mdb_song_path(ids[i],job.paths[job.n],TRACK_PATH_MAX);
            if(found>0)job.n++;else if(found<0)retry=1;
        }
        mdb_ui_read_end();
        if(retry){card->retry_at=lv_tick_get()+2000u;return;}
        if(!job.n){card->asked=1;return;}
    }
    atomic_store_explicit(&job_cancel,0,memory_order_release);
    atomic_store_explicit(&done,0,memory_order_relaxed);
    if(pthread_create(&worker,NULL,load,NULL)==0){busy=1;card->asked=1;}
    else card->retry_at=lv_tick_get()+2000u;
}
void artist_page_poll(int lit){
    int visible_page=page && lit && screen_current()==SCR_LIBRARY;
    online_poll(visible_page);
    if(busy && !visible_page && !atomic_exchange_explicit(&job_cancel,1,memory_order_acq_rel))art_spec_cancel();
    if(busy && atomic_load_explicit(&done,memory_order_acquire)){
        pthread_join(worker,NULL);busy=0;
        if(page && job.gen==atomic_load_explicit(&generation,memory_order_acquire) &&
           (!job.portrait || job.portrait_revision==portrait_revision)){
            ap_card *c=job.row<0?&portrait:&rows[job.row].cards[job.slot];
            if(c->idx==job.idx && c->im){
                int valid=job_current();
                if(valid && job.pixels){install(c,job.pixels,job.w,job.portrait?AP_PORTRAIT:AP_H);job.pixels=NULL;}
                else {c->asked=valid && !job.retry;c->retry_at=c->asked?0:lv_tick_get()+2000u;}
            }
        }
        free(job.pixels);job.pixels=NULL;
    }
    if(!visible_page || !sd_io_allowed())return;
    if(page_lib!=ipc_library_epoch() || page_media!=sd_io_media_generation()){
        library_refresh();return;
    }
    if(waiting){
        const rc_release *all=NULL;int n=release_catalog_get(&all);
        if(n>=0)build_rows(all,n);
        else if(n!=-2){waiting=0;lv_label_set_text(status,"Release index unavailable");}
    }
    if(busy||online_active)return;
    unsigned g=artcache_gen();
    if(g!=ac_gen){ac_gen=g;sprites_clear();for(int i=0;i<AP_ROWS;i++)for(int j=0;j<AP_CARDS;j++)if(!rows[i].cards[j].pixels)rows[i].cards[j].asked=0;}
    uint32_t now=lv_tick_get();
    if(!portrait.asked && (!portrait.retry_at || (int32_t)(now-portrait.retry_at)>=0) && visible(portrait.blank)){submit(-1,0,&portrait);return;}
    if(!indexed)return;
    static const int order[]={1,0,2};
    for(int i=0;i<AP_ROWS;i++)if(rows[i].n && visible(rows[i].body))
        for(int k=0;k<AP_CARDS;k++){
            int j=order[k];ap_card *c=&rows[i].cards[j];
            if(c->idx>=0 && c->idx<rows[i].n && !c->asked && (!c->retry_at || (int32_t)(now-c->retry_at)>=0)){submit(i,j,c);return;}
        }
}
