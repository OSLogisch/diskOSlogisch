#include "indic.h"
#include "albumwall_round.h"
#include "albumwall_pose.h"
#include "albumwall_layout.h"
#include "albumwall_labels.h"
#include "theme_kit.h"
#include "playlist_cover.h"
#include <sys/stat.h>
/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "screens.h"
#include "theme.h"
#include "sdio.h"
#include "musicdb.h"
#include "release_catalog.h"
extern int library_open_release(const mdb_album_key_t *key);
#include "artcache.h"
#include "art.h"
#include "config.h"
#include "ui_wake.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include <pthread.h>

/* Album Wall: an Apple-style COVER FLOW that FLOWS. The centred album faces the viewer; the covers to
 * each side are angled (an affine squash, dimmed) with a faded reflection. A swipe slides the whole strip
 * one album over, with the two covers changing orientation cross-fading between a "facing" and a "turned"
 * pose. No GPU: each cover is decoded once and BAKED into two ready-to-blit sprites (a 148px facing sprite
 * and a 64px turned sprite, reflection included), kept in an LRU + prefetched in a window - so the flow
 * animation only translates + blends static bitmaps (no per-frame transforms) and stays smooth. Covers
 * come from the art cache (a track from the album must have been played); un-cached albums show a dark
 * placeholder. Tap the centre to play, long-press to open its tracks (dispatched from main.c). */

/* The active theme's front radius is captured on the UI thread. Themes
 * relaunch the UI; neither the worker nor the animation consults LVGL. */
static int g_aw_radius;
#define AW_SRC    148      /* cached cover native size (must match artcache's c.bmp) */
#define AW_REFL   AW_REFLECTION       /* reflection height */
#define AW_GAP    2        /* gap between a cover and its reflection */
#define AW_SPR_H  (AW_SRC + AW_GAP + AW_REFL)   /* 182: baked sprite height (cover + gap + reflection) */
#define AW_SIDE_W 64       /* turned (side) sprite width */
#define AW_DIM    174      /* side brightness: RGB * 174/256 ~= 0.68 */
#define AW_CARDS  9        /* rendered cards: bases -4..+4 (buffers for entering/leaving) */
#define AW_LRU    13       /* baked sprites resident (9 visible span + prefetch) */
#define AW_PREFETCH 5      /* decode this far each side while browsing */

/* slot centres at integer positions -2..+2; the strip interpolates between them */
static const float SLOT_X[5] = { 52, 90, 180, 270, 308 };

static lv_obj_t *g_root;
static lv_obj_t *g_front[AW_CARDS];   /* facing sprite widget per card */
static lv_obj_t *g_side[AW_CARDS];    /* turned sprite widget per card */
static lv_obj_t *g_initial;
static lv_obj_t *g_name, *g_artist, *g_counter;

static char  (*g_names)[MDB_STR];
static char  (*g_artists)[MDB_STR];
static int    *g_counts;
static long *g_playlist_ids;
static int g_playlist_mode, g_requested_mode;
static int g_release_mode=-1,g_requested_release=-1,g_release_wait;
static mdb_album_key_t *g_keys,g_release_selected[RELEASE_CONFLICT];
static int g_release_have[RELEASE_CONFLICT];
static long g_selected_playlist;
static int     g_names_cap = 0;   /* allocated catalogue entries (grows with the library) */
static int     g_aw_inited = 0;   /* one-time blank-sprite + LRU init done */
static int     g_nalb;
static int     g_cur;
static char    g_selected[MDB_STR];
static float    g_off;                /* strip offset during a step animation (0 at rest) */
static int      g_animating;
static uint32_t g_tickctr;

/* a baked cover: facing sprite (front) + turned sprite (side), each cover + reflection */
typedef struct {
    int      idx;
    int      has_cover;
    int      asked;
    uint8_t *fbuf;                     /* AW_SRC   * AW_SPR_H * 4 ARGB */
    uint8_t *sbuf;                     /* AW_SIDE_W* AW_SPR_H * 4 ARGB */
    lv_image_dsc_t fdsc, sdsc;
    uint32_t tick;
} sprite_t;
static sprite_t g_lru[AW_LRU];
static sprite_t g_blank;               /* dark placeholder (no art) */

/* ---- decode + bake ------------------------------------------------------------------------------ */
static int aw_read_bmp(const char *path, uint8_t *buf){
    FILE *f = fopen(path, "rb"); if(!f) return -1;
    uint8_t hdr[54]; if(fread(hdr,1,54,f)!=54){ fclose(f); return -1; }
    uint32_t off = hdr[10]|(hdr[11]<<8)|(hdr[12]<<16)|((uint32_t)hdr[13]<<24);
    int w = hdr[18]|(hdr[19]<<8), h = hdr[22]|(hdr[23]<<8), bpp = hdr[28]|(hdr[29]<<8);
    uint32_t comp = hdr[30]|(hdr[31]<<8)|(hdr[32]<<16)|((uint32_t)hdr[33]<<24);
    if(w!=AW_SRC || h!=AW_SRC || bpp!=24 || comp!=0){ fclose(f); return -1; }
    uint8_t row[AW_SRC*3];
    if(fseek(f, off, SEEK_SET)!=0){ fclose(f); return -1; }
    for(int yy=0; yy<AW_SRC; yy++){
        if(fread(row,1,AW_SRC*3,f)!=(size_t)(AW_SRC*3)){ fclose(f); return -1; }
        uint8_t *d = buf + (AW_SRC-1-yy)*AW_SRC*4;
        for(int x=0;x<AW_SRC;x++){ d[x*4]=row[x*3]; d[x*4+1]=row[x*3+1]; d[x*4+2]=row[x*3+2]; d[x*4+3]=0xFF; }
    }
    fclose(f); return 0;
}
static void aw_set_dsc(lv_image_dsc_t *d, uint8_t *buf, int w, int h){
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = LV_COLOR_FORMAT_ARGB8888; d->header.w = w; d->header.h = h; d->header.stride = w*4;
    d->data = buf; d->data_size = (uint32_t)w*h*4;
}
static inline int refl_alpha(int y){ return 64 - (64*y)/(AW_REFL-1); }   /* 64 -> 0 */

