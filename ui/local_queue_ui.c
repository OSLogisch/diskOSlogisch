/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_queue_ui.h"
#include "local_queue_actions.h"
#include "local_queue_live.h"
#include "local_queue_watch.h"
#include "local_queue_mode.h"
#include "local_queue_perf.h"
#include "local_queue_drag.h"
#include "local_queue_runner.h"
#include <errno.h>
#include <unistd.h>
#include "local_queue_slot.h"
#include "musicdb.h"
#include "screens.h"
#include "theme.h"
#include "theme_kit.h"
#include "ui_dialog.h"
#include "indic.h"
#include "config.h"
#include "ipc.h"
#include "sdio.h"
#include "playback.h"
#include "ui_wake.h"
#include "system.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SONG_DB "/usr/data/fiio/db/song.db"
#define PAGE LQP_EDITOR_PAGE
enum { J_READ, J_NEXT, J_ADD, J_MOVE, J_REMOVE, J_CLEAR, J_PROBE, J_CONTROLLER };
static struct {
    int op,result,read_ok,reopen,single;
    int64_t revision,occurrence;
    size_t to;
    uint64_t library,media;
    lqa_selection selected;
    lqa_selection *group;
    size_t count;
    int64_t pid;
    lq_view result_view;
    lql_anchor anchor;
    unsigned submitted_at;
    size_t planned;
    lqs_probe_summary probe;
    int probe_rc;
    int phase; uint64_t serial; lqc *controller;
    lqb_tail_row *tail;size_t tail_count,tail_total;
} job;
static atomic_int done;
static lv_timer_t *worker_timer;
static int busy,cache_ok;
static lqw boundary_watch;
static struct {lql_anchor anchor;unsigned at,serial;int valid,prior_proven;uint64_t pressed_ms;} initial_key;
static lql_anchor key_anchor;
static unsigned key_anchor_at;
static uint64_t key_anchor_observed_ms;
static int key_anchor_valid;
static lqp_report watch_report;
static unsigned load_attempt;
static int load_attempted;
static lq_view cache;
static uint64_t cache_publication,edit_publication;
/* Explicit user-requested order check only; never runs during playback by itself. */
static lqc *shadow;
static lqr shadow_runner;
static lql_anchor shadow_anchor;
static unsigned shadow_started;
/* Opt-in experimental stock-copy adapter. One owner, same worker as preview. */
static lqc *live;
static lqr live_runner;
static unsigned live_ticket;
static atomic_int live_stage_revoked;
static uint64_t live_attempt;
static int live_retired;
static unsigned retired_generation;
static uint64_t retired_token;
static lqb_tail_row *live_tail;
static size_t live_tail_count,live_tail_total,live_tail_remaining;
static int live_tail_known;
static int live_stock_tail; /* owner-published complete stock suffix */
static int live_initial_key_stop;
static int live_mode_lock; /* accepted dispatch keeps the copied order sequential */
/* One classified physical track gesture, with the pre-stop raw A2 serial.
 * No timer/thread: inspect only during the existing queue watch. */
static struct {unsigned epoch,serial,at,position_seq;int direction;long position;uint64_t pressed_ms;} live_key;
static struct {unsigned epoch,count;int direction;uint64_t pressed_ms;} save_key;
static struct {uint64_t token,observed_ms;long ms;unsigned seq,at;int valid;} live_position;
static lqb_tail_row live_forward[LQC_HISTORY_LIMIT-1];
static size_t live_forward_count;
int lqui_live_active(void){return live!=NULL && !live_stock_tail;}
int lqui_mode_locked(void){return live!=NULL && live_mode_lock;}
int lqui_live_forward_count(void){return live?(int)live_forward_count:0;}
int lqui_live_forward_row(int index,mdb_qrow_t *out){
    if(!live || !out || index<0 || (size_t)index>=live_forward_count)return 0;
    const lqb_tail_row *r=&live_forward[index];memset(out,0,sizeof *out);
    snprintf(out->title,sizeof out->title,"%s",r->title);
    snprintf(out->artist,sizeof out->artist,"%s",r->artist);
    out->dur_ms=r->dur_ms;return 1;
}
/* Publish only after the owner has received worker completion. During
 * a pending dispatch, continue showing the last confirmed replay cursor. */
static int publish_forward(void){
    size_t n=0;
    if((live->copy_back || (live->replay_active && live->status==LQC_WINDOW_WAIT)) && live->history &&
       live->history_cursor<live->history_count){
        n=live->history_count-live->history_cursor-1;
        if(n>LQC_HISTORY_LIMIT-1)n=LQC_HISTORY_LIMIT-1;
    }
    int changed=n!=live_forward_count;
    for(size_t i=0;i<n;i++){
        const lq_song *song=&lqc_history_at(live,live->history_cursor+1+i)->song;
        lqb_tail_row row={0};
        const char *base=strrchr(song->path,'/');base=base?base+1:song->path;
        snprintf(row.title,sizeof row.title,"%s",song->title[0]?song->title:base);
        snprintf(row.artist,sizeof row.artist,"%s",song->artist);
        row.dur_ms=song->dur_ms;
        if(i>=live_forward_count || strcmp(row.title,live_forward[i].title) ||
           strcmp(row.artist,live_forward[i].artist) || row.dur_ms!=live_forward[i].dur_ms)changed=1;
        live_forward[i]=row;
    }
    live_forward_count=n;return changed;
}
/* Owner-published display data only; never dereference the controller
 * while an asynchronous worker has it. Original IDs are NOT jump IDs. */
int lqui_live_tail(mdb_qrow_t *out,int cap,int *more){
    if(more)*more=-1;
    if(!live || !live_tail_known || !out || cap<0)return 0;
    size_t offset=live_tail_total-live_tail_remaining,n=0;
    if(offset<live_tail_count){
        n=live_tail_count-offset;if(n>(size_t)cap)n=(size_t)cap;
    }
    for(size_t i=0;i<n;i++){
        const lqb_tail_row *v=&live_tail[offset+i];
        memset(&out[i],0,sizeof out[i]);
        snprintf(out[i].title,sizeof out[i].title,"%s",v->title);
        snprintf(out[i].artist,sizeof out[i].artist,"%s",v->artist);
        out[i].dur_ms=v->dur_ms;
    }
    if(more)*more=(int)(live_tail_remaining-n);
    return (int)n;
}
static void finish_live(void);
/* After an ambiguous transition stock may still own a copy of manual
 * rows. Never automatically capture that copy as a new original list. */
static char queue_fault[96];
static void external_navigation_count(unsigned after,int track_direction,uint64_t pressed_ms,unsigned known_keys);
static void live_complete(void);
static int edits_blocked(void){
    return busy || (live && (live_runner.pending ||
        (!lqr_editable(&live_runner) && !(live_stock_tail && live->status==LQC_TAIL_WAIT))));
}
static int start_worker(void);
static void finish_shadow(void);
static lv_obj_t *modal,*page_prev,*page_next;
static int modal_kind; /* 1 = song menu, 2 = editor or editor action */
static lqa_selection selection;
static lqa_selection *group_selection;
static size_t group_count;
static int64_t group_pid;
static int group_single;
static lqui_remove_track_cb remove_track;
static uint64_t selection_library,selection_media;
static size_t page,edit_index;
static int64_t edit_revision,edit_occ;
static void editor(void);
static void page_cb(lv_event_t *e);
static int submit(int op,int reopen);
static lqd drag;
static struct {
    lv_obj_t *scrim;
    lqp_row_key key;
    int64_t revision;
    size_t first;
} drag_guard;
/* Owner only. Never restore children of a dialog being deleted. */
static void drag_reset(int restore){
    lqd_reset(&drag,restore);
    memset(&drag_guard,0,sizeof drag_guard);
}
int lqui_enabled(void){return cfg_get_int("queue_preview",LQUI_SAVED_DEFAULT)!=0 || ui_queue_slot_qualified();}
int lqui_experiment_mode(void){return ui_queue_experiment_mode();}
int lqui_select_experiment(int mode){
    if(mode==ui_queue_experiment_mode())return ui_queue_set_experiment_mode(mode);
    if(busy || live || shadow || live_ticket){
        ui_toast("Finish playback or start another list first");return 0;
    }
    if(ui_queue_single_active()){
        lql_anchor a;unsigned after;
        if(!ui_queue_live_anchor(&a) || !ui_queue_boundary_mode(&a,0,&after))return 0;
    }
    if(!ui_queue_set_experiment_mode(mode))return 0;
    lqw_reset(&boundary_watch);watch_report.valid=0;
    return 1;
}
static int local(void){return lqui_enabled() && playback_source()==PB_SRC_LOCAL && !ui_receiver_in_use() && !ui_cast_session_active();}
static void release_selection(void){free(group_selection);group_selection=NULL;group_count=0;group_pid=0;group_single=0;remove_track=NULL;}
static void deleted(lv_event_t *e){
    if(lv_event_get_target(e)==modal){drag_reset(0);modal=NULL;page_prev=page_next=NULL;modal_kind=0;release_selection();}
}
void lqui_close(void){
    drag_reset(1);
    page_prev=page_next=NULL;
    if(modal){
        lv_obj_t *m=modal;modal=NULL;modal_kind=0;
        lv_obj_add_flag(m,LV_OBJ_FLAG_HIDDEN);lv_obj_delete_async(m);
    }
    release_selection();
}
static void close_cb(lv_event_t *e){(void)e;lqui_close();}
static ui_dialog_t dialog(const char *title){
    lqui_close();
    ui_dialog_t d=ui_dialog_menu_create(lv_layer_top());modal=d.scrim;
    lv_obj_add_event_cb(modal,deleted,LV_EVENT_DELETE,NULL);
    ui_on(modal,close_cb,LV_EVENT_CLICKED,NULL,"localqueue.dismiss",UI_CORE);
    lv_obj_t *t=ui_dialog_label(&d,title);lv_obj_set_style_text_font(t,TF(USER_18),0);lv_obj_set_style_text_color(t,TC(TEXT_PRIMARY),0);
    lv_label_set_long_mode(t,LV_LABEL_LONG_DOT);
    return d;
}
static lv_obj_t *button(lv_obj_t *parent,const char *label,lv_event_cb_t cb,void *ud){
    return ui_menu_list_row(parent,label,NULL,NULL,THEME_CLR_TEXT_PRIMARY,cb,ud,"localqueue.action");
}
static void danger(lv_obj_t *parent,const char *label,lv_event_cb_t cb,void *ud){
    ui_menu_list_row(parent,label,NULL,NULL,THEME_CLR_STATUS_DANGER,cb,ud,"localqueue.destructive");
}
static void footer(ui_dialog_t *d,const char *label,lv_event_cb_t cb){
    ui_dialog_menu_button(d,label,THEME_CLR_TEXT_SECONDARY,cb,"localqueue.dismiss");
}
static void subtitle(ui_dialog_t *d,const char *text){
    if(!text || !*text)return;
    lv_obj_t *s=ui_dialog_label(d,text);lv_label_set_long_mode(s,LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s,TF(USER_14),0);lv_obj_set_style_text_color(s,TC(TEXT_MUTED),0);
}
static void edit_cb(lv_event_t *e);
static void row_key_delete(lv_event_t *e){free(lv_event_get_user_data(e));}
/* The value label is an independent handle; the song row still opens the
 * usual move/remove menu. No per-row allocation besides the existing key.
 * Reorder displayed rows or drop onto an adjacent-page arrow; write once on clean release. */
