/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_queue_ui.h"
#include "local_queue_actions.h"
#include "screens.h"
#include "theme.h"
#include "theme_kit.h"
#include "ui_dialog.h"
#include "indic.h"
#include "config.h"
#include "ipc.h"
#include "sdio.h"
#include "playback.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define SONG_DB "/usr/data/fiio/db/song.db"
#define PAGE 5u
enum { J_READ, J_NEXT, J_ADD, J_MOVE, J_REMOVE, J_CLEAR };
static struct {
    int op,result,read_ok,reopen;
    int64_t revision,occurrence;
    size_t to;
    uint64_t library,media;
    lqa_selection selected;
    lq_view result_view;
} job;
static atomic_int done;
static int busy,cache_ok;
static lq_view cache;
static lv_obj_t *modal;
static int modal_kind; /* 1 = song menu, 2 = editor or editor action */
static lqa_selection selection;
static uint64_t selection_library,selection_media;
static size_t page,edit_index;
static int64_t edit_revision,edit_occ;
static void editor(void);
int lqui_enabled(void){return cfg_get_int("queue_preview",0)!=0;}
static int local(void){return lqui_enabled() && playback_source()==PB_SRC_LOCAL && !ui_receiver_in_use() && !ui_cast_session_active();}
static void deleted(lv_event_t *e){(void)e;modal=NULL;modal_kind=0;}
void lqui_close(void){if(modal){lv_obj_t *m=modal;modal=NULL;lv_obj_delete(m);}}
static void close_cb(lv_event_t *e){(void)e;lqui_close();}
static ui_dialog_t dialog(const char *title){
    lqui_close();
    ui_dialog_cfg_t cfg={.width=264,.margin=6,.scrim=1,.actions=0,.fit_width=1};
    ui_dialog_t d=ui_dialog_create(lv_layer_top(),&cfg);modal=d.scrim;
    lv_obj_add_event_cb(modal,deleted,LV_EVENT_DELETE,NULL);
    ui_on(modal,close_cb,LV_EVENT_CLICKED,NULL,"localqueue.dismiss",UI_CORE);
    lv_obj_t *t=ui_dialog_label(&d,title);lv_obj_set_style_text_font(t,TF(USER_18),0);lv_obj_set_style_text_color(t,TC(TEXT_PRIMARY),0);
    return d;
}
static lv_obj_t *button(lv_obj_t *parent,const char *label,lv_event_cb_t cb,void *ud){
    lv_obj_t *b=lv_button_create(parent);lv_obj_remove_style_all(b);
    lv_obj_set_size(b,LV_PCT(100),44);lv_obj_set_style_radius(b,10,0);
    lv_obj_set_style_bg_color(b,TC(SURFACE_RAISED),0);lv_obj_set_style_bg_opa(b,LV_OPA_COVER,0);
    lv_obj_set_style_bg_color(b,TC(RAISED_PRESSED),LV_STATE_PRESSED);
    lv_obj_clear_flag(b,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *l=indic_label_create(b);lv_label_set_text(l,label);lv_obj_set_width(l,LV_PCT(90));
    lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_set_style_text_font(l,TF(USER_16),0);lv_obj_set_style_text_color(l,TC(TEXT_PRIMARY),0);lv_obj_center(l);
    ui_on(b,cb,LV_EVENT_CLICKED,ud,"localqueue.action",UI_CORE);return b;
}
static void *worker(void *unused){
    (void)unused;lq *q=0;job.result=lq_open(&q,LQ_DEFAULT_DB);
    if(job.result!=LQ_OK)goto finished;
    if(job.op==J_NEXT || job.op==J_ADD){
        lq_song song;
        if(!sd_io_begin())job.result=LQ_STALE;
        else{
            if(job.library!=ipc_library_epoch() || job.media!=sd_io_media_generation())job.result=LQ_STALE;
            else job.result=lqa_resolve(SONG_DB,&job.selected,&song);
            if(job.result==LQ_OK && (job.library!=ipc_library_epoch() || job.media!=sd_io_media_generation()))job.result=LQ_STALE;
            if(job.result==LQ_OK){
                lq_view before={0};job.result=lq_snapshot(q,&before);
                if(job.result==LQ_OK && (job.library!=ipc_library_epoch() || job.media!=sd_io_media_generation()))job.result=LQ_STALE;
                if(job.result==LQ_OK)job.result=lq_add(q,before.revision,&song,1,job.op==J_NEXT);
                lq_view_free(&before);
            }
            sd_io_end();
        }
    }else if(job.op==J_MOVE)job.result=lq_move(q,job.revision,job.occurrence,job.to);
    else if(job.op==J_REMOVE)job.result=lq_remove(q,job.revision,job.occurrence);
    else if(job.op==J_CLEAR)job.result=lq_clear(q,job.revision);
    job.read_ok=lq_snapshot(q,&job.result_view)==LQ_OK;
    if(job.op==J_READ && !job.read_ok)job.result=LQ_ERROR;
    lq_close(q);
finished:
    atomic_store_explicit(&done,1,memory_order_release);return NULL;
}
static void finished(lv_timer_t *t){
    if(!atomic_load_explicit(&done,memory_order_acquire))return;
    lv_timer_delete(t);busy=0;
    if(job.read_ok){lq_view_free(&cache);cache=job.result_view;memset(&job.result_view,0,sizeof job.result_view);cache_ok=1;}
    else cache_ok=0;
    if(job.op!=J_READ){
        const char *msg=job.result==LQ_OK?(job.op==J_NEXT?"Saved at front":job.op==J_ADD?"Added to saved queue":job.op==J_CLEAR?"Queue cleared":job.op==J_REMOVE?"Removed from queue":"Queue reordered"):
            job.result==LQ_FULL?"Queue is full":job.result==LQ_STALE?"Queue or library changed - try again":"Couldn't update queue";
        ui_toast(msg);
    }
    if(screen_current()==SCR_UPNEXT && local()){
        /* Rebuild the modal as well as the screen whenever the published
         * snapshot changes. Old page row indices must never address new items. */
        int reopen=modal_kind==2 || (job.reopen && !modal);
        if(modal_kind==2)lqui_close();
        upnext_manual_changed();
        if(reopen && !modal)editor();
    }else if(modal_kind==2)lqui_close();
}
static int submit(int op,int reopen){
    if(busy){if(op!=J_READ)ui_toast("Queue is busy - try again");return 0;}
    memset(&job,0,sizeof job);job.op=op;job.reopen=reopen;
    if(op==J_NEXT || op==J_ADD){job.selected=selection;job.library=selection_library;job.media=selection_media;}
    else{job.revision=edit_revision;job.occurrence=edit_occ;job.to=edit_index;}
    lv_timer_t *t=lv_timer_create(finished,80,NULL);
    if(!t){ui_toast("Queue unavailable");return 0;}
    atomic_store_explicit(&done,0,memory_order_relaxed);busy=1;
    pthread_t th;pthread_attr_t attr;
    int rc=pthread_attr_init(&attr);
    if(!rc){
        rc=pthread_attr_setdetachstate(&attr,PTHREAD_CREATE_DETACHED);
        if(!rc)rc=pthread_attr_setstacksize(&attr,128*1024);
        if(!rc)rc=pthread_create(&th,&attr,worker,NULL);
        pthread_attr_destroy(&attr);
    }
    if(rc){busy=0;lv_timer_delete(t);ui_toast("Queue unavailable");return 0;}
    return 1;
}
void lqui_refresh(void){if(local() && !busy)submit(J_READ,0);}
static void song_action(lv_event_t *e){
    int op=(int)(intptr_t)lv_event_get_user_data(e);
    if(!local() || selection_library!=ipc_library_epoch() || selection_media!=sd_io_media_generation()){
        lqui_close();ui_toast("Library changed - try again");return;
    }
    if(op==J_NEXT || op==J_ADD){if(submit(op,0))lqui_close();}
    else if(op==-1){int id=selection.id;lqui_close();plpick_set_ids(&id,1);screen_show(SCR_PLPICK);}
}
void lqui_song_menu(const mdb_song_t *song){
    if(!local() || !song || song->id<=0){ui_toast("Local queue unavailable");return;}
    memset(&selection,0,sizeof selection);selection.id=song->id;selection.track=song->track;
    snprintf(selection.title,sizeof selection.title,"%s",song->title);snprintf(selection.artist,sizeof selection.artist,"%s",song->artist);
    selection_library=ipc_library_epoch();selection_media=sd_io_media_generation();
    ui_dialog_t d=dialog(song->title[0]?song->title:"Untitled");modal_kind=1;
    button(d.content,"Play Next",song_action,(void*)(intptr_t)J_NEXT);
    button(d.content,"Add to Queue",song_action,(void*)(intptr_t)J_ADD);
    button(d.content,"Add to Playlist",song_action,(void*)(intptr_t)-1);
    button(d.content,"Cancel",close_cb,NULL);
    ui_dialog_finalize(&d);
}
static void editor_cb(lv_event_t *e){(void)e;page=0;editor();if(!cache_ok)lqui_refresh();}
static void back_editor(lv_event_t *e){(void)e;editor();}
static void edit_action(lv_event_t *e){
    intptr_t action=(intptr_t)lv_event_get_user_data(e);
    if(!local() || !cache_ok || cache.revision!=edit_revision){editor();return;}
    if(action==J_REMOVE){if(submit(J_REMOVE,1))lqui_close();return;}
    if(action==J_CLEAR){if(submit(J_CLEAR,1))lqui_close();return;}
    if(edit_index>=cache.n || cache.items[edit_index].occurrence!=edit_occ){editor();return;}
    size_t old=edit_index;
    if(action==10)edit_index=0;
    else if(action==11 && old>0)edit_index=old-1;
    else if(action==12 && old+1<cache.n)edit_index=old+1;
    else return;
    if(submit(J_MOVE,1))lqui_close();else edit_index=old;
}
static void edit_cb(lv_event_t *e){
    size_t i=(size_t)(uintptr_t)lv_event_get_user_data(e);
    if(!local() || !cache_ok || busy || i>=cache.n)return;
    edit_index=i;edit_revision=cache.revision;edit_occ=cache.items[i].occurrence;
    ui_dialog_t d=dialog(cache.items[i].song.title[0]?cache.items[i].song.title:"Untitled");modal_kind=2;
    if(i){button(d.content,"Move to front",edit_action,(void*)(intptr_t)10);button(d.content,"Move up",edit_action,(void*)(intptr_t)11);}
    if(i+1<cache.n)button(d.content,"Move down",edit_action,(void*)(intptr_t)12);
    button(d.content,"Remove",edit_action,(void*)(intptr_t)J_REMOVE);
    button(d.content,"Back",back_editor,NULL);ui_dialog_finalize(&d);
}
static void clear_cb(lv_event_t *e){
    (void)e;if(!local() || !cache_ok || busy || !cache.n)return;
    edit_revision=cache.revision;edit_occ=0;edit_index=0;
    ui_dialog_t d=dialog("Clear the saved queue?");modal_kind=2;
    button(d.content,"Clear",edit_action,(void*)(intptr_t)J_CLEAR);button(d.content,"Cancel",back_editor,NULL);ui_dialog_finalize(&d);
}
static void page_cb(lv_event_t *e){
    intptr_t dir=(intptr_t)lv_event_get_user_data(e);
    if(dir<0 && page)page--;else if(dir>0 && (page+1)*PAGE<cache.n)page++;
    editor();
}
static void editor(void){
    if(!local()){lqui_close();return;}
    char title[64];snprintf(title,sizeof title,"Saved queue%s",cache_ok?"":" - unavailable");
    ui_dialog_t d=dialog(title);modal_kind=2;
    lv_obj_t *note=ui_dialog_label(&d,"Preview only - automatic playback is off");
    lv_obj_set_style_text_color(note,TC(TEXT_MUTED),0);
    if(cache_ok){
        if(!cache.n)ui_dialog_label(&d,"No songs queued");
        if(page*PAGE>=cache.n)page=cache.n?(cache.n-1)/PAGE:0;
        size_t end=(page+1)*PAGE;if(end>cache.n)end=cache.n;
        for(size_t i=page*PAGE;i<end;i++){
            char b[LQ_TEXT+24];snprintf(b,sizeof b,"%zu. %s",i+1,cache.items[i].song.title[0]?cache.items[i].song.title:"Untitled");
            button(d.content,b,edit_cb,(void*)(uintptr_t)i);
        }
        if(page)button(d.content,"Previous page",page_cb,(void*)(intptr_t)-1);
        if(end<cache.n)button(d.content,"Next page",page_cb,(void*)(intptr_t)1);
        if(cache.n)button(d.content,"Clear queue",clear_cb,NULL);
    }else ui_dialog_label(&d,busy?"Loading...":"Reopen Up Next to retry");
    button(d.content,"Close",close_cb,NULL);ui_dialog_finalize(&d);
}
int lqui_section(lv_obj_t *parent){
    if(!local())return 0;
    lv_obj_t *box=lv_obj_create(parent);lv_obj_remove_style_all(box);
    lv_obj_set_width(box,268);lv_obj_set_height(box,LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(box,6,0);lv_obj_clear_flag(box,LV_OBJ_FLAG_SCROLLABLE);
    char title[80];if(cache_ok)snprintf(title,sizeof title,"Manual Queue (%zu) - preview",cache.n);
    else snprintf(title,sizeof title,"Manual Queue - preview");
    button(box,title,editor_cb,NULL);
    if(cache_ok)for(size_t i=0;i<cache.n && i<3;i++){
        char b[LQ_TEXT+24];snprintf(b,sizeof b,"%zu. %s",i+1,cache.items[i].song.title[0]?cache.items[i].song.title:"Untitled");
        button(box,b,edit_cb,(void*)(uintptr_t)i);
    }
    lv_obj_t *note=indic_label_create(box);lv_label_set_text(note,"Automatic playback not enabled");
    lv_obj_set_style_text_font(note,TF(UI_12),0);lv_obj_set_style_text_color(note,TC(TEXT_MUTED),0);
    lv_obj_set_width(note,260);lv_obj_set_style_text_align(note,LV_TEXT_ALIGN_CENTER,0);
    return 1;
}