/* facing sprite: cover rows, a transparent gap, then the mirrored+faded reflection */
static void aw_bake_front(const uint8_t *src, uint8_t *f,int radius){
    for(int y=0;y<AW_SRC;y++) memcpy(f + y*AW_SRC*4, src + y*AW_SRC*4, AW_SRC*4);   /* cover, opaque */
    memset(f + AW_SRC*AW_SRC*4, 0, AW_GAP*AW_SRC*4);                                /* gap */
    for(int y=0;y<AW_REFL;y++){
        const uint8_t *s = src + (AW_SRC-1-y)*AW_SRC*4; int a = refl_alpha(y);
        uint8_t *d = f + (AW_SRC+AW_GAP+y)*AW_SRC*4;
        for(int x=0;x<AW_SRC;x++){ d[x*4]=s[x*4]; d[x*4+1]=s[x*4+1]; d[x*4+2]=s[x*4+2]; d[x*4+3]=(uint8_t)a; }
    }
    aw_round_sprite(f, AW_SRC, AW_SRC, AW_GAP, AW_REFL, radius);
}
/* turned sprite: horizontally squashed 148->64 + dimmed, same cover/gap/reflection structure */
static void aw_bake_side(const uint8_t *src, uint8_t *s,int radius){
    for(int y=0;y<AW_SRC;y++){
        const uint8_t *sr = src + y*AW_SRC*4; uint8_t *d = s + y*AW_SIDE_W*4;
        for(int dx=0;dx<AW_SIDE_W;dx++){
            const uint8_t *p = sr + (dx*AW_SRC/AW_SIDE_W)*4;
            d[dx*4+0]=(uint8_t)(p[0]*AW_DIM>>8); d[dx*4+1]=(uint8_t)(p[1]*AW_DIM>>8);
            d[dx*4+2]=(uint8_t)(p[2]*AW_DIM>>8); d[dx*4+3]=0xFF;
        }
    }
    memset(s + AW_SRC*AW_SIDE_W*4, 0, AW_GAP*AW_SIDE_W*4);
    for(int y=0;y<AW_REFL;y++){
        const uint8_t *sr = src + (AW_SRC-1-y)*AW_SRC*4; int a = refl_alpha(y);
        uint8_t *d = s + (AW_SRC+AW_GAP+y)*AW_SIDE_W*4;
        for(int dx=0;dx<AW_SIDE_W;dx++){
            const uint8_t *p = sr + (dx*AW_SRC/AW_SIDE_W)*4;
            d[dx*4+0]=(uint8_t)(p[0]*AW_DIM>>8); d[dx*4+1]=(uint8_t)(p[1]*AW_DIM>>8);
            d[dx*4+2]=(uint8_t)(p[2]*AW_DIM>>8); d[dx*4+3]=(uint8_t)a;
        }
    }
    aw_round_sprite(s, AW_SIDE_W, AW_SRC, AW_GAP, AW_REFL, radius);
}

/* Same handoff as the sharp-cover worker: private pixels, mutex, UI poll. */
static pthread_mutex_t g_wmu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_wcv = PTHREAD_COND_INITIALIZER;
static unsigned g_wgen, g_wac_gen;              /* g_wac_gen: artcache_gen() when the request was made */
static int g_wstarted, g_wbusy, g_wwant, g_wready, g_widx;
static char g_wpaths[6][TRACK_PATH_MAX];
static int g_wn, g_wradius;
static long long g_wcover_uid;
static sprite_t g_wres;
static unsigned g_wres_gen, g_wres_ac_gen;
static uint64_t g_wlibrary,g_wmedia,g_wres_library,g_wres_media;
/* Cover Flow pins as whole-path keys (artcache_pin_key), not path copies: 96 x TRACK_PATH_MAX would be 96 KiB of BSS.
 * A key collision only protects one extra picture; a cut path copy could never match the full database path. */
static uint64_t g_wall_pins[96];
static unsigned g_wall_pin_next;

static void aw_pixels_free(sprite_t *sp){
    free(sp->fbuf); free(sp->sbuf); sp->fbuf = sp->sbuf = NULL;
}
static void aw_cancel(void){
    /* Invalidate the wall request BEFORE cancelling the decoder token.
     * Otherwise a worker could capture a new token for the old request. */
    pthread_mutex_lock(&g_wmu);
    g_wgen++;
    if(g_wwant) g_wbusy = 0;
    g_wwant = 0;
    aw_pixels_free(&g_wres); g_wready = 0;
    pthread_mutex_unlock(&g_wmu);
    art_spec_cancel();
}
static int aw_request_current(unsigned gen){
    pthread_mutex_lock(&g_wmu);int current=gen==g_wgen;pthread_mutex_unlock(&g_wmu);
    return current;
}
static void *aw_worker(void *arg){
    (void)arg;
    for(;;){
        int n, idx, radius; unsigned gen, ac_gen; uint64_t library,media;
        long long cover_uid;
        /* heap, not this worker's stack: 6 x TRACK_PATH_MAX; on failure the request publishes "no cover" (n = 0) */
        char (*paths)[TRACK_PATH_MAX];
        pthread_mutex_lock(&g_wmu);
        while(!g_wwant) pthread_cond_wait(&g_wcv, &g_wmu);
        paths = malloc(sizeof g_wpaths);
        if(paths) memcpy(paths, g_wpaths, sizeof g_wpaths);
        n = paths ? g_wn : 0; idx = g_widx; gen = g_wgen; ac_gen = g_wac_gen;
        library=g_wlibrary; media=g_wmedia; cover_uid=g_wcover_uid; radius=g_wradius;
        g_wwant = 0;
        pthread_mutex_unlock(&g_wmu);
        sprite_t sp = { .idx = idx, .asked = 1 };
        /* Keep the pixel scratch off the worker stack now that demand resolution
         * can nest SQLite and decoder frames beneath this caller. */
        uint8_t *src=malloc(AW_SRC*AW_SRC*4);
        /* Explicit custom cover first, then the same album-art resolver used
         * by the album wall, for up to six playlist members. */
        int custom = 0;
        if(src && cover_uid>0 && sd_io_begin()){
            char path[128];
            for(int ext=0;ext<PLAYLIST_COVER_EXTS;ext++){
                if(!playlist_cover_path(path,sizeof path,cover_uid,ext)) break;
                struct stat sb;
                if(lstat(path,&sb)!=0 || !S_ISREG(sb.st_mode) ||
                   sb.st_size<=0 || sb.st_size>(8L<<20)) continue;
                if(!aw_request_current(gen)){sp.asked=0;break;}
                ui_decode_lock();
                unsigned token;
                /* Read the decoder token first, then recheck wall identity.
                 * A concurrent cancellation either fails the wall check or
                 * invalidates the token before the decoder can publish. */
                int rc=!ui_decode_speculative(&token) || !aw_request_current(gen) ? -2 :
                    art_make_image_exact(path,"/tmp/wall-cover.bmp","/tmp/wall-thumb.bmp","/tmp/wall-bg.bmp",3,token);
                ui_decode_unlock();
                if(rc==-2){ sp.asked=0; break; }
                if(rc==0 && media==sd_io_generation() && library==ipc_library_epoch() &&
                   aw_read_bmp("/tmp/wall-cover.bmp",src)==0){ custom=1; break; }
            }
            sd_io_end();
        }
        if(custom){
            sp.fbuf=malloc(AW_SRC*AW_SPR_H*4); sp.sbuf=malloc(AW_SIDE_W*AW_SPR_H*4);
            if(sp.fbuf && sp.sbuf){ aw_bake_front(src,sp.fbuf,radius); aw_bake_side(src,sp.sbuf,radius); sp.has_cover=1; }
            else aw_pixels_free(&sp);
        }
        for(int i=0;src && !custom && sp.asked && i<n;i++){
            pthread_mutex_lock(&g_wmu);
            int stale = gen != g_wgen;
            pthread_mutex_unlock(&g_wmu);
            if(stale) break;
            if(!paths[i][0]) continue;
            if(!sd_io_begin()) break;
            const char *cov="/tmp/wall-cover.bmp",*thumb="/tmp/wall-thumb.bmp",*bg="/tmp/wall-bg.bmp";
            art_resolution proof;
            if(!aw_request_current(gen)){sd_io_end();sp.asked=0;break;}
            ui_decode_lock();
            unsigned token;
            int rc=!ui_decode_speculative(&token) || !aw_request_current(gen) ? -2 : artcache_resolve_cover(paths[i],cov,thumb,bg,3,token,NULL,&proof);
            ui_decode_unlock();
            int loaded=rc==0 && media==sd_io_generation() && library==ipc_library_epoch() &&
                artcache_resolution_current(paths[i],&proof) && aw_read_bmp(cov,src)==0;
            sd_io_end();
            if(rc==-2){ sp.asked=0; break; }
            if(!loaded) continue;
            sp.fbuf = malloc(AW_SRC*AW_SPR_H*4); sp.sbuf = malloc(AW_SIDE_W*AW_SPR_H*4);
            if(sp.fbuf && sp.sbuf){
                aw_bake_front(src, sp.fbuf,radius); aw_bake_side(src, sp.sbuf,radius); sp.has_cover = 1;
            }else aw_pixels_free(&sp);
            break;
        }
        free(src); free(paths);
        pthread_mutex_lock(&g_wmu);
        g_wbusy = 0;
        if(gen == g_wgen){ g_wres = sp; g_wres_gen = gen; g_wres_ac_gen = ac_gen; g_wres_library=library; g_wres_media=media; g_wready = 1; }
        else aw_pixels_free(&sp);
        pthread_mutex_unlock(&g_wmu);
        ui_notify(UI_WAKE_ART); /* durable worker mailbox is published before waking the UI */
    }
    return NULL;
}
/* Detach borrowers and decoder caches before changing or freeing a slot. */
static void aw_drop(sprite_t *sp){
    for(int c=0;c<AW_CARDS;c++){
        if(g_front[c] && lv_image_get_src(g_front[c]) == &sp->fdsc) lv_image_set_src(g_front[c], NULL);
        if(g_side[c] && lv_image_get_src(g_side[c]) == &sp->sdsc) lv_image_set_src(g_side[c], NULL);
    }
    lv_image_cache_drop(&sp->fdsc); lv_image_cache_drop(&sp->sdsc);
    aw_pixels_free(sp); memset(sp, 0, sizeof *sp); sp->idx = -1;
}
/* is this album currently on screen (a card)? Such entries must never be evicted while their image
 * widget still points at their pixel buffer, or the prefetch would swap the cover under a visible card. */