static void drag_cb(lv_event_t *e){
    lv_event_code_t code=lv_event_get_code(e);
    lv_obj_t *handle=lv_event_get_target(e);
    if(code==LV_EVENT_DELETE){
        if(drag.handle==handle)drag_reset(0);
        return;
    }
    if(code==LV_EVENT_PRESSED){
        const lqp_row_key *key=lv_event_get_user_data(e);
        if(drag.row || edits_blocked() || !local() || !cache_ok || modal_kind!=2 ||
           !lqp_row_current(key,cache_publication,&cache))return;
        lv_point_t p;if(!lqd_point(&p))return;
        lv_obj_t *row=lv_obj_get_parent(handle),*list=lv_obj_get_parent(row);
        lv_obj_t *viewport=lv_obj_get_parent(list),*body=viewport?lv_obj_get_parent(viewport):NULL;
        size_t first=page*PAGE;
        if(!body || lv_obj_get_parent(body)!=modal || key->index<first || key->index-first>=PAGE)return;
        if(!lqd_start(&drag,handle,viewport,key->index-first,&p))return;
        drag_guard.scrim=modal;drag_guard.key=*key;drag_guard.revision=cache.revision;drag_guard.first=first;
        return;
    }
    if(!drag.row || drag.handle!=handle)return;
    if(code==LV_EVENT_PRESS_LOST){drag_reset(1);return;}
    if(modal!=drag_guard.scrim || edits_blocked() || !local() || !cache_ok || cache.revision!=drag_guard.revision ||
       !lqp_row_current(&drag_guard.key,cache_publication,&cache)){drag_reset(1);return;}
    lv_point_t p;if(!lqd_point(&p)){drag_reset(1);return;}
    if(code==LV_EVENT_PRESSING){
        if(!lqd_update(&drag,&p))drag_reset(1);
    }else if(code==LV_EVENT_RELEASED){
        int to=lqd_release_global(&drag,&p,drag_guard.first,cache.n,page_prev,page_next);
        if(to>=0 && (size_t)to<cache.n){
            edit_occ=drag_guard.key.occurrence;edit_revision=drag_guard.revision;
            edit_publication=drag_guard.key.publication;edit_index=(size_t)to;
            drag_reset(0);
            if(submit(J_MOVE,1))lqui_close();
        }else drag_reset(0);
    }
}
static void track_row(lv_obj_t *parent,size_t i,int reorder){
    const lq_song *s=&cache.items[i].song;
    char duration[16]={0};
    if(s->dur_ms>0){long long sec=((long long)s->dur_ms+500)/1000;snprintf(duration,sizeof duration,"%lld:%02lld",sec/60,sec%60);}
    lqp_row_key *key=malloc(sizeof *key);
    if(key)*key=(lqp_row_key){cache_publication,i,cache.items[i].occurrence};
    char secondary[LQ_TEXT+24];
    const char *artist=s->artist[0]?s->artist:"Unknown artist";
    if(reorder && duration[0])snprintf(secondary,sizeof secondary,"%s | %s",duration,artist);
    else snprintf(secondary,sizeof secondary,"%s",artist);
    lv_obj_t *row=ui_menu_list_row(parent,s->title[0]?s->title:"Untitled",secondary,reorder?":::":duration,
                     THEME_CLR_TEXT_PRIMARY,key?edit_cb:NULL,key,"localqueue.track");
    if(key){
        lv_obj_add_event_cb(row,row_key_delete,LV_EVENT_DELETE,key);
        if(reorder){
            lv_obj_t *handle=lv_obj_get_child(row,2);
            lqd_handle_flags(handle);
            kit_menu_row(row,KIT_MENU_SUB|KIT_MENU_VALUE|KIT_MENU_HANDLE);
            lv_obj_set_style_text_font(handle,TF(UI_20),0);
            ui_menu_row_refit(row);
            lv_obj_set_style_text_align(handle,LV_TEXT_ALIGN_CENTER,0);
            ui_on(handle,drag_cb,LV_EVENT_PRESSED,key,"localqueue.drag",UI_CORE);
            lv_obj_add_event_cb(handle,drag_cb,LV_EVENT_PRESSING,key);
            lv_obj_add_event_cb(handle,drag_cb,LV_EVENT_RELEASED,key);
            lv_obj_add_event_cb(handle,drag_cb,LV_EVENT_PRESS_LOST,key);
            lv_obj_add_event_cb(handle,drag_cb,LV_EVENT_DELETE,NULL);
        }
    }else lv_obj_add_state(row,LV_STATE_DISABLED);
}
static void *worker(void *unused){
    (void)unused;lq *q=0;
    if(job.op==J_CONTROLLER){
        /* No UI callback on this thread. Only the single scheduled phase
         * owns the controller. SD lease protects stock reads. */
        if(sd_io_begin()){
            job.result=lqr_work(job.controller,job.phase);
            if(job.phase==LQR_PREPARE && job.result==LQC_PREPARED && !job.controller->preview){
                job.tail_total=lqb_tail_remaining(&job.controller->plan,0);
                if(job.tail_total){
                    size_t cap=job.tail_total<LQB_TAIL_PREVIEW?job.tail_total:LQB_TAIL_PREVIEW;
                    job.tail=calloc(cap,sizeof *job.tail);
                    if(job.tail)job.tail_count=lqb_tail_preview(SONG_DB,&job.controller->original,&job.controller->plan,job.tail,cap);
                }
            }
            if(job.phase==LQR_SAVE && job.result==LQC_SAVED && job.controller->error==LQ_OK)
                job.read_ok=lq_snapshot(job.controller->queue,&job.result_view)==LQ_OK;
            if(job.result==LQC_PREPARED && job.phase==LQR_PREPARE && job.controller->preview && job.controller->explicit_next){
                /* Exercise exactly the prepared Next plan; never stage
                 * durably or invoke a player command in preview. */
                unsigned ticket=mdb_reserved_slot_claim();
                if(ticket){
                    job.probe_rc=lqc_probe_prepared(job.controller,&job.probe);
                    mdb_reserved_slot_release(ticket);
                }else job.probe_rc=LQ_STALE;
            }
            sd_io_end();
        }else job.result=LQC_REFUSED;
        goto finished;
    }
    if(job.op==J_READ || job.op==J_PROBE){
        job.result=lq_open_readonly(&q,LQ_DEFAULT_DB);
        /* A first-run read of a missing store is an empty queue, not a
         * reason to create a database or begin an initialization write. */
        if(job.op==J_READ && job.result!=LQ_OK && access(LQ_DEFAULT_DB,F_OK)!=0 && errno==ENOENT){
            job.result=LQ_OK;job.read_ok=1;goto finished;
        }
    }else job.result=lq_open(&q,LQ_DEFAULT_DB);
    if(job.result!=LQ_OK)goto finished;
    if(job.op==J_NEXT || job.op==J_ADD){
        lq_song *songs=calloc(job.count,sizeof *songs);
        if(!songs)job.result=LQ_ERROR;
        else if(!sd_io_begin())job.result=LQ_STALE;
        else{
            if(job.library!=ipc_library_epoch() || job.media!=sd_io_media_generation())job.result=LQ_STALE;
            else if(job.single)job.result=lqa_resolve_playlist_track(SONG_DB,job.pid,job.group,songs);
            else job.result=lqa_resolve_many(SONG_DB,job.pid,job.group?job.group:&job.selected,job.count,songs);
            if(job.result==LQ_OK && (job.library!=ipc_library_epoch() || job.media!=sd_io_media_generation()))job.result=LQ_STALE;
            if(job.result==LQ_OK){
                int64_t revision;job.result=lq_validate_revision(q,&revision);
                if(job.result==LQ_OK && (job.library!=ipc_library_epoch() || job.media!=sd_io_media_generation()))job.result=LQ_STALE;
                if(job.result==LQ_OK)job.result=lq_add(q,revision,songs,job.count,job.op==J_NEXT);
            }
            sd_io_end();
        }
        free(songs);
    }else if(job.op==J_PROBE){
        lq_view v={0};lqb_stock stock={0};lqb_plan plan={0};
        job.result=lq_snapshot(q,&v);
        if(job.result==LQ_OK && !v.n)job.result=LQ_INVALID;
        if(job.result==LQ_OK && v.revision!=job.revision)job.result=LQ_STALE;
        if(job.result==LQ_OK){
            if(!sd_io_begin())job.result=LQ_STALE;
            else{
                if(job.anchor.library!=ipc_library_epoch() || job.anchor.media!=sd_io_media_generation())job.result=LQ_STALE;
                else job.result=lqb_capture(SONG_DB,job.anchor.mode==1,job.anchor.row_id,job.anchor.path,&stock);
                if(job.result==LQ_OK){
                    const lqb_row *r=&stock.base[stock.order[stock.current]];
                    if(r->flags!=job.anchor.flags || (job.anchor.track>0 && r->track!=job.anchor.track) || job.anchor.library!=ipc_library_epoch() ||
                       job.anchor.media!=sd_io_media_generation())job.result=LQ_STALE;
                    else{
                        job.result=lqb_make_plan(&v,&stock,0,&plan);
                        /* Qualify the exact type-5 insertion order on this firmware.
                         * This transaction ALWAYS rolls back, even on success. */
                        if(job.result==LQ_OK){
                            unsigned ticket=mdb_reserved_slot_claim();
                            if(!ticket)job.result=LQ_STALE;
                            else{
                                job.result=lqs_probe_plan(SONG_DB,&v,&stock,&plan,job.anchor.mode==1,LQS_PROBE_WINDOWS,&job.probe);
                                mdb_reserved_slot_release(ticket);
                            }
                        }
                    }
                }
                sd_io_end();
            }
        }
        if(job.result==LQ_OK)job.planned=plan.n;
        if(job.op==J_PROBE && job.result==LQ_OK){
            job.read_ok=lq_snapshot(q,&job.result_view)==LQ_OK;
            if(!job.read_ok || !lqp_view_equal(&v,&job.result_view))job.result=LQ_STALE;
        }
        lqb_plan_free(&plan);lqb_stock_free(&stock);lq_view_free(&v);
    }else if(job.op==J_MOVE || job.op==J_REMOVE || job.op==J_CLEAR){
        /* cache is immutable while busy; publish only after worker completion. */
        int op=job.op==J_MOVE?LQ_EDIT_MOVE:job.op==J_REMOVE?LQ_EDIT_REMOVE:LQ_EDIT_CLEAR;
        job.result=cache.revision==job.revision?lq_edit(q,&cache,op,job.occurrence,job.to):LQ_STALE;
    }
    if(!job.read_ok)job.read_ok=lq_snapshot(q,&job.result_view)==LQ_OK;
    if(job.op==J_PROBE && job.result==LQ_OK &&
       (!job.read_ok || job.result_view.revision!=job.revision))job.result=LQ_STALE;
    if(job.op==J_READ && !job.read_ok)job.result=LQ_ERROR;
    lq_close(q);
finished:
    free(job.group);job.group=NULL;
    atomic_store_explicit(&done,1,memory_order_release);
    ui_notify(UI_WAKE_QUEUE);return NULL;
}
static void probe_notice(int rc,const lqs_probe_summary *probe,size_t planned,unsigned elapsed){
    if(rc==LQ_OK){
        char msg[128];
        if(probe->checked<planned)snprintf(msg,sizeof msg,"Partial check: %zu/%zu tracks, %zu sections. More untested.",probe->checked,planned,probe->windows);
        else snprintf(msg,sizeof msg,"Order check: %zu tracks fit in %zu section%s. Preview only.",planned,probe->windows,probe->windows==1?"":"s");
        fprintf(stderr,"queue plan probe: checked=%zu planned=%zu windows=%zu first=%zu elapsed=%u ms (rollback only)\n",
                probe->checked,planned,probe->windows,probe->first,elapsed);
        ui_toast(msg);
    }else ui_toast(rc==LQS_UNSUPPORTED?"Player cannot preserve this queue order":rc==LQ_FULL?"Player list too large for queue":rc==LQ_INVALID?"Add a track to the queue first":"Player or library changed - try again");
}
void lqui_deliver(void){
    /* Worker publishes once, before the existing UI wake pipe. A delayed
     * wake or fallback timer cannot complete the next job twice. */
    if(!busy || !atomic_exchange_explicit(&done,0,memory_order_acquire))return;
    if(worker_timer){lv_timer_delete(worker_timer);worker_timer=NULL;}
    busy=0;
    if(job.op==J_CONTROLLER){
        if(live && job.controller==live){live_complete();return;}
        /* Save phase/cookie before completion: lqr may schedule its next
         * worker and overwrite job. No pending worker is touched here. */
        int phase=job.phase;uint64_t serial=job.serial;
        if(shadow){
            lql_anchor now;
            if(job.result==LQC_REFUSED || !local() || !cache_ok ||
               cache.revision!=shadow->expected_revision ||
               (shadow->status==LQC_PREPARED && !lqp_view_equal(&cache,&shadow->view)) ||
               !ui_queue_live_anchor(&now) || !lql_same(&shadow_anchor,&now))
                lqr_cancel(&shadow_runner);
            lqr_complete(&shadow_runner,phase,serial,lv_tick_get());
            if(!shadow_runner.pending){
                int explicit_next=shadow->explicit_next;
                if(explicit_next){
                    int rc=shadow->status==LQC_PREVIEW_DONE?job.probe_rc:
                           shadow->error==LQ_OK?LQ_STALE:shadow->error;
                    probe_notice(rc,&job.probe,shadow->plan.n,(unsigned)(lv_tick_get()-job.submitted_at));
                }
                finish_shadow();
                if(explicit_next && screen_current()==SCR_UPNEXT && local() && !modal)editor();
            }
        }
        return;
    }
    if(job.op==J_READ && job.read_ok && cache_ok && lqp_view_equal(&cache,&job.result_view)){
        lq_view_free(&job.result_view);return; /* unchanged view: no LVGL rebuild */
    }
    /* Compare with the view the user actually asked to check, BEFORE
     * publishing the worker snapshot (even a replacement with equal revision). */
    if(job.op==J_PROBE && job.result==LQ_OK &&
       (!job.read_ok || !cache_ok || !lqp_view_equal(&cache,&job.result_view)))job.result=LQ_STALE;
    if(job.read_ok){
        if(!cache_ok || !lqp_view_equal(&cache,&job.result_view))cache_publication++;
        lq_view_free(&cache);cache=job.result_view;memset(&job.result_view,0,sizeof job.result_view);cache_ok=1;
    }else{if(cache_ok)cache_publication++;cache_ok=0;}
    if(job.op==J_PROBE){
        lql_anchor now;
        if(job.result==LQ_OK && (!local() || !ui_queue_live_anchor(&now) || !cache_ok ||
           !lql_same(&job.anchor,&now) || cache.revision!=job.revision))job.result=LQ_STALE;
        probe_notice(job.result,&job.probe,job.planned,(unsigned)(lv_tick_get()-job.submitted_at));
    }else if(job.op!=J_READ){
        const char *msg=job.result==LQ_OK?(job.op==J_NEXT?"Saved at front":job.op==J_ADD?"Added to saved queue":job.op==J_CLEAR?"Queue cleared":job.op==J_REMOVE?"Removed from queue":"Queue reordered"):
            job.result==LQ_FULL?"Queue is full":job.result==LQ_STALE?"Queue or library changed - try again":"Couldn't update queue";
        ui_toast(msg);
    }
    if(live && !live_runner.pending && cache_ok && job.result==LQ_OK &&
       job.op!=J_READ && job.op!=J_PROBE){
        if(lqc_copy_edited(live,&cache))live_stock_tail=0;
        /* The edit worker may have crossed a boundary. Recheck now,
         * not after the previous polling deadline. */
        live->poll_at=lv_tick_get()-250u;
    }
    if(job.op==J_MOVE && job.result==LQ_OK && cache_ok)page=lqp_page_for(job.to,cache.n);
    if(screen_current()==SCR_UPNEXT && local()){
        /* Rebuild the modal as well as the screen whenever the published
         * snapshot changes. Old page row indices must never address new items. */
        int reopen=modal_kind==2 || (job.reopen && !modal);
        if(modal_kind==2)lqui_close();
        upnext_manual_changed();
        if(reopen && !modal)editor();
    }else if(modal_kind==2)lqui_close();
}
static int submit_job(int op,int reopen){
    if(edits_blocked() || (live && op==J_PROBE)){
        if(op!=J_READ)ui_toast("Queue is busy - try again");
        return 0;
    }
    /* The complete original suffix is already playing in stock order.
     * Relinquish follow for a new manual edit, never discard an unstaged
     * suffix. The ordinary boundary observer can admit the new queue. */
    int relinquish=live && live_stock_tail && live->status==LQC_TAIL_WAIT &&
                   !lqr_editable(&live_runner) && op!=J_READ;
    memset(&job,0,sizeof job);job.op=op;job.reopen=reopen;job.submitted_at=lv_tick_get();
    if(op==J_READ){load_attempted=1;load_attempt=job.submitted_at;}
    if(op==J_PROBE){
        if(!cache_ok || !cache.n || !ui_queue_live_anchor(&job.anchor)){
            ui_toast("Play local music in order or shuffle first");return 0;
        }
        job.revision=cache.revision;
    }
    if(op==J_NEXT || op==J_ADD){
        job.selected=selection;job.library=selection_library;job.media=selection_media;job.count=group_count?group_count:1;job.pid=group_pid;job.single=group_single;
        if(group_count){job.group=malloc(group_count*sizeof *job.group);if(!job.group){ui_toast("Out of memory");return 0;}memcpy(job.group,group_selection,group_count*sizeof *job.group);}
    }
    else if(op!=J_PROBE){
        if(op!=J_READ && (!cache_ok || cache_publication!=edit_publication || cache.revision!=edit_revision)){
            ui_toast("Queue changed - try again");return 0;
        }
        job.revision=edit_revision;job.occurrence=edit_occ;job.to=edit_index;
    }
    if(relinquish){
        lqr_cancel(&live_runner);finish_live();
        lqw_reset(&boundary_watch);watch_report.valid=0;
    }
    return start_worker();
}
static void worker_fallback(lv_timer_t *t){(void)t;lqui_deliver();}
static int start_worker(void){
    /* Keep the existing 80 ms timer as a fallback for isolated hosts or
     * a failed wake pipe. Normal completion is event-driven. */
    worker_timer=lv_timer_create(worker_fallback,80,NULL);
    if(!worker_timer){free(job.group);job.group=NULL;if(job.op!=J_CONTROLLER && job.op!=J_READ)ui_toast("Queue unavailable");
        return 0;}
    atomic_store_explicit(&done,0,memory_order_relaxed);busy=1;
    pthread_t th;pthread_attr_t attr;
    int rc=pthread_attr_init(&attr);
    if(!rc){
        rc=pthread_attr_setdetachstate(&attr,PTHREAD_CREATE_DETACHED);
        if(!rc)rc=pthread_attr_setstacksize(&attr,128*1024);
        if(!rc)rc=pthread_create(&th,&attr,worker,NULL);
        pthread_attr_destroy(&attr);
    }
    if(rc){busy=0;free(job.group);job.group=NULL;lv_timer_delete(worker_timer);worker_timer=NULL;
        if(job.op!=J_CONTROLLER && job.op!=J_READ)ui_toast("Queue unavailable");
        return 0;}
    return 1;
}
/* The actual owner/worker path is exercised in read-only mode. Acquire
 * here fences only this UI's queue work, NOT the stock slot. The controller
 * has an independent preview stop before any stage or send is possible. */
static int shadow_acquire(void *ctx){(void)ctx;return local() && !busy && cache_ok && cache.n;}
static void shadow_release(void *ctx){(void)ctx;}
static int shadow_observe(void *ctx,lqc_sample *sample){
    (void)ctx;lql_anchor a;
    return local() && ui_queue_live_anchor(&a) && lql_same(&shadow_anchor,&a) && lql_sample(&a,sample);
}
static int shadow_send(void *ctx,const lqc_sample *sample,const char *frame,unsigned *after){
    (void)ctx;(void)sample;(void)frame;(void)after;return 0;
}
static int shadow_schedule(void *ctx,int phase,uint64_t serial,lqc *controller){
    (void)ctx;if(busy || !shadow || controller!=shadow || phase!=LQR_PREPARE)return 0;
    memset(&job,0,sizeof job);job.op=J_CONTROLLER;job.phase=phase;job.serial=serial;job.controller=controller;
    return start_worker();
}
static void finish_shadow(void){
    if(!shadow || shadow_runner.pending)return;
    fprintf(stderr,"queue %s runner: state=%d error=%d planned=%zu remaining=%zu elapsed=%u ms (preview, no send)\n",
            shadow->explicit_next?"Next":"boundary",shadow->status,shadow->error,shadow->plan.n,
            shadow->original.n?shadow->original.n-shadow->original.current-(shadow->explicit_next?1u:0u):0,
            (unsigned)(lv_tick_get()-shadow_started));
    lqc_destroy(shadow);free(shadow);shadow=NULL;shadow_runner.controller=NULL;
}
static int begin_shadow(const lql_anchor *current){
    if(shadow || live || busy || !cache_ok || !cache.n)return 0;
    lqc_sample request;
    if(!current || !lql_sample(current,&request))return 0;
    shadow=calloc(1,sizeof *shadow);if(!shadow)return 0;
    shadow_anchor=*current;shadow_started=lv_tick_get();
    const lqc_ops ops={shadow_acquire,shadow_release,shadow_observe,shadow_send};
    if(lqc_init_deferred(shadow,LQ_DEFAULT_DB,SONG_DB,&ops,NULL,1,cache.revision)!=LQ_OK){
        free(shadow);shadow=NULL;return 0;
    }
    if(!shadow_runner.submit)lqr_init(&shadow_runner,shadow,shadow_schedule,NULL);
    else if(!lqr_rebind(&shadow_runner,shadow)){finish_shadow();return 0;}
    if(!lqr_next(&shadow_runner,&request)){finish_shadow();return 0;}
    return 1;
}
/* An ambiguous dispatch cannot immediately reuse the slot. In the
 * opt-in copy experiment wait for a different confirmed loaded identity
 * or a new player generation; never release just because time elapsed.
 * This is still a copy assumption, not proof of all stock readers. */