static int aw_visible(int idx){
    if(g_nalb <= 0 || idx < 0) return 0;
    int d = ((idx - g_cur) % g_nalb + g_nalb) % g_nalb;   /* circular distance 0..g_nalb-1 */
    int half = AW_CARDS/2;
    return d <= half || d >= g_nalb - half;
}
static sprite_t *aw_sprite(int idx){
    for(int i=0;i<AW_LRU;i++)
        if(g_lru[i].idx == idx){ g_lru[i].tick = ++g_tickctr; return &g_lru[i]; }
    sprite_t *lru = NULL;
    for(int i=0;i<AW_LRU;i++){                              /* evict the oldest NON-visible entry */
        if(aw_visible(g_lru[i].idx)) continue;
        if(!lru || g_lru[i].tick < lru->tick) lru = &g_lru[i];
    }
    if(!lru) lru = &g_lru[0];                               /* unreachable: AW_LRU > visible span */
    aw_drop(lru); lru->idx = idx; lru->tick = ++g_tickctr;
    return lru;
}

/* ---- flow geometry ------------------------------------------------------------------------------ */
static int aw_wrap(int idx){ return ((idx % g_nalb) + g_nalb) % g_nalb; }
static float aw_xmap(float p){
    if(p <= -2) return SLOT_X[0] + (p + 2) * (SLOT_X[1]-SLOT_X[0]);
    if(p >=  2) return SLOT_X[4] + (p - 2) * (SLOT_X[4]-SLOT_X[3]);
    int i = (int)floorf(p) + 2; if(i<0) i=0; if(i>3) i=3;
    float frac = p - floorf(p);
    return SLOT_X[i] + (SLOT_X[i+1]-SLOT_X[i]) * frac;
}
/* render one card at continuous position epos (0 = centre). */
static void aw_render_card(int c){
    float epos = c - (AW_CARDS/2) + g_off;
    lv_obj_t *fi = g_front[c], *si = g_side[c];
    float a = fabsf(epos);
    if((g_nalb==1 && c!=AW_CARDS/2) || a > 2.75f){aw_hide(fi);aw_hide(si);return;}

    int album = aw_wrap(g_cur + (c - AW_CARDS/2));
    sprite_t *sp = aw_sprite(album); if(!sp || !sp->has_cover) sp = &g_blank;
    int fade = 255;
    if(a > 2.25f){ fade = (int)((2.75f - a)/0.5f * 255); if(fade<0) fade=0; }
    int fo, so;
    if(a <= 1.0f){ fo = (int)((1.0f - a)*255); so = (int)(a*255); }
    else { fo = 0; so = 255; }
    fo = fo*fade/255; so = so*fade/255;
    float x = aw_xmap(epos);
    aw_render_pose(fi,&sp->fdsc,(int)(x - AW_SRC/2),AW_COVER_Y,fo);
    aw_render_pose(si,&sp->sdsc,(int)(x - AW_SIDE_W/2),AW_SIDE_Y,so);
}
static const char *aw_name(int i){return g_release_mode>=0?g_keys[i].album:g_names[i];}
static const char *aw_artist(int i){return g_release_mode>=0?g_keys[i].owner:g_artists[i];}
static int aw_catalogue_ready(void){return g_release_mode>=0?g_keys!=NULL:g_names!=NULL;}
static void aw_labels(void){
    if(g_nalb<=0) return;
    sprite_t *c = aw_sprite(g_cur);
    if(c && !c->has_cover){
        char in[8]={0}; const char *nm=aw_name(g_cur);
        if(nm && nm[0]){ unsigned char c0=(unsigned char)nm[0];
            int len=(c0<0x80)?1:((c0>>5)==0x6)?2:((c0>>4)==0xE)?3:((c0>>3)==0x1E)?4:1;
            for(int i=0;i<len && nm[i];i++) in[i]=nm[i];
            if(len==1 && in[0]>='a'&&in[0]<='z') in[0]-=32;
        }else in[0]='?';
        lv_label_set_text(g_initial, in); lv_obj_clear_flag(g_initial, LV_OBJ_FLAG_HIDDEN);
    }else lv_obj_add_flag(g_initial, LV_OBJ_FLAG_HIDDEN);
    const char *artist_text;
    char count[48];
    if(g_playlist_mode){
        snprintf(count,sizeof count,"%d %s",g_counts[g_cur],g_counts[g_cur]==1?"song":"songs");
        artist_text=count;
    }else artist_text=mdb_artist_missing(aw_artist(g_cur))?"Unknown artist":aw_artist(g_cur);
    aw_fit_caption(g_name,aw_name(g_cur),AW_NAME_H,THEME_FONT_USER_18,THEME_FONT_USER_16);
    aw_fit_caption(g_artist,artist_text,AW_ARTIST_H,THEME_FONT_USER_16,THEME_FONT_USER_14);
    char cc[24]; snprintf(cc,sizeof cc,"%d / %d", g_cur+1, g_nalb); lv_label_set_text(g_counter, cc);
}
static void aw_render_all(void){ for(int c=0;c<AW_CARDS;c++) aw_render_card(c); }