static void live_release_proven(void){
    if(!live_retired || !live_ticket || !ui_queue_slot_released(live_ticket,live_attempt))return;
    unsigned gen=ipc_generation();
    if(gen==retired_generation){
        track_state_t raw;unsigned serial,toggle,after;
        if(!ipc_resume_snapshot(&raw,&serial,&toggle,&after) ||
           raw.player_generation!=gen || !raw.have_track || !raw.player_confirmed ||
           raw.provisional || raw.playback_token==retired_token)return;
    }
    mdb_reserved_slot_release(live_ticket);live_ticket=0;live_retired=0;
}
static int live_copy_pause(void *ctx,const lqc_sample *s){
    (void)ctx;
    track_state_t raw;unsigned tx,after;
    if(!s || !local() || !mdb_reserved_slot_held(live_ticket) ||
       !ipc_queue_identity(&raw,&tx) || tx!=s->e.transport ||
       raw.player_generation!=s->e.generation || raw.playback_token!=s->e.token ||
       raw.pos_id!=s->e.row_id || raw.path_seq!=s->e.path_seq ||
       strcmp(raw.path,s->path) || s->e.library!=ipc_library_epoch() ||
       s->e.media!=sd_io_media_generation())return 0;
    return ipc_queue_copy_pause_guarded(&raw,tx,&after)==0;
}
static int live_acquire(void *ctx){
    (void)ctx;
    if(!local() || busy || shadow || !cache_ok || !cache.n ||
       live_ticket || live_attempt==UINT64_MAX || !ui_queue_slot_qualified())return 0;
    live_ticket=mdb_reserved_slot_claim();
    if(!live_ticket)return 0;
    if(!ui_queue_slot_qualified()){
        mdb_reserved_slot_release(live_ticket);live_ticket=0;return 0;
    }
    return 1;
}
static void live_release(void *ctx){(void)ctx; /* retirement owns the writer ticket */}
/* Worker reads only the immutable admitted anchor, owner-held ticket
 * (not released until the worker completes), atomic revocation and
 * thread-safe generation getters. Never use LVGL or local() here. */
static int live_stage_fence(void *ctx,const lqc_sample *s){
    (void)ctx;
    return !atomic_load_explicit(&live_stage_revoked,memory_order_acquire) &&
        mdb_reserved_slot_held(live_ticket) && ipc_queue_epoch()==s->e.transport &&
        ipc_generation()==s->e.generation && ipc_library_epoch()==s->e.library &&
        sd_io_media_generation()==s->e.media && ipc_queue_epoch()==s->e.transport &&
        !atomic_load_explicit(&live_stage_revoked,memory_order_acquire);
}
static int live_observe(void *ctx,lqc_sample *sample){
    (void)ctx;lql_anchor a;
    if(!local() || !live_ticket || live_retired || !mdb_reserved_slot_held(live_ticket))return 0;
    if(live && live->wire_state>=LQC_WIRE_ACCEPTED)return ui_queue_follow_sample(sample);
    return ui_queue_live_anchor(&a) && lql_sample(&a,sample);
}
static int live_legacy_send(void *ctx,const lqc_sample *s,const char *frame,unsigned *after){
    (void)ctx;(void)s;(void)frame;(void)after;return 0;
}
static int live_window_next(void *ctx,const lqc_sample *s){
    (void)ctx;return ui_queue_slot_qualified() && live_ticket && !live_retired &&
        ui_queue_window_qualified(live_ticket,live_attempt,s,LQC_INTENT_NEXT);
}
static int live_window_key_stop(void *ctx,const lqc_sample *s){
    (void)ctx;
    if(!s || !live_key.direction || live_key.epoch!=s->e.transport ||
       lv_tick_get()-live_key.at>LQ_BOUNDARY_AGE_MS || !live_ticket || live_retired)return 0;
    track_state_t raw;unsigned serial;uint64_t received_ms;
    return ipc_queue_raw_report(&raw,&serial,&received_ms) &&
        lq_key_report_after(live_key.pressed_ms,received_ms,live_key.serial,serial) &&
        raw.state==2 && raw.player_generation==s->e.generation && raw.playback_token==s->e.token &&
        raw.pos_id_valid && raw.pos_id==s->e.row_id && !strcmp(raw.path,s->path) &&
        ui_queue_window_qualified(live_ticket,live_attempt,s,LQC_INTENT_KEY_STOP);
}
static int live_window_end(void *ctx,const lqc_sample *s){
    if(live_initial_key_stop)return live_window_key_stop(ctx,s);
    (void)ctx;return ui_queue_slot_qualified() && live_ticket && !live_retired &&
        ui_queue_window_qualified(live_ticket,live_attempt,s,LQC_INTENT_END);
}
static int live_handback(void *ctx,const lqc_sample *s,int intent){
    (void)ctx;
    if(!live_ticket || live_retired || live_attempt==UINT64_MAX ||
       (intent==LQC_INTENT_KEY_STOP && !live_window_key_stop(NULL,s)))return 0;
    /* A possible mode command can itself touch stock state. Invalidate
     * older release evidence conservatively, even on refusal. */
    uint64_t prior=live_attempt++;
    return ui_queue_restore_mode_end(s,live_ticket,prior,intent);
}
static int live_send_intent(void *ctx,const lqc_sample *s,int intent,unsigned *after){
    (void)ctx;lql_anchor a;
    if(!s || !after || (intent!=LQC_INTENT_NEXT && intent!=LQC_INTENT_BOUNDARY && intent!=LQC_INTENT_END && intent!=LQC_INTENT_KEY_STOP) ||
       !local() || !live_ticket || live_retired || live_attempt==UINT64_MAX ||
       !ui_queue_slot_qualified() || !mdb_reserved_slot_held(live_ticket))return 0;
    /* For continuation, the preceding attempt's proof must remain valid
     * until the new wire attempt. On failure the slot stays quarantined. */
    if(intent==LQC_INTENT_END || intent==LQC_INTENT_KEY_STOP){
        if(live_initial_key_stop)intent=LQC_INTENT_KEY_STOP;
        if(!(intent==LQC_INTENT_KEY_STOP?live_window_key_stop(NULL,s):live_window_end(NULL,s)))return 0;
        uint64_t prior=live_attempt++;
        int ok=ui_queue_live_send_end(s,live_ticket,prior,after,intent,live->window_count==1 || live->replay_active);
        live_initial_key_stop=0;
        if(ok)live_mode_lock=1;
        return ok;
    }
    if(live_attempt && live && live->dynamic && live->replanned && !live_window_next(NULL,s))return 0;
    a=(lql_anchor){.generation=s->e.generation,.transport=s->e.transport,.token=s->e.token,
        .library=s->e.library,.media=s->e.media,.mode=s->mode,.row_id=s->e.row_id,
        .flags=s->e.flags,.track=s->e.track,.playing=s->e.playing,.pos_seq=s->e.pos_seq,.path_seq=s->e.path_seq,
        .position_ms=s->e.position_ms,.duration_ms=s->duration_ms};
    memcpy(a.path,s->path,sizeof a.path);
    ++live_attempt;
    int ok=ui_queue_live_send_mode(&a,live_ticket,after,intent==LQC_INTENT_NEXT,live->window_count==1 || live->replay_active);
    if(ok)live_mode_lock=1;
    return ok;
}
static void live_retire(void *ctx,int status,int wire,unsigned gen,unsigned before,unsigned after,uint64_t token){
    (void)ctx;(void)status;(void)before;(void)after;
    if(!live_ticket)return;
    if(wire==LQC_WIRE_NONE ||
       (wire==LQC_WIRE_STARTED && ui_queue_slot_released(live_ticket,live_attempt))){
        /* Disco's acknowledged-copy assumption, experiment only. */
        mdb_reserved_slot_release(live_ticket);live_ticket=0;
    }else{
        retired_generation=gen;retired_token=token;
        live_retired=1;live_release_proven();
    }
}
static int live_schedule(void *ctx,int phase,uint64_t serial,lqc *controller){
    (void)ctx;
    if(busy || !live || controller!=live || phase==LQR_NONE ||
       (phase==LQR_CONTINUE && !ui_queue_slot_qualified()))return 0;
    if(phase==LQR_CONTINUE && drag.row)drag_reset(1);
    memset(&job,0,sizeof job);job.op=J_CONTROLLER;job.phase=phase;job.serial=serial;job.controller=controller;
    return start_worker();
}
static void finish_live(void){
    if(!live || live_runner.pending || live->held)return;
    int status=live->status,handback=live->handback_result,error=live->error;
    fprintf(stderr,"queue live batch: terminal=%d error=%d wire=%d consumed=%zu\n",
            status,live->error,live->wire_state,live->index);
    if(status<0){
        const char *reason=live->failure?live->failure:
            status==LQC_SAVE_FAILED?"Save failed":
            status==LQC_CANCELLED?"Session cancelled":"Start refused";
        const char *detail=status==LQC_TIMEOUT?"timeout":
            error==LQS_UNSUPPORTED?"unsupported order/slot":
            error==LQ_STALE?"state changed":error==LQ_INVALID?"invalid plan":
            error==LQ_FULL?"limit reached":"I/O or player";
        snprintf(queue_fault,sizeof queue_fault,"%s (%s)",reason,detail);
        fprintf(stderr,"queue: %s, source=%d rows=%zu\n",queue_fault,live->source_id,live->window_count);
        lqw_reset(&boundary_watch);initial_key.valid=key_anchor_valid=watch_report.valid=0;
    }
    lqc_destroy(live);free(live);live=NULL;live_runner.controller=NULL;
    free(live_tail);live_tail=NULL;live_tail_count=live_tail_total=live_tail_remaining=0;live_tail_known=0;
    live_forward_count=0;live_stock_tail=0;live_mode_lock=0;live_key.direction=0;save_key.direction=0;save_key.count=0;live_initial_key_stop=0;live_position.valid=0;
    if(screen_current()==SCR_UPNEXT && local())upnext_manual_changed();
    if(status<0 && local())ui_toast(queue_fault);
    else if(handback<0 && local())ui_toast("Play mode restore pending");
}
static void live_complete(void){
    int phase=job.phase;uint64_t serial=job.serial;
    /* Snapshot is produced by the SAVE worker, after the durable delete.
     * Publish it even when cancellation arrived during that worker. */
    int changed=0;
    if(phase==LQR_PREPARE && job.result==LQC_PREPARED){
        free(live_tail);live_tail=job.tail;job.tail=NULL;
        live_tail_count=job.tail_count;live_tail_total=live_tail_remaining=job.tail_total;
        live_tail_known=1;changed=1;
    }
    free(job.tail);job.tail=NULL;
    if(phase==LQR_SAVE && job.result==LQC_SAVED && live->error==LQ_OK){
        if(job.read_ok){
            int view_changed=!cache_ok || !lqp_view_equal(&cache,&job.result_view);
            if(view_changed)cache_publication++;
            changed|=view_changed;
            lq_view_free(&cache);cache=job.result_view;memset(&job.result_view,0,sizeof job.result_view);
            cache_ok=1;
        }else{if(cache_ok)cache_publication++;cache_ok=0;changed=1;}
    }
    lq_view_free(&job.result_view);
    if(job.result==LQC_REFUSED || !local() || !ui_queue_slot_qualified() ||
       (phase==LQR_PREPARE && live->status==LQC_PREPARED &&
        (!cache_ok || !lqp_view_equal(&cache,&live->view))))
        lqr_cancel(&live_runner);
    if(phase==LQR_VERIFY&&save_key.direction){
        /* This worker performed reads only. Invalidate its stale sample
         * and let the owner re-verify the final native-copy ordinal. */
        live->verification_keys=save_key.count;
        save_key.direction=0;save_key.count=0;
    }
    lqr_complete(&live_runner,phase,serial,lv_tick_get());
    if(phase==LQR_CONTINUE)live_key.direction=0;
    if(!live_runner.pending && live->ack.result==LQB_STARTED && live->last_token==live->ack.token &&
       (!live_position.valid || live_position.token!=live->last_token ||
        lql_position_fresh(live->ack.last_seq,live_position.seq))){
        live_position.token=live->last_token;live_position.ms=live->ack.position;
        live_position.seq=live->ack.last_seq;live_position.at=lv_tick_get();
        live_position.observed_ms=ui_wake_now();live_position.valid=1;
    }
    if(phase==LQR_SAVE && save_key.direction){
        int direction=save_key.direction;unsigned keys=save_key.count;
        save_key.direction=0;save_key.count=0;
        if(save_key.epoch==ipc_queue_epoch())
            external_navigation_count(save_key.epoch,direction,save_key.pressed_ms,keys);
    }
    if(!live_runner.pending && live->held){
        /* Keep stock rendering through transient final-tail ACK reports.
         * Switch back only after a replan actually stages manual songs. */
        int stock_tail=live_stock_tail;
        if(lqc_tail_handoff(live))stock_tail=1;
        else if(live->copy_back || live->copy_dirty)stock_tail=0;
        else if(phase==LQR_CONTINUE && live->status==LQC_PENDING &&
                (live->replay_active || live->index<live->view.n))stock_tail=0;
        if(stock_tail!=live_stock_tail){live_stock_tail=stock_tail;changed=1;}
        if(live->status==LQC_WINDOW_WAIT || live->status==LQC_PLAYING || live->status==LQC_TAIL_WAIT)
            changed|=publish_forward();
    }
    if(!live_runner.pending && live->held && live_tail_known){
        size_t remaining=lqb_tail_remaining(&live->plan,live->index);
        if(remaining<=live_tail_remaining && remaining!=live_tail_remaining){
            live_tail_remaining=remaining;changed=1;
        }
    }
    if(!live_runner.pending && !live->held){finish_live();return;}
    if(changed && screen_current()==SCR_UPNEXT && local()){
        int reopen=modal_kind==2;if(reopen)lqui_close();
        upnext_manual_changed();if(reopen && !modal)editor();
    }
    finish_live();
}
static int begin_live(const lql_anchor *previous,const lql_anchor *current,int end,int physical_next){
    if(queue_fault[0] || !ui_queue_slot_qualified() || live || shadow || busy || live_ticket ||
       !cache_ok || !cache.n || !current || !lql_track_known(current))return 0;
    lqc_sample request;
    if(!lql_sample(previous?previous:current,&request))return 0;
    live=calloc(1,sizeof *live);if(!live)return 0;
    const lqc_ops ops={live_acquire,live_release,live_observe,live_legacy_send};
    /* One ordered plan. Single rows are a compatibility fallback. */
    if(lqc_init_deferred(live,LQ_DEFAULT_DB,SONG_DB,&ops,NULL,0,cache.revision)!=LQ_OK ||
       lqc_set_transport(live,live_send_intent,live_retire)!=LQ_OK ||
       lqc_set_stage_fence(live,live_stage_fence)!=LQ_OK){
        lqc_destroy(live);free(live);live=NULL;return 0;
    }
    if(lqc_enable_segments(live)!=LQ_OK || lqc_set_window_end(live,live_window_end)!=LQ_OK ||
        lqc_enable_dynamic(live)!=LQ_OK || lqc_set_window_next(live,live_window_next)!=LQ_OK ||
        lqc_set_window_key_stop(live,live_window_key_stop)!=LQ_OK ||
        lqc_enable_history(live)!=LQ_OK || lqc_enable_tail_end(live)!=LQ_OK ||
        lqc_enable_editable_tail(live)!=LQ_OK || lqc_require_source_id(live)!=LQ_OK ||
        lqc_set_handback(live,live_handback)!=LQ_OK ||
        lqc_set_copy_pause(live,live_copy_pause)!=LQ_OK ||
        lqc_prefer_copy(live)!=LQ_OK){
        lqc_destroy(live);free(live);live=NULL;return 0;
    }
    atomic_store_explicit(&live_stage_revoked,0,memory_order_release);
    if(!live_runner.submit)lqr_init(&live_runner,live,live_schedule,NULL);
    else if(!lqr_rebind(&live_runner,live)){finish_live();return 0;}
    live->native_tail=1;
    live->isolated_end=end && ui_queue_single_active();
    if(end && physical_next){
        live_initial_key_stop=1;
        live_key.epoch=request.e.transport;live_key.serial=initial_key.serial;
        live_key.at=initial_key.at;live_key.pressed_ms=initial_key.pressed_ms;
        live_key.direction=1;live_key.position=initial_key.anchor.position_ms;
    }
    initial_key.valid=0;
    if(!(end?lqr_end(&live_runner,&request):previous?(physical_next?lqr_begin_key(&live_runner,&request):lqr_begin(&live_runner,&request)):lqr_next(&live_runner,&request))){
        finish_live();return 0;
    }
    return 1;
}
static int live_copy_next(void *ctx,const lqc_sample *s,unsigned *after){
    (void)ctx;
    track_state_t raw;unsigned tx;
    if(!s || !local() || !ui_queue_slot_qualified() ||
       !mdb_reserved_slot_held(live_ticket) || !ipc_queue_identity(&raw,&tx) ||
       tx!=s->e.transport || raw.player_generation!=s->e.generation ||
       raw.playback_token!=s->e.token || raw.pos_id!=s->e.row_id ||
       raw.path_seq!=s->e.path_seq || strcmp(raw.path,s->path) ||
       s->e.library!=ipc_library_epoch() || s->e.media!=sd_io_media_generation())return 0;
    return ipc_queue_copy_next_guarded(&raw,tx,after)==0;
}
void lqui_external_navigation(unsigned after,int track_direction,uint64_t pressed_ms){
    external_navigation_count(after,track_direction,pressed_ms,1);
}
static void external_navigation_count(unsigned after,int track_direction,uint64_t pressed_ms,unsigned known_keys){
    /* A store-only edit worker never owns the controller. Keep the
     * physical navigation epoch even while it publishes the new queue;
     * otherwise a simultaneous button press cancels the whole session.
     * The controller worker remains exclusive until its completion. */
    initial_key.valid=0;
    if(!local())return;
    unsigned now=lv_tick_get();
    if(!live){
        if(track_direction==1 && cache_ok && (cache.n || (busy && (job.op==J_NEXT || job.op==J_ADD)))){
            /* The player and UI read evdev independently. Prefer the last
             * pre-key observation if the new A2 already reached IPC. */
            if(key_anchor_valid && key_anchor.transport+1u==after &&
               now-key_anchor_at<=LQ_BOUNDARY_AGE_MS){
                initial_key.anchor=key_anchor;
                initial_key.prior_proven=pressed_ms && key_anchor_observed_ms<=pressed_ms;
                initial_key.anchor.transport=after;
                initial_key.valid=1;
            }else if(ui_queue_watch_anchor(&initial_key.anchor) && initial_key.anchor.transport==after &&
                     lqw_key_anchor_valid(&initial_key.anchor)){
                uint64_t received;
                initial_key.valid=1;
                initial_key.prior_proven=pressed_ms &&
                    ipc_queue_position_evidence(initial_key.anchor.pos_seq,&received) && received<=pressed_ms;
            }
            if(initial_key.valid){
                track_state_t raw;uint64_t received_ms;
                initial_key.at=now;initial_key.pressed_ms=pressed_ms;
                if(!ipc_queue_raw_report(&raw,&initial_key.serial,&received_ms))
                    initial_key.pressed_ms=0;
            }
        }
        key_anchor_valid=0;
        return;
    }
    if(live_runner.pending==LQR_SAVE||live_runner.pending==LQR_VERIFY){
        if(save_key.count<=LQC_KEY_BURST_LIMIT)save_key.count++;
        save_key.epoch=after;save_key.direction=track_direction;save_key.pressed_ms=pressed_ms;
        return;
    }
    if((busy && job.op==J_CONTROLLER) || live_runner.pending || live_runner.cancelled)return;
    live_key.direction=0;
    lqc_sample s;
    if(!ui_queue_follow_sample(&s) || s.e.transport!=after)return;
    live->isolated_end=ui_queue_single_active();
    int route=lqc_physical_navigation_count(live,&s,known_keys);
    if(!route&&lqc_pending_copy_keys(live,&s,known_keys,now))return;
    if(route)live->poll_at=now-250u;
    if(!route || (route==1 && !lqc_copy_at_edge(live,track_direction)))return;
    /* Arm on the classified key and acknowledged epoch, even if stock
     * has already reset the position or is between A2/A103 reports.
     * The later STOP/restart must independently prove exact row identity. */
    track_state_t raw;unsigned serial=0;uint64_t received_ms;
    (void)ipc_queue_raw_report(&raw,&serial,&received_ms);
    long prior=-1;unsigned seq=0;
    if(live_position.valid && live_position.token==live->last_token &&
       now-live_position.at<=LQ_BOUNDARY_AGE_MS &&
       (!pressed_ms || live_position.observed_ms<=pressed_ms)){
        prior=live_position.ms;seq=live_position.seq;
    }
    if(s.e.confirmed && !s.e.provisional && s.e.token==live->last_token &&
       s.e.row_id==live->ack.row && s.e.position_ms>=0){
        uint64_t pos_received;
        /* If an A103 beat the evdev reader, do not call its reset
         * position the pre-key position. Prefer the saved checkpoint. */
        if(pressed_ms && ipc_queue_position_evidence(s.e.pos_seq,&pos_received) &&
           pos_received<=pressed_ms){prior=s.e.position_ms;seq=s.e.pos_seq;}
    }
    live_key.epoch=after;live_key.serial=serial;live_key.at=now;live_key.pressed_ms=pressed_ms;
    live_key.direction=track_direction;live_key.position=prior;live_key.position_seq=seq;
}