/* ---- continuous position + animation ------------------------------------------------------------
 * The strip is a single continuous coordinate g_posf (fractional album index, wraps mod g_nalb).
 * Everything - finger drag, inertial fling, discrete step, rim scroll - just moves g_posf; the render
 * derives g_cur (nearest album, drives the labels) and g_off (sub-album offset, drives the slide). */
static float g_posf;                     /* continuous album position; g_cur=round(g_posf), g_off=g_cur-g_posf */
static void aw_apply_pos(float P){
    if(g_nalb<=0) return;
    if(g_nalb==1) P=0;
    while(P < 0)          P += g_nalb;
    while(P >= g_nalb)    P -= g_nalb;
    g_posf = P;
    int r = (int)lroundf(P);                             /* nearest album (0..g_nalb) */
    int newcur = aw_wrap(r);
    float off = (float)r - P;                           /* in [-0.5,0.5]; see aw_render_card sign */
    if(newcur==g_cur && off==g_off)return;
    g_off = off;
    if(newcur != g_cur){ g_cur = newcur; aw_render_all(); aw_labels(); }  /* label only when the centre album flips */
    else                 aw_render_all();
}
static int   g_anim_tag;
static float g_anim_from, g_anim_to;
static void aw_anim_exec(void *v, int32_t val){ (void)v; float k=val/1000.0f; aw_apply_pos(g_anim_from + (g_anim_to-g_anim_from)*k); }
static void aw_anim_done(lv_anim_t *a){ (void)a; aw_apply_pos(g_anim_to); g_animating = 0; }
static void aw_anim_to(float to, uint32_t dur){          /* glide g_posf -> to (ease-out), then snap exact */
    lv_anim_delete(&g_anim_tag, NULL);
    if(g_nalb<=1 || to==g_posf){g_animating=0;return;}
    g_anim_from = g_posf; g_anim_to = to; g_animating = 1;
    lv_anim_t a; lv_anim_init(&a); lv_anim_set_var(&a, &g_anim_tag);
    lv_anim_set_values(&a, 0, 1000); lv_anim_set_duration(&a, dur);
    lv_anim_set_exec_cb(&a, aw_anim_exec); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, aw_anim_done); lv_anim_start(&a);
}
void albumwall_step(int dir){                            /* discrete: one album (keys / demo) */
    if(g_nalb<=0) return;
    aw_anim_to(roundf(g_posf) + (dir>=0?1.0f:-1.0f), 210);
}
/* continuous nudge (rim scroll) + snap-to-nearest (rim release) */
void albumwall_scroll_rel(float d_alb){ if(g_nalb<=1) return; lv_anim_delete(&g_anim_tag,NULL); g_animating=0; aw_apply_pos(g_posf + d_alb); }
void albumwall_settle(void){ if(g_nalb<=0) return; aw_anim_to(roundf(g_posf), 200); }