int lqui_transport_next(void){
    if(!local() || !ui_queue_slot_qualified())return 0;
    if(live){
        /* Never inject a second play command into an admitted worker.
         * Once batch playback is acknowledged, ordinary Next remains stock
         * navigation; cancel follow rather than delete unverified entries. */
        if(busy || live_runner.pending || live->status==LQC_PENDING){
            ui_toast("Queue is starting - try again");return -1;
        }
        int tail_navigation=live->dynamic && live->history && live->status==LQC_TAIL_WAIT;
        if(live->copy_back){
            if(lqc_copy_next(live,lv_tick_get(),live_copy_next))return 1;
            finish_live();ui_toast("Queue not ready - try again");return -1;
        }
        if(live->copy_dirty){
            if(lqr_copy_replan(&live_runner))return 1;
            finish_live();ui_toast("Queue not ready - try again");return -1;
        }
        if(!live->dynamic && live->status==LQC_TAIL_WAIT && live->index<live->plan.n){
            if(lqc_copy_next(live,lv_tick_get(),live_copy_next))return 1;
            finish_live();ui_toast("Queue not ready - try again");return -1;
        }
        if(live->prefer_copy && !live->dynamic && live->status==LQC_WINDOW_WAIT &&
           live->index==live->plan.n)return 1; /* no target: keep last row/history */
        if(live_stock_tail && !tail_navigation &&
           (live->status!=LQC_WINDOW_WAIT || !cache_ok || !cache.n)){
            lqr_cancel(&live_runner);finish_live();return 0;
        }
        if(live->dynamic && (live->status==LQC_WINDOW_WAIT || tail_navigation)){
            lqc_sample request;
            if(ui_queue_follow_sample(&request) && lqr_window_next(&live_runner,&request))return 1;
            finish_live();ui_toast("Queue not ready - try again");return -1;
        }
        if(!live->dynamic && live->status==LQC_PLAYING){
            if(lqc_copy_next(live,lv_tick_get(),live_copy_next))return 1;
            finish_live();ui_toast("Queue not ready - try again");return -1;
        }
        lqr_cancel(&live_runner);finish_live();return 0;
    }
    lql_anchor a;
    /* Once a live queue has priority, a busy edit/admission must not
     * silently send the ordinary stock Next and skip the intended head. */
    if(busy && (job.op==J_NEXT || job.op==J_ADD || (cache_ok && cache.n))){
        ui_toast("Queue is updating - try again");return -1;
    }
    if(!cache_ok || !cache.n || queue_fault[0])return 0;
    /* Repeat/Single are not supported by this adapter. Leave the saved
     * queue intact and let stock handle Next instead of blocking it. */
    int mode=ui_play_mode_now();
    if(mode>=2 && mode<=4)return 0;
    if(ui_queue_live_anchor(&a) && begin_live(NULL,&a,0,0))return 1;
    ui_toast("Queue not ready - try again");return -1;
}
int lqui_transport_previous(void){
    if(!local() || !ui_queue_slot_qualified() || !live)return 0;
    if(busy || live_runner.pending || live->status==LQC_PENDING){
        ui_toast("Queue is starting - try again");return -1;
    }
    /* Confirmed original-tail rows retain their history cursor, even
     * though Up Next is showing the stock suffix. The controller checks
     * the exact current occurrence again before any explicit replay. */
    int tail_navigation=live->dynamic && live->history && live->status==LQC_TAIL_WAIT;
    int copy_navigation=live->prefer_copy && !live->dynamic && lqr_editable(&live_runner);
    if(!copy_navigation && (!live->dynamic || (live->status!=LQC_WINDOW_WAIT && !tail_navigation))){
        lqr_cancel(&live_runner);finish_live();return 0;
    }
    lqc_sample request;
    if(!ui_queue_follow_sample(&request) || !request.e.confirmed || request.e.provisional){
        ui_toast("Queue not ready - try again");return -1;
    }
    /* Restart after three seconds, otherwise replay the previous
     * occurrence. A restart is a soft seek, not a slot rewrite. */
    if(request.e.position_ms>=3000 || !lqc_history_can_previous(live)){
        if(ui_seek_to(0)==0)return 1;
        ui_toast("Couldn't restart song");return -1;
    }
    if(lqr_window_previous(&live_runner,&request))return 1;
    finish_live();ui_toast("Queue not ready - try again");return -1;
}
/* At a materialized edge stock can restart the current row, or simply
 * leave it playing. Use a timestamped A103 rewind or (after the grace
 * period) plausible continuing progress, never a guessed timer alone.
 * The guarded continuation sends a type-5 copy, NOT another stock skip. */
static int live_key_playing(const lqc_sample *sample,int allow_noop){
    uint64_t received_ms;
    if(!sample || !sample->e.playing || !lqc_soft_checkpoint(live,sample) ||
       !ipc_queue_position_evidence(sample->e.pos_seq,&received_ms))return 0;
    int restarted=lq_key_restarted(live_key.pressed_ms,received_ms,live_key.position_seq,
                                 sample->e.pos_seq,live_key.position,sample->e.position_ms);
    if(!restarted && !(allow_noop &&
       lq_key_noop(live_key.pressed_ms,received_ms,live_key.position_seq,sample->e.pos_seq,
                   live_key.position,sample->e.position_ms)))return 0;
    if(!live_window_next(NULL,sample))return 0;
    int direction=live_key.direction;long prior=live_key.position;
    live_key.direction=0;
    if(direction<0){
        if(prior<3000 && lqc_history_can_previous(live))
            return lqr_window_previous(&live_runner,sample);
        if(!restarted){
            /* Stock did not restart. Seek only the guarded same row,
             * without a second Previous or slot rewrite. */
            track_state_t raw;unsigned tx,after;
            if(ipc_queue_identity(&raw,&tx) && tx==sample->e.transport &&
               raw.player_generation==sample->e.generation && raw.playback_token==sample->e.token &&
               raw.pos_id==sample->e.row_id && raw.path_seq==sample->e.path_seq &&
               !strcmp(raw.path,sample->path) && sample->e.library==ipc_library_epoch() &&
               sample->e.media==sd_io_media_generation())
                return ipc_queue_copy_restart_guarded(&raw,tx,&after)==0;
        }
        return 0;
    }
    if(live->dynamic)return lqr_window_next(&live_runner,sample);
    if(live->copy_dirty)return lqr_copy_replan(&live_runner);
    return 0; /* clean native copy, at the logical end */
}
static int submit(int op,int reopen){return submit_job(op,reopen);}
void lqui_refresh(void){if(local() && !busy)submit(J_READ,0);}
/* Preview only: load the saved queue on startup without visiting Up Next.
 * A busy/corrupt store is retried slowly, never on every player report. */