/* ---- finger drag + inertial fling --------------------------------------------------------------- */
#define AW_PX_PER_ALB 110.0f                             /* horizontal finger travel that advances one album */
static int      g_drag_on;
static float    g_drag_base;                             /* g_posf at press */
static int      g_drag_sx;                               /* press x */
static float    g_drag_vel;                              /* smoothed velocity, albums/ms (>0 = toward next) */
static int      g_drag_lastx, g_drag_renderx; static uint32_t g_drag_lastt;
void albumwall_drag_begin(int px){
    if(g_nalb<=1) return;
    lv_anim_delete(&g_anim_tag, NULL); g_animating = 0;  /* grab: stop any fling/step in flight */
    g_drag_on = 1; g_drag_base = g_posf; g_drag_sx = px;
    g_drag_vel = 0; g_drag_lastx = px; g_drag_renderx = px; g_drag_lastt = lv_tick_get();
}
void albumwall_drag(int px){
    if(!g_drag_on || g_nalb<=0) return;
    if(px != g_drag_renderx){                            /* only re-render when the finger actually moved */
        aw_apply_pos(g_drag_base - (float)(px - g_drag_sx)/AW_PX_PER_ALB);  /* finger left => next */
        g_drag_renderx = px;
    }
    uint32_t now = lv_tick_get(), dt = now - g_drag_lastt;
    if(dt >= 8){                                         /* resample velocity on a stable interval */
        float v = -(float)(px - g_drag_lastx)/AW_PX_PER_ALB/(float)dt;
        g_drag_vel = g_drag_vel*0.4f + v*0.6f;
        g_drag_lastx = px; g_drag_lastt = now;
    }
}
void albumwall_drag_cancel(void){ g_drag_on = 0; }
void albumwall_drag_end(void){                           /* release: throw a few albums, decelerate, snap */
    if(!g_drag_on || g_nalb<=0){ g_drag_on = 0; return; }
    g_drag_on = 0;
    float thr = lv_tick_elaps(g_drag_lastt)<=100 ? g_drag_vel * 220.0f : 0;
    if(thr >  8) thr =  8; else if(thr < -8) thr = -8;   /* cap the throw so a hard flick stays controllable */
    float target = roundf(g_posf + thr);
    float dist = target - g_posf; if(dist<0) dist=-dist;
    uint32_t dur = (uint32_t)(dist*120.0f) + 130; if(dur > 700) dur = 700;
    aw_anim_to(target, dur);
}
void albumwall_jump(char letter){
    if(g_playlist_mode || !aw_catalogue_ready()) return;
    for(int i=0;i<g_nalb;i++){
        /* Filtered releases are ordered by their literal album, while
         * All Releases uses the database's cached sort-tag buckets. */
        const char *p=aw_name(i);
        while(*p==' ') p++;
        char c=*p>='a' && *p<='z'?*p-'a'+'A':*p;
        char bucket=g_release_mode<0?mdb_album_bucket(i):c>='A' && c<='Z'?c:'#';
        if(bucket!=letter) continue;
        albumwall_drag_cancel();
        lv_anim_delete(&g_anim_tag,NULL); g_animating=0;
        aw_apply_pos((float)i);
        return;
    }
    ui_toast("No matching releases");
}
void albumwall_play(void){
    if(g_nalb<=0) return;
    if(g_playlist_mode){
        if(g_counts[g_cur]<=0){ ui_toast("Playlist is empty"); return; }
        ui_set_workmode(0);
        if(ui_play_playlist(g_playlist_ids[g_cur],1)) screen_show(SCR_NOWPLAYING);
    }else if(g_release_mode>=0){
        mdb_plan_t plan;
        if(!mdb_album_plan(&g_keys[g_cur],&plan)){ui_toast("Release changed - reopen");return;}
        ui_set_workmode(0);
        int ok=ui_play_plan(&plan,plan.ids[0]);mdb_plan_free(&plan);
        if(ok)screen_show(SCR_NOWPLAYING);
    }else{
        ui_set_workmode(0);
        if(ui_play_list(3,g_names[g_cur],1)) screen_show(SCR_NOWPLAYING);
    }
}
void albumwall_open(void){
    if(g_nalb<=0) return;
    if(g_playlist_mode) plview_open(g_playlist_ids[g_cur],g_names[g_cur]);
    else if(g_release_mode>=0){if(library_open_release(&g_keys[g_cur]))screen_show(SCR_LIBRARY);}
    else { library_open_album(g_names[g_cur]); screen_show(SCR_LIBRARY); }
}
void albumwall_show(int playlists){
    g_requested_mode=!!playlists;g_requested_release=-1;
    screen_show(SCR_ALBUMWALL);
}
void albumwall_show_release(int kind){
    if(kind<RELEASE_UNKNOWN || kind>RELEASE_PODCAST)return;
    g_requested_mode=0;g_requested_release=kind;release_catalog_retry();
    screen_show(SCR_ALBUMWALL);
}
static void aw_save_selection(void){
    if(!aw_catalogue_ready() || g_cur<0 || g_cur>=g_nalb) return;
    if(g_playlist_mode && g_playlist_ids) g_selected_playlist=g_playlist_ids[g_cur];
    else if(g_release_mode>=0 && g_keys){g_release_selected[g_release_mode]=g_keys[g_cur];g_release_have[g_release_mode]=1;}
    else snprintf(g_selected,sizeof g_selected,"%s",g_names[g_cur]);
}
static void aw_free_catalogue(void){
    free(g_names); free(g_artists); free(g_counts); free(g_playlist_ids);free(g_keys);g_keys=NULL;
    g_names=g_artists=NULL; g_counts=NULL; g_playlist_ids=NULL;
    g_names_cap=g_nalb=0;
}

/* ---- prefetch ----------------------------------------------------------------------------------- */
/* When the background prewarm lands a new cover, drop any placeholder sprites so they re-bake with the
 * now-available art. Re-baking a still-coverless album reproduces the same placeholder pixels, so this
 * is visually a no-op for albums whose art hasn't arrived yet (no flicker). */
static unsigned g_last_ac_gen;
static void aw_rebake_new_covers(void){
    int vis_changed = 0;
    for(int i=0;i<AW_LRU;i++){
        if(g_lru[i].idx>=0 && !g_lru[i].has_cover){        /* only placeholders can gain art */
            if(aw_visible(g_lru[i].idx)) vis_changed = 1;
            g_lru[i].asked = 0;                             /* retry in the worker */
        }
    }
    if(vis_changed){ aw_render_all(); aw_labels(); }       /* repaint the on-screen cards + centre initial */
}

/* ---- background album-cover prewarm seed (decoupled from the Cover Flow view) --------------------
 * Enumerates the album list on the MAIN thread (mdb in-memory caches are not thread-safe) and enqueues
 * the representative track of every album lacking a cached cover, for the ui.c worker to decode. Runs
 * incrementally off its own timer so it never hitches boot/scan, re-walks the whole list each start
 * (cheap: one indexed lookup per album - the WORKER skips albums whose cover is already cached, so no SD
 * file checks run on the UI thread) so it catches same-count library changes, and needs no visit to the
 * Album view. Started at boot, after each scan, and on Cover Flow open. */
static char (*g_seed_names)[MDB_STR];
static int         g_seed_n, g_seed_cur;
static lv_timer_t *g_seed_timer;
static int *g_seed_rep;                                     /* per album: representative SONG.ID (0 = none) */
static void aw_seed_clear(void){
    if(g_seed_timer){ lv_timer_delete(g_seed_timer); g_seed_timer = NULL; }
    free(g_seed_names); free(g_seed_rep); g_seed_names = NULL; g_seed_rep = NULL;
    g_seed_n = g_seed_cur = 0;
}
static void aw_seed_cb(lv_timer_t *t){
    if(!g_seed_names || g_seed_cur >= g_seed_n){ aw_seed_clear(); return; }
    if(!ui_prewarm_seed_window_open()){lv_timer_pause(t);return;}
    lv_timer_set_period(t, 50);                                 /* back to full pace (a full queue slows it below) */
    for(int k=0; k<3 && g_seed_cur < g_seed_n; k++){
        /* The album's representative song (its first in library order, recorded when the album cache was built):
         * one indexed ID lookup instead of comparing the album name against every song. Only if that path can't
         * be read fall back to the album's other songs, as before. */
        int ids[6], m = 0;
        if(g_seed_rep && g_seed_rep[g_seed_cur] > 0){ ids[0] = g_seed_rep[g_seed_cur]; m = 1; }
        for(int pass = 0; pass < 2; pass++){
            int found = 0;
            for(int i=0;i<m;i++){
                char track[TRACK_PATH_MAX]; track[0]=0;
                int ready=mdb_song_path(ids[i],track,sizeof track);
                if(ready<0){ lv_timer_set_period(t,2000); return; }
                if(ready>0 && track[0]){
                    found = 1;
                    if(!ui_prewarm_enqueue(track)){            /* queue full: the worker isn't draining it right now
                                                                 * (heat, card access, a live decode) - retry this album
                                                                 * slowly instead of re-querying it 20x a second */
                        lv_timer_set_period(t, 2000);
                        return;
                    }
                    break;                                      /* one representative track per album */
                }
            }
            if(found || pass) break;
            m = mdb_album_track_ids(g_seed_names[g_seed_cur], ids, 6);   /* fallback: the slow scan */
        }
        g_seed_cur++;
    }
    if(g_seed_cur >= g_seed_n) aw_seed_clear();
}
void albumwall_prewarm_seed(void){                          /* MAIN thread: (re)start the incremental enqueue walk */
    aw_seed_clear();
    /* Mode 0 does not drain the background album queue. Do not build an
     * otherwise unused album cache or keep a retry timer alive in this mode. */
    if(!ui_prewarm_enabled())return;
    int want = mdb_album_count();
    if(want<1 || (size_t)want>SIZE_MAX/MDB_STR)return;
    g_seed_names = malloc((size_t)want*MDB_STR);
    g_seed_rep = malloc((size_t)want*sizeof(int));
    if(!g_seed_names || !g_seed_rep){aw_seed_clear();return;}
    g_seed_n = mdb_albums(g_seed_names,NULL,NULL,want);
    if(g_seed_n <= 0){aw_seed_clear();return;}
    if(mdb_album_rep_ids(g_seed_rep, want) != g_seed_n)
        for(int i=0;i<want;i++) g_seed_rep[i] = 0;
    g_seed_timer = lv_timer_create(aw_seed_cb, 50, NULL);
    if(!g_seed_timer)aw_seed_clear();
    else if(!ui_prewarm_seed_window_open())lv_timer_pause(g_seed_timer);
}
static void aw_seed_sync(void){
    if(!g_seed_timer)return;
    if(!ui_prewarm_enabled()){aw_seed_clear();return;}
    if(!ui_prewarm_seed_window_open())lv_timer_pause(g_seed_timer);
    else if(lv_timer_get_paused(g_seed_timer)){
        lv_timer_set_period(g_seed_timer,50);
        lv_timer_resume(g_seed_timer);
        lv_timer_ready(g_seed_timer);
    }
}

static lv_timer_t *g_prefetch;
static int g_active;
static int g_prefetch_cur = -1;                  /* centre whose neighbours are settled; -1 = work left */

void albumwall_wake(void){
    if(!g_active) return;
    aw_cancel();
    for(int i=0;i<AW_LRU;i++)
        if(g_lru[i].idx>=0 && !g_lru[i].has_cover)
            g_lru[i].asked=0;
    g_prefetch_cur=-1;
}
/* After leaving: stop the worker at once; a fling still runs to its target, so the sprites go only once the
 * root is hidden and the motion has settled. 1 = nothing left to clean up. */
static int aw_leave(void){
    if(g_active){ aw_cancel(); artcache_protect(2,NULL,0); memset(g_wall_pins,0,sizeof g_wall_pins); g_active = 0; g_drag_on = 0; }
    int held = 0;
    for(int i=0;i<AW_LRU;i++) if(g_lru[i].idx>=0) held = 1;
    if(!held && !aw_catalogue_ready()) return 1;
    if(!g_root || !lv_obj_has_flag(g_root, LV_OBJ_FLAG_HIDDEN) || g_animating) return 0;
    for(int i=0;i<AW_LRU;i++) if(g_lru[i].idx>=0) aw_drop(&g_lru[i]);
    aw_save_selection();
    aw_free_catalogue();
    g_prefetch_cur = -1;
    return 1;
}
/* Collect a finished result, then ask for the nearest missing neighbour (one request at a time).
 * 1 = work left: a request in flight or uncollected, or a neighbour not yet asked. */
static int aw_prefetch_step(unsigned g){
    pthread_mutex_lock(&g_wmu);
    if(g_wready){
        sprite_t sp = g_wres; unsigned gen = g_wres_gen, ac_gen = g_wres_ac_gen;
        memset(&g_wres, 0, sizeof g_wres); g_wready = 0;
        pthread_mutex_unlock(&g_wmu);
        if(!sp.has_cover && ac_gen != g) sp.asked = 0;   /* a cover landed after this miss was read: retry */
        int installed = 0;
        if(gen == g_wgen && sd_io_allowed() && g_wres_media==sd_io_generation() && g_wres_library==ipc_library_epoch()) for(int i=0;i<AW_LRU;i++){
            sprite_t *dst = &g_lru[i];
            if(dst->idx != sp.idx) continue;
            uint32_t tick = dst->tick; aw_drop(dst); *dst = sp; dst->tick = tick;
            if(sp.has_cover){
                aw_set_dsc(&dst->fdsc, dst->fbuf, AW_SRC, AW_SPR_H);
                aw_set_dsc(&dst->sdsc, dst->sbuf, AW_SIDE_W, AW_SPR_H);
            }
            installed = 1; break;
        }
        if(!installed) aw_pixels_free(&sp);
        if(installed && sp.has_cover && aw_visible(sp.idx)){
            aw_render_all(); if(sp.idx == g_cur) aw_labels();
        }
    }else{
        int busy=g_wbusy;
        pthread_mutex_unlock(&g_wmu);
        /* Probing a neighbour can allocate or evict a sprite. Wait until a
         * request can actually be queued before touching the LRU. */
        if(busy)return 1;
    }
    for(int d=0;d<=AW_PREFETCH;d++) for(int side=-1;side<=1;side+=2){
        if(!d&&side>0)continue;
        sprite_t *sp = aw_sprite(aw_wrap(g_cur + side*d));
        if(sp->has_cover || sp->asked) continue;
        pthread_mutex_lock(&g_wmu);
        if(!g_wbusy && !g_wready){
            if(!g_wstarted){
                pthread_t th;
                if(pthread_create(&th, NULL, aw_worker, NULL)==0){ pthread_detach(th); g_wstarted = 1; }
            }
            if(g_wstarted){
                /* The keyed cover lookup is one statement with its own snapshot. */
                int needs_snapshot=g_release_mode<0;
                if(needs_snapshot&&!mdb_ui_read_begin()){
                    if(g_prefetch) lv_timer_set_period(g_prefetch,2000);
                    pthread_mutex_unlock(&g_wmu); return 1;
                }
                int complete=1;
                long pid=g_playlist_mode ? g_playlist_ids[sp->idx] : 0;
                g_wcover_uid=pid>0 ? mdb_playlist_cover_uid(pid,0) : 0;
                memset(g_wpaths,0,sizeof g_wpaths);
                if(g_playlist_mode){
                    g_wn=mdb_playlist_cover_paths(pid,g_wpaths,6);
                    if(g_wn<0){ complete=0; g_wn=0; }
                }else if(g_release_mode>=0){
                    g_wn=mdb_album_key_cover_paths(&g_keys[sp->idx],g_wpaths,6);
                    if(g_wn<0){ complete=0; g_wn=0; }
                }else{
                    int ids[6];g_wn=mdb_album_track_ids(g_names[sp->idx],ids,6);
                    for(int i=0;i<g_wn;i++)
                        if(mdb_song_path(ids[i],g_wpaths[i],sizeof g_wpaths[i])<0) complete=0;
                }
                if(needs_snapshot)mdb_ui_read_end();
                if(!complete){
                    if(g_prefetch) lv_timer_set_period(g_prefetch,2000);
                    pthread_mutex_unlock(&g_wmu); return 1;
                }
                for(int i=0;i<g_wn;i++){
                    g_wall_pins[g_wall_pin_next++%96]=artcache_pin_key(g_wpaths[i]);
                }
                artcache_protect_keys(2,g_wall_pins,96);
                g_wlibrary=ipc_library_epoch(); g_wmedia=sd_io_generation();
                g_widx = sp->idx; g_wac_gen = g; g_wradius=g_aw_radius; sp->asked = 1; g_wbusy = g_wwant = 1;
                pthread_cond_signal(&g_wcv);
            }
        }
        pthread_mutex_unlock(&g_wmu);
        return 1;
    }
    pthread_mutex_lock(&g_wmu);
    int pending = g_wbusy || g_wready;
    pthread_mutex_unlock(&g_wmu);
    return pending;
}
/* Runs only while there is work: albumwall_poll_sync resumes it on the lit wall when the centre or the art
 * cache changed or work is left; it pauses itself once settled. Leaving is cleaned up by albumwall_poll_sync. */