void lqui_watch_tick(unsigned now,const track_state_t *report,int playing){
    if(live){
        if(!local() || !ui_queue_slot_qualified()){
            atomic_store_explicit(&live_stage_revoked,1,memory_order_release);
            lqr_cancel(&live_runner);
        }
        else if(!busy && !live_runner.pending){
            /* The existing IPC wake already delivers new identity and
             * position reports. Reuse it for every live playback phase;
             * unchanged reports retain the existing bounded fallback. */
            unsigned epoch=ipc_queue_epoch();
            int fresh=report && lqp_report_changed(&watch_report,
                report->player_generation,report->seq,epoch,playing);
            /* Stop a dirty native copy before its obsolete next row.
             * Only rebase the epoch returned by our own guarded mode
             * frame, never a concurrent key, seek or list replacement. */
            if(!live_key.direction && !live->dynamic && live->window_count>1 &&
               lqc_window_editable(live) && !live->copy_back &&
               live->copy_dirty!=ui_queue_single_active() && report &&
               (!live->copy_dirty || lqm_near_end(report->position_ms,report->duration_ms))){
                lql_anchor a;lqc_sample s;unsigned after;
                if(ui_queue_live_anchor(&a) && lql_sample(&a,&s) && lqc_soft_checkpoint(live,&s) &&
                   ui_queue_boundary_mode(&a,live->copy_dirty,&after)){
                    live->ack.transport=epoch=after;
                }
            }
            live->isolated_end=ui_queue_single_active();
            if(live_key.direction && !live_initial_key_stop){
                lqc_sample sample;
                int have=ui_queue_follow_sample(&sample);
                if(epoch!=live_key.epoch){
                    /* Pause/resume after a gesture revokes its STOP
                     * authority, but an exclusively soft same-row intent
                     * should keep the queue rather than discard history. */
                    if(have && (sample.e.playing || sample.paused) && lqc_soft_checkpoint(live,&sample))
                        live_key.direction=0;
                    else{live_key.direction=0;lqr_cancel(&live_runner);finish_live();return;}
                }else{
                    if(have && (fresh || now-live_key.at>=LQ_KEY_WINDOW_MS || now-live->poll_at>=250u)){
                        if(live_window_key_stop(NULL,&sample) &&
                           lqr_key_stop(&live_runner,live_key.direction,live_key.position))return;
                        if(live_key_playing(&sample,now-live_key.at>=LQ_KEY_WINDOW_MS))return;
                    }
                    if(live_key.direction){
                        int same=have && sample.e.confirmed && !sample.e.provisional &&
                            sample.e.token==live->last_token && sample.e.row_id==live->ack.row;
                        int key_state=lq_key_pending(now-live_key.at,1,same,
                            have && (sample.e.playing || sample.paused));
                        if(key_state==LQ_KEY_REFUSE){live_key.direction=0;lqr_cancel(&live_runner);finish_live();return;}
                        if(key_state==LQ_KEY_CLEAR)live_key.direction=0;
                        else if(!have || !sample.e.playing)return; /* key STOP is not EOF in ANY playback phase */
                    }
                }
            }
            if(fresh && !live_key.direction && playing && report->playback_token==live->last_token &&
               report->pos_id_valid && report->pos_id==live->ack.row &&
               report->position_ms>=0 && lql_position_fresh(report->pos_seq,report->path_seq)){
                live_position.token=report->playback_token;live_position.ms=report->position_ms;
                live_position.seq=report->pos_seq;live_position.at=now;
                live_position.observed_ms=ui_wake_now();live_position.valid=1;
            }
            if(live->status==LQC_WINDOW_WAIT && !live->copy_dirty && !live->copy_nav){
                if(fresh || now-live->poll_at>=250u){
                    live->poll_at=now;
                    lqr_continue(&live_runner);
                }
            }else{
                if(fresh && (live->status==LQC_PENDING || live->copy_dirty ||
                   report->playback_token!=live->last_token || !playing ||
                   epoch!=live->ack.transport))
                    live->poll_at=now-250u;
                lqr_poll(&live_runner,now);
            }
        }
        if(!local() && modal)lqui_close();
        finish_live();return;
    }
    live_release_proven();
    if(!local()){if(modal)lqui_close();lqw_reset(&boundary_watch);watch_report.valid=0;initial_key.valid=0;key_anchor_valid=0;return;}
    if(!cache_ok){
        lqw_reset(&boundary_watch);watch_report.valid=0;
        initial_key.valid=0;key_anchor_valid=0;
        if(!busy && lqp_load_due(load_attempted,now,load_attempt,
            screen_current()==SCR_UPNEXT && ui_screen_backlight_on(),ui_queue_slot_qualified()))submit(J_READ,0);
        return;
    }
    /* Preview is a saved queue and explicit order check, not a perpetual
     * simulation of a feature that cannot send playback commands. */
    if(!ui_queue_slot_qualified()){lqw_reset(&boundary_watch);watch_report.valid=0;initial_key.valid=0;key_anchor_valid=0;return;}
    /* An in-flight first Add/Play Next may publish a nonempty cache only
     * after the natural boundary. Keep watching during that edit. */
    int adding=busy && (job.op==J_NEXT || job.op==J_ADD);
    if(!cache.n && !adding && !busy)queue_fault[0]=0;
    if((queue_fault[0] || (!cache.n && !adding)) && ui_queue_single_active()){
        lql_anchor a;unsigned after;
        if(ui_queue_live_anchor(&a))ui_queue_boundary_mode(&a,0,&after);
    }
    if(queue_fault[0] || (!cache.n && !adding)){lqw_reset(&boundary_watch);watch_report.valid=0;initial_key.valid=0;key_anchor_valid=0;return;}
    if(!report)return;
    unsigned epoch=ipc_queue_epoch();
    int changed=lqp_report_changed(&watch_report,report->player_generation,report->seq,epoch,playing);
    if(initial_key.valid && (epoch!=initial_key.anchor.transport || now-initial_key.at>LQ_BOUNDARY_AGE_MS))initial_key.valid=0;
    if(!changed && !((boundary_watch.pending || initial_key.valid) && !busy))return;
    if(initial_key.valid && report->playback_token!=initial_key.anchor.token){
        lql_anchor current;
        if(ui_queue_watch_anchor(&current) && lqw_valid(&current)){
            if(lqw_key_next_candidate(&initial_key.anchor,&current)){
                if(busy)return; /* store edit publishes before admission */
                if(drag.row)drag_reset(1);
                if(begin_live(&initial_key.anchor,&current,0,1)){lqw_reset(&boundary_watch);return;}
            }
            initial_key.valid=0;
        }
    }
    /* Invalidate even during a metadata gap; an explicit Previous, pause
     * or mode change must not bridge the old near-end observation. */
    lqw_fence(&boundary_watch,report->player_generation,epoch);
    lql_anchor current,previous;
    if(!ui_queue_watch_anchor(&current)){lqw_feed(&boundary_watch,NULL,now,NULL);return;}
    /* Arm before stock chooses a successor. The unchanged occurrence
     * remains the anchor, so the worker copies everything AFTER it. */
    if(!initial_key.valid && cache.n && !live_ticket && !shadow && lqw_valid(&current) &&
       !ui_queue_single_active() && lqm_near_end(current.position_ms,current.duration_ms)){
        unsigned after;
        if(ui_queue_boundary_mode(&current,1,&after)){
            current.transport=after;
            lqw_reset(&boundary_watch);
        }
    }
    if(changed && lqw_key_anchor_valid(&current)){
        key_anchor=current;key_anchor_at=now;key_anchor_observed_ms=ui_wake_now();key_anchor_valid=1;
    }
    /* The stock list may leave its final row playing on physical
     * Next. Same-row progress after the bounded key window can admit
     * the saved head without inventing an original successor. */
    if(initial_key.valid && now-initial_key.at>=LQ_KEY_WINDOW_MS &&
       lql_same(&initial_key.anchor,&current) && current.playing){
        uint64_t pos_received;
        if(initial_key.prior_proven && ipc_queue_position_evidence(current.pos_seq,&pos_received) &&
           lq_key_noop(initial_key.pressed_ms,pos_received,initial_key.anchor.pos_seq,
                       current.pos_seq,initial_key.anchor.position_ms,current.position_ms)){
            if(busy)return;
            if(drag.row)drag_reset(1);
            if(begin_live(NULL,&current,0,0)){lqw_reset(&boundary_watch);return;}
        }
        initial_key.valid=0;
    }
    /* Next at the original list's final row can yield a retained STOP
     * instead of a new token. The prepare worker still proves last-row
     * adjacency (there is no original successor to preserve). */
    if(initial_key.valid && !current.playing && lql_same(&initial_key.anchor,&current)){
        track_state_t raw;unsigned serial;uint64_t received_ms;
        if(ipc_queue_raw_report(&raw,&serial,&received_ms) && raw.state==2 &&
           raw.pos_id_valid && raw.pos_id==current.row_id && raw.playback_token==current.token &&
           raw.player_generation==current.generation && !strcmp(raw.path,current.path) &&
           lq_key_report_after(initial_key.pressed_ms,received_ms,initial_key.serial,serial)){
            if(busy)return;
            if(drag.row)drag_reset(1);
            if(begin_live(NULL,&current,1,1)){lqw_reset(&boundary_watch);return;}
        }
    }
    if(current.playing && lqp_midtrack(report->have_track,report->player_confirmed,report->provisional,
                                          current.pos_seq,current.path_seq,current.position_ms,current.duration_ms)){
        lqw_reset(&boundary_watch);return;
    }
    if(lqw_end_candidate(&boundary_watch,&current,now)){
        if(busy){
            if(!boundary_watch.pending)lqw_defer(&boundary_watch,&boundary_watch.last,&current,now,1);
            return;
        }
        if(drag.row)drag_reset(1);
        if(begin_live(NULL,&current,1,0)){lqw_reset(&boundary_watch);return;}
        boundary_watch.pending=0;
    }
    int hit=changed && lqw_feed(&boundary_watch,&current,now,&previous);
    if(busy){
        if(hit)lqw_defer(&boundary_watch,&previous,&current,now,0);
        return;
    }
    if(boundary_watch.pending){
        if(hit)boundary_watch.pending=0; /* prefer the newest real transition */
        else {
            int deferred=lqw_take(&boundary_watch,&current,now,&previous);
            if(deferred==2){
                if(drag.row)drag_reset(1);
                if(begin_live(NULL,&current,1,0)){lqw_reset(&boundary_watch);return;}
            }else hit=deferred==1;
        }
    }
    if(hit){
        if(drag.row)drag_reset(1);
        if(begin_live(&previous,&current,0,0))lqw_reset(&boundary_watch);
    }
}
static void song_action(lv_event_t *e){
    int op=(int)(intptr_t)lv_event_get_user_data(e);
    if(!local() || selection_library!=ipc_library_epoch() || selection_media!=sd_io_media_generation()){
        lqui_close();ui_toast("Library changed - try again");return;
    }
    if(op==J_NEXT || op==J_ADD){if(submit(op,0))lqui_close();}
    else if(op==-1 && !group_count){int id=(int)selection.id;lqui_close();plpick_set_ids(&id,1);screen_show(SCR_PLPICK);}
    else if(op==-2 && group_single && group_count==1 && remove_track){
        long pid=(long)group_pid;long long occ=group_selection[0].id;
        lqui_remove_track_cb cb=remove_track;lqui_close();cb(pid,occ);
    }
}
void lqui_song_menu(const mdb_song_t *song){
    if(!local() || !song || song->id<=0){ui_toast("Local queue unavailable");return;}
    memset(&selection,0,sizeof selection);selection.id=song->id;selection.track=song->track;
    snprintf(selection.title,sizeof selection.title,"%s",song->title);snprintf(selection.artist,sizeof selection.artist,"%s",song->artist);
    selection_library=ipc_library_epoch();selection_media=sd_io_media_generation();
    ui_dialog_t d=dialog(song->title[0]?song->title:"Untitled");modal_kind=1;
    subtitle(&d,song->artist);
    button(d.content,"Play Next",song_action,(void*)(intptr_t)J_NEXT);
    button(d.content,"Add to Queue",song_action,(void*)(intptr_t)J_ADD);
    button(d.content,"Add to Playlist",song_action,(void*)(intptr_t)-1);
    footer(&d,"Cancel",close_cb);
    ui_dialog_finalize(&d);
}
static int group_ok(int n){
    if(!local()){ui_toast("Local queue unavailable");return 0;}
    if(n<1){ui_toast("Nothing to add");return 0;}
    if(n>LQ_LIMIT){ui_toast("Queue limit: 400 songs");return 0;}
    return 1;
}
static void group_menu(lqa_selection *rows,int n,int64_t pid,const char *title){
    char caption[64];snprintf(caption,sizeof caption,"%d songs",n);
    ui_dialog_t d=dialog(title && *title?title:"Add songs");modal_kind=1;
    group_selection=rows;group_count=(size_t)n;group_pid=pid;
    selection_library=ipc_library_epoch();selection_media=sd_io_media_generation();
    subtitle(&d,caption);
    button(d.content,"Play Next",song_action,(void*)(intptr_t)J_NEXT);
    button(d.content,"Add to Queue",song_action,(void*)(intptr_t)J_ADD);
    footer(&d,"Cancel",close_cb);ui_dialog_finalize(&d);
}
void lqui_group_menu(const mdb_song_t *const *songs,int n,const char *title){
    if(!songs || !group_ok(n))return;
    lqa_selection *rows=calloc((size_t)n,sizeof *rows);if(!rows){ui_toast("Out of memory");return;}
    for(int i=0;i<n;i++){
        if(!songs[i] || songs[i]->id<=0){free(rows);ui_toast("Library changed - try again");return;}
        rows[i].id=songs[i]->id;rows[i].track=songs[i]->track;
        snprintf(rows[i].title,sizeof rows[i].title,"%s",songs[i]->title);snprintf(rows[i].artist,sizeof rows[i].artist,"%s",songs[i]->artist);
    }
    group_menu(rows,n,0,title);
}
void lqui_playlist_menu(long pid,const mdb_playlist_display_t *songs,int n,const char *title){
    if(pid<=0 || !songs || !group_ok(n))return;
    lqa_selection *rows=calloc((size_t)n,sizeof *rows);if(!rows){ui_toast("Out of memory");return;}
    for(int i=0;i<n;i++){
        if(songs[i].occurrence<=0){free(rows);ui_toast("Playlist changed - try again");return;}
        rows[i].id=songs[i].occurrence;rows[i].track=-1;
        snprintf(rows[i].title,sizeof rows[i].title,"%s",songs[i].title);snprintf(rows[i].artist,sizeof rows[i].artist,"%s",songs[i].artist);
    }
    group_menu(rows,n,pid,title);
}
void lqui_playlist_track_menu(long pid,const mdb_playlist_display_t *song,lqui_remove_track_cb remove_cb){
    if(!local() || pid<=0 || !song || song->occurrence<=0){ui_toast("Local queue unavailable");return;}
    lqa_selection *row=calloc(1,sizeof *row);if(!row){ui_toast("Out of memory");return;}
    row->id=song->occurrence;row->track=-1;
    snprintf(row->title,sizeof row->title,"%s",song->title);snprintf(row->artist,sizeof row->artist,"%s",song->artist);
    ui_dialog_t d=dialog(row->title[0]?row->title:"Untitled");modal_kind=1;
    subtitle(&d,row->artist);
    group_selection=row;group_count=1;group_pid=pid;group_single=1;remove_track=remove_cb;
    selection_library=ipc_library_epoch();selection_media=sd_io_media_generation();
    button(d.content,"Play Next",song_action,(void*)(intptr_t)J_NEXT);
    button(d.content,"Add to Queue",song_action,(void*)(intptr_t)J_ADD);
    if(remove_cb)danger(d.content,"Remove from Playlist",song_action,(void*)(intptr_t)-2);
    footer(&d,"Cancel",close_cb);ui_dialog_finalize(&d);
}
static void editor_cb(lv_event_t *e){(void)e;page=0;editor();if(!cache_ok)lqui_refresh();}
static void back_editor(lv_event_t *e){(void)e;editor();}
static void edit_action(lv_event_t *e){
    intptr_t action=(intptr_t)lv_event_get_user_data(e);
    if(!local() || !cache_ok || cache_publication!=edit_publication || cache.revision!=edit_revision){editor();return;}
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
    const lqp_row_key *key=lv_event_get_user_data(e);
    if(!local() || !cache_ok || !lqp_row_current(key,cache_publication,&cache))return;
    if(edits_blocked()){ui_toast("Queue is updating - try again");return;}
    size_t i=key->index;
    edit_index=i;edit_revision=cache.revision;edit_publication=cache_publication;edit_occ=key->occurrence;
    ui_dialog_t d=dialog(cache.items[i].song.title[0]?cache.items[i].song.title:"Untitled");modal_kind=2;
    subtitle(&d,cache.items[i].song.artist);
    if(i){button(d.content,"Move to front",edit_action,(void*)(intptr_t)10);button(d.content,"Move up",edit_action,(void*)(intptr_t)11);}
    if(i+1<cache.n)button(d.content,"Move down",edit_action,(void*)(intptr_t)12);
    danger(d.content,"Remove from Queue",edit_action,(void*)(intptr_t)J_REMOVE);
    footer(&d,"Back",back_editor);ui_dialog_finalize(&d);
}
static void clear_cb(lv_event_t *e){
    (void)e;if(!local() || !cache_ok || edits_blocked() || !cache.n)return;
    edit_revision=cache.revision;edit_publication=cache_publication;edit_occ=0;edit_index=0;
    ui_dialog_t d=dialog("Clear the saved queue?");modal_kind=2;
    danger(d.content,"Clear Queue",edit_action,(void*)(intptr_t)J_CLEAR);footer(&d,"Cancel",back_editor);ui_dialog_finalize(&d);
}
static void probe_cb(lv_event_t *e){
    (void)e;lql_anchor anchor;
    if(!local())return;
    if(busy || live){ui_toast("Queue is busy - try again");return;}
    if(!cache_ok || !cache.n || !ui_queue_live_anchor(&anchor) || !anchor.playing){
        ui_toast("Play local music in order or shuffle first");return;
    }
    int supported=lql_track_known(&anchor);
    int started=supported?begin_shadow(&anchor):submit(J_PROBE,1);
    if(started)lqui_close();
    else if(supported)ui_toast("Player or library changed - try again");
}
static void page_cb(lv_event_t *e){
    if(busy || drag.row || !local() || !cache_ok)return;
    intptr_t dir=(intptr_t)lv_event_get_user_data(e);
    if(dir<0 && page)page--;else if(dir>0 && (page+1)*PAGE<cache.n)page++;
    editor();
}
static void play_queue_cb(lv_event_t *e){
    (void)e;
    char previous[sizeof queue_fault];
    memcpy(previous,queue_fault,sizeof previous);
    queue_fault[0]=0;
    if(lqui_transport_next()>0)lqui_close();
    else if(!queue_fault[0])memcpy(queue_fault,previous,sizeof previous);
}
static void editor_options(lv_event_t *e){
    (void)e;if(busy || !local() || !cache_ok || !cache.n)return;
    ui_dialog_t d=dialog("Queue Options");modal_kind=2;
    if(queue_fault[0]){
        subtitle(&d,queue_fault);
        subtitle(&d,"Select original list before retry");
    }else{
        subtitle(&d,"Drag ::: to reorder");
        subtitle(&d,"Drop on < or > to move page");
    }
    if(ui_queue_slot_qualified()&&!live)button(d.content,"Play Queue",play_queue_cb,NULL);
    else if(!live)button(d.content,"Check Player",probe_cb,NULL);
    danger(d.content,"Clear Queue",clear_cb,NULL);
    footer(&d,"Back",back_editor);ui_dialog_finalize(&d);
}
static lv_obj_t *page_label(lv_obj_t *root,const char *s,int y,int width,int size){
    lv_obj_t *l=indic_label_create(root);lv_label_set_text(l,s);
    lv_obj_set_width(l,width);lv_obj_align(l,LV_ALIGN_TOP_MID,0,y);
    lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(l,size==12?TF(UI_12):TF(UI_14),0);
    lv_obj_set_style_text_color(l,TC(TEXT_MUTED),0);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);kit_keep(l);return l;
}
static lv_obj_t *page_button(lv_obj_t *root,int x,int w,const char *s,lv_event_cb_t cb,void *ud,int enabled){
    lv_obj_t *b=lv_button_create(root);lv_obj_remove_style_all(b);kit_button(b);
    lv_obj_set_pos(b,x,280);lv_obj_set_size(b,w,44);
    lv_obj_set_style_radius(b,12,0);lv_obj_set_style_bg_color(b,TC(SURFACE_RAISED),0);
    lv_obj_set_style_bg_opa(b,LV_OPA_COVER,0);
    lv_obj_set_style_bg_color(b,TC(SURFACE_PRESSED),LV_STATE_PRESSED);
    lv_obj_t *l=indic_label_create(b);lv_label_set_text(l,s);
    lv_obj_set_style_text_font(l,TF(UI_16),0);
    lv_obj_set_style_text_color(l,enabled?TC(TEXT_PRIMARY):TC(TEXT_DISABLED),0);
    lv_obj_center(l);
    if(enabled)ui_on(b,cb,LV_EVENT_CLICKED,ud,"localqueue.page",UI_CORE);
    else lv_obj_add_state(b,LV_STATE_DISABLED);
    return b;
}
static void editor(void){
    if(!local()){lqui_close();return;}
    lqui_close();
    modal=lv_obj_create(lv_layer_top());modal_kind=2;
    lv_obj_remove_style_all(modal);lv_obj_set_size(modal,360,360);lv_obj_center(modal);
    lv_obj_set_style_bg_color(modal,TC(CANVAS),0);lv_obj_set_style_bg_opa(modal,LV_OPA_COVER,0);
    lv_obj_add_flag(modal,LV_OBJ_FLAG_CLICKABLE);lv_obj_clear_flag(modal,LV_OBJ_FLAG_SCROLLABLE);
    kit_overlay_page(modal);lv_obj_add_event_cb(modal,deleted,LV_EVENT_DELETE,NULL);
    /* Use native header/back and the theme kit, but group the fixed body
     * separately so header reflow cannot push the footer off the glass.
     * The short static header has a reserved 70px band. */
    lv_obj_t *body=lv_obj_create(modal);lv_obj_remove_style_all(body);
    lv_obj_set_size(body,360,360);lv_obj_clear_flag(body,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
    kit_keep(body);
    lv_obj_t *heading=ui_header_cb(modal,"Queue",close_cb);
    /* The native header can be taller in large/dot-matrix themes. Measure
     * it once at creation, then take space from the scrollable list instead
     * of covering captions or pushing the fixed footer off the round glass. */
    kit_pass(modal);lv_obj_update_layout(modal);
    int top=LV_MAX(70,lv_obj_get_y(heading)+lv_obj_get_height(heading)+8);
    int pitch=LV_MAX(16,lv_font_get_line_height(TF(UI_12))+2);
    int list_top=LV_MIN(192,top+2*pitch+4);
    page_label(body,live?"Playing queue":queue_fault[0]?"Queue paused - see Options":!ui_queue_slot_qualified()?"Saved queue - playback off":
        lqp_queue_mode_supported(ui_play_mode_now())?"Up next":"Waiting for Order or Shuffle",top,224,12);
    page=lqp_page_clamp(page,cache_ok?cache.n:0);
    size_t end=(page+1)*PAGE;if(end>cache.n)end=cache.n;
    char caption[80];
    if(cache_ok && cache.n){
        size_t unknown;uint64_t minutes=lqp_duration(&cache,&unknown)/60000u;
        snprintf(caption,sizeof caption,"%zu-%zu of %zu | %llu min%s",page*PAGE+1,end,cache.n,
                 (unsigned long long)minutes,unknown?" + ?":"");
        page_label(body,caption,top+pitch,248,12);
        lv_obj_t *viewport=lv_obj_create(body);lv_obj_remove_style_all(viewport);
        lv_obj_set_pos(viewport,54,list_top);lv_obj_set_size(viewport,252,276-list_top);
        lv_obj_set_scroll_dir(viewport,LV_DIR_VER);lv_obj_add_flag(viewport,LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_clear_flag(viewport,LV_OBJ_FLAG_SCROLL_CHAIN);
        lv_obj_set_scrollbar_mode(viewport,LV_SCROLLBAR_MODE_AUTO);
        lv_obj_t *list=lv_obj_create(viewport);lv_obj_remove_style_all(list);
        lv_obj_set_size(list,LV_PCT(100),LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(list,LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(list,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(list,2,0);lv_obj_clear_flag(list,LV_OBJ_FLAG_SCROLLABLE);
        for(size_t i=page*PAGE;i<end;i++)track_row(list,i,1);
    }else page_label(body,cache_ok?"No songs queued":busy?"Loading...":"Reopen Up Next to retry",164,240,14);
    page_prev=page_button(body,78,44,"<",page_cb,(void*)(intptr_t)-1,cache_ok && page>0);
    page_button(body,128,104,"Options",editor_options,NULL,cache_ok && cache.n);
    page_next=page_button(body,238,44,">",page_cb,(void*)(intptr_t)1,cache_ok && end<cache.n);
    kit_pass(modal);
}
int lqui_section(lv_obj_t *parent,int mode){
    if(!local())return 0;
    lv_obj_t *box=lv_obj_create(parent);lv_obj_remove_style_all(box);
    lv_obj_set_width(box,268);lv_obj_set_height(box,LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(box,6,0);lv_obj_clear_flag(box,LV_OBJ_FLAG_SCROLLABLE);
    char title[80];if(cache_ok)snprintf(title,sizeof title,"Queue (%zu)",cache.n);
    else snprintf(title,sizeof title,"Queue");
    lv_obj_t *heading=indic_label_create(box);lv_label_set_text(heading,title);
    lv_obj_set_width(heading,244);lv_obj_set_style_text_align(heading,LV_TEXT_ALIGN_LEFT,0);
    lv_obj_set_style_text_font(heading,TF(UI_14),0);lv_obj_set_style_text_color(heading,TC(TEXT_MUTED),0);kit_section(heading);
    if(cache_ok)for(size_t i=0;i<cache.n && i<3;i++)track_row(box,i,0);
    button(box,cache_ok && cache.n?"Edit Queue":"View Queue",editor_cb,NULL);
    lv_obj_t *note=indic_label_create(box);lv_label_set_text(note,lqp_queue_caption(cache_ok,cache.n,
        ui_queue_slot_qualified(),live!=NULL,live_forward_count>0,mode));
    lv_label_set_long_mode(note,LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(note,TF(UI_12),0);lv_obj_set_style_text_color(note,TC(TEXT_MUTED),0);
    lv_obj_set_width(note,244);lv_obj_set_style_text_align(note,LV_TEXT_ALIGN_CENTER,0);
    return 1;
}