static void aw_prefetch_cb(lv_timer_t *t){
    if(screen_current()!=SCR_ALBUMWALL){ if(aw_leave()) lv_timer_pause(t); return; }
    if(g_nalb<=0){ lv_timer_pause(t); return; }
    lv_timer_set_period(t,40);
    unsigned g = artcache_gen();
    if(g != g_last_ac_gen){ g_last_ac_gen = g; aw_rebake_new_covers(); }
    if(aw_prefetch_step(g)){ g_prefetch_cur = -1; return; }
    g_prefetch_cur = g_cur;
    lv_timer_pause(t);
}

/* Main loop, every pass: no callbacks while dark or off the wall; leaving cleans up here without the timer. */
void albumwall_poll_sync(int lit){
    static int dark;
    aw_seed_sync();
    if(!g_prefetch) return;
    int indexed=release_catalog_poll();
    library_random_poll(lit);
    if(indexed && lit && screen_current()==SCR_ALBUMWALL && g_release_wait){albumwall_refresh();}
    else if(lit && screen_current()==SCR_ALBUMWALL && g_release_wait){
        const rc_release *rows;if(release_catalog_get(&rows)!=-2)albumwall_refresh();
    }
    if(screen_current()!=SCR_ALBUMWALL){ dark=0;aw_leave();lv_timer_pause(g_prefetch); }
    else if(!lit || g_nalb<=0){
        lv_timer_pause(g_prefetch);
        if(!lit && !dark && g_active){
            pthread_mutex_lock(&g_wmu);
            int pending=g_wbusy || g_wwant || g_wready;
            pthread_mutex_unlock(&g_wmu);
            if(pending)albumwall_wake(); /* cancel one speculative request; retry missing covers on wake */
        }
        dark=!lit;
    }else{
        dark=0;
        /* No 40-ms polling while a decode is running. The worker wakes the
         * main loop after publishing the result (including a cancelled one).
         * Check the mailbox under its mutex, so completion racing this pause
         * is serviced on the subsequent wake. Preserve retry backoff. */
        pthread_mutex_lock(&g_wmu);
        int ready=g_wready,busy=g_wbusy;
        pthread_mutex_unlock(&g_wmu);
        if(busy && !ready)lv_timer_pause(g_prefetch);
        else if(ready){
            lv_timer_set_period(g_prefetch,40);
            lv_timer_resume(g_prefetch);
            lv_timer_ready(g_prefetch);
        }else if((g_prefetch_cur!=g_cur || g_last_ac_gen!=artcache_gen()) && lv_timer_get_paused(g_prefetch)){
            lv_timer_resume(g_prefetch);
        }
    }
}

/* ---- lifecycle ---------------------------------------------------------------------------------- */
static void aw_back_cb(lv_event_t *e){ if(lv_event_get_code(e)==LV_EVENT_CLICKED) screen_back(); }
static lv_obj_t *aw_img(void){ lv_obj_t *im = lv_image_create(g_root); lv_obj_add_flag(im, LV_OBJ_FLAG_HIDDEN); return im; }

void albumwall_create(lv_obj_t *root){
    g_root = root;
    if(!g_prefetch) g_prefetch = lv_timer_create(aw_prefetch_cb, 40, NULL);
    if(g_prefetch) lv_timer_pause(g_prefetch);
}

void albumwall_refresh(void){
    extern void ui_library_check(void) __attribute__((weak));
    if(ui_library_check) ui_library_check();
    if(!g_root) return;
    /* Save by playlist ID (not title) and keep album selection independent. */
    aw_save_selection();
    aw_cancel(); g_active = 1;
    g_playlist_mode=g_requested_mode;g_release_mode=g_requested_release;g_release_wait=0;
    g_cur=0;
    g_prefetch_cur = -1;
    if(!g_aw_inited){
        g_aw_radius=theme_coverflow_radius();
        /* placeholder sprites (built once; BGRA from the theme's art-wall roles) */
        static uint8_t fb[AW_SRC*AW_SPR_H*4], sb[AW_SIDE_W*AW_SPR_H*4];
        memset(fb,0,sizeof fb); memset(sb,0,sizeof sb);
        uint32_t fc = theme_rgb(THEME_CLR_ART_WALL_FRONT), sc = theme_rgb(THEME_CLR_ART_WALL_SIDE);
        for(int y=0;y<AW_SRC;y++){ for(int x=0;x<AW_SRC;x++){ uint8_t *d=fb+(y*AW_SRC+x)*4; d[0]=fc&255;d[1]=fc>>8&255;d[2]=fc>>16&255;d[3]=0xFF; }
                                   for(int x=0;x<AW_SIDE_W;x++){ uint8_t *d=sb+(y*AW_SIDE_W+x)*4; d[0]=sc&255;d[1]=sc>>8&255;d[2]=sc>>16&255;d[3]=0xFF; } }
        aw_round_sprite(fb, AW_SRC, AW_SRC, AW_GAP, AW_REFL, g_aw_radius);
        aw_round_sprite(sb, AW_SIDE_W, AW_SRC, AW_GAP, AW_REFL, g_aw_radius);
        g_blank.has_cover=0; g_blank.idx=-2; aw_set_dsc(&g_blank.fdsc, fb, AW_SRC, AW_SPR_H); aw_set_dsc(&g_blank.sdsc, sb, AW_SIDE_W, AW_SPR_H);
        for(int i=0;i<AW_LRU;i++) g_lru[i].idx=-1;
        g_aw_inited = 1;
    }
    /* Build a fresh catalogue on every entry: changed playlist membership,
     * external cover edits and SD swaps cannot reuse another item's sprite. */
    aw_free_catalogue();
    int busy=0;
    const rc_release *releases=NULL;int all=0;
    int want;
    if(g_release_mode>=0){
        all=release_catalog_get(&releases);want=all;
        if(all>=0){want=0;for(int i=0;i<all;i++)if(rc_matches(&releases[i],g_release_mode))want++;}
        else if(all==-2)g_release_wait=1;
    }else want=g_playlist_mode ? mdb_playlist_num() : mdb_album_count();
    if(want<0) busy=1;
    if(want>=0 && (size_t)want<=SIZE_MAX/sizeof(mdb_album_key_t)){
        if(want<1)want=1;
        if(g_release_mode>=0){
            /* The exact release key already owns both display strings. */
            g_keys=malloc((size_t)want*sizeof *g_keys);
        }else{
            g_names=malloc((size_t)want*MDB_STR);
            if(g_playlist_mode){
                g_playlist_ids=malloc((size_t)want*sizeof *g_playlist_ids);
                g_counts=malloc((size_t)want*sizeof *g_counts);
            }else g_artists=malloc((size_t)want*MDB_STR);
        }
        if(!aw_catalogue_ready() || (g_release_mode<0 &&
           (g_playlist_mode?(!g_playlist_ids||!g_counts):!g_artists)))
            aw_free_catalogue();
        else g_names_cap=want;
    }
    lv_anim_delete(&g_anim_tag, NULL);           /* stop any in-flight fling BEFORE lv_obj_clean frees the widgets it animates */
    for(int i=0;i<AW_LRU;i++) aw_drop(&g_lru[i]);   /* album list may have changed */
    g_off = 0; g_animating = 0; g_drag_on = 0;

    library_alphabet_close();
    lv_obj_clean(g_root);
    for(int c=0;c<AW_CARDS;c++){ g_front[c]=NULL; g_side[c]=NULL; }
    lv_obj_set_style_bg_color(g_root, TC(CANVAS), 0);
    lv_obj_set_style_bg_opa(g_root, LV_OPA_COVER, 0);
    static const char *types[]={"Unclassified","Albums","EPs","Singles","Podcasts"};
    ui_header_compact_cb(g_root,g_release_mode>=0?types[g_release_mode]:g_playlist_mode?"Playlists":"All Releases",aw_back_cb);

    if(aw_catalogue_ready()){
        if(g_playlist_mode){
            if(mdb_ui_read_begin()){
                g_nalb=mdb_playlists_counted(g_names,g_playlist_ids,g_counts,g_names_cap);
                mdb_ui_read_end();
                if(g_nalb<0){g_nalb=0;busy=1;}
            }else busy=1;
        }else if(g_release_mode>=0){
            for(int i=0;i<all && g_nalb<g_names_cap;i++)if(rc_matches(&releases[i],g_release_mode)){
                g_keys[g_nalb++]=releases[i].key;
            }
        }else g_nalb=mdb_albums(g_names,g_artists,NULL,g_names_cap);
    }
    if(g_nalb <= 0){
        lv_obj_t *e = lv_label_create(g_root);
        lv_label_set_text(e,g_release_wait?"Reading release tags...":busy?"Library busy - reopen":!aw_catalogue_ready()?"Out of memory":g_playlist_mode?"No playlists\nGo back to create one":g_release_mode>=0?"No releases of this type":"No albums found");
        lv_obj_set_width(e,240);lv_label_set_long_mode(e,LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(e,LV_TEXT_ALIGN_CENTER,0);
        lv_obj_center(e); lv_obj_set_style_text_color(e, TC(TEXT_MUTED), 0);
        return;
    }
    for(int i=0;i<g_nalb;i++){
        if(g_release_mode>=0?(g_release_have[g_release_mode] && rc_key_equal(&g_keys[i],&g_release_selected[g_release_mode])):g_playlist_mode ? g_playlist_ids[i]==g_selected_playlist : !strcmp(g_names[i],g_selected)){
            g_cur=i; break;
        }
    }
    if(g_cur >= g_nalb) g_cur = 0;
    g_posf = g_cur; g_drag_on = 0;   /* sync the continuous coordinate to the (possibly clamped) centre album */
    if(!g_playlist_mode && g_release_mode<0 && !g_seed_timer) albumwall_prewarm_seed(); /* album-only background prewarm */

    /* create cards: sides (turned) first, then fronts (facing) so a facing cover draws over a turned one;
     * within each, outer cards first so the centre is on top */
    static const int zc[AW_CARDS] = { 0,8,1,7,2,6,3,5,4 };
    for(int k=0;k<AW_CARDS;k++) g_side[zc[k]]  = aw_img();
    for(int k=0;k<AW_CARDS;k++) g_front[zc[k]] = aw_img();

    g_initial = indic_label_create(g_root);
    lv_obj_set_style_text_font(g_initial, TF(USER_20), 0);
    lv_obj_set_style_text_color(g_initial, TC(TEXT_MUTED), 0);
    lv_obj_align(g_initial, LV_ALIGN_TOP_MID, 0, AW_COVER_Y + AW_SRC/2 - 12);
    lv_obj_add_flag(g_initial, LV_OBJ_FLAG_HIDDEN);

    g_name = indic_label_create(g_root);
    lv_label_set_long_mode(g_name, LV_LABEL_LONG_DOT); lv_obj_set_size(g_name, AW_NAME_W, AW_NAME_H);
    lv_obj_set_style_text_align(g_name, LV_TEXT_ALIGN_CENTER, 0); lv_obj_align(g_name, LV_ALIGN_TOP_MID, 0, AW_NAME_Y);
    lv_obj_set_style_text_font(g_name, theme_font_fixed(THEME_FONT_USER_18), 0); lv_obj_set_style_text_color(g_name, TC(TEXT_PRIMARY), 0);

    g_artist = indic_label_create(g_root);
    lv_label_set_long_mode(g_artist, LV_LABEL_LONG_DOT); lv_obj_set_size(g_artist, AW_ARTIST_W, AW_ARTIST_H);
    lv_obj_set_style_text_align(g_artist, LV_TEXT_ALIGN_CENTER, 0); lv_obj_align(g_artist, LV_ALIGN_TOP_MID, 0, AW_ARTIST_Y);
    lv_obj_set_style_text_font(g_artist, theme_font_fixed(THEME_FONT_USER_16), 0); lv_obj_set_style_text_color(g_artist, TC(TEXT_MUTED), 0);

    g_counter = lv_label_create(g_root);
    lv_label_set_long_mode(g_counter,LV_LABEL_LONG_DOT);lv_obj_set_size(g_counter,AW_COUNT_W,AW_COUNT_H);
    lv_obj_set_style_text_align(g_counter,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_align(g_counter, LV_ALIGN_TOP_MID, 0, AW_COUNT_Y);
    lv_obj_set_style_text_font(g_counter, theme_font_fixed(THEME_FONT_UI_12), 0); lv_obj_set_style_text_color(g_counter, TC(TEXT_DISABLED), 0);

    kit_keep(g_name);kit_keep(g_artist);kit_keep(g_counter);
    aw_render_all(); aw_labels();
    if(!g_playlist_mode) library_wall_alphabet(g_root);
}
