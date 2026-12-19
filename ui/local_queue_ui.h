/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_UI_H
#define DISKOS_LOCAL_QUEUE_UI_H
#include "lvgl/lvgl.h"
#include "musicdb.h"
#include "ipc.h"
#define LQUI_SAVED_DEFAULT 1
int lqui_enabled(void);
/* Explicit live playback preference persists; default remains saved-only. */
int lqui_experiment_mode(void);
int lqui_select_experiment(int mode);
/* 0: ordinary stock Next; 1: admitted async queue Next; -1: refused.
 * The hardware qualification gate is closed by default. */
int lqui_transport_next(void);
void lqui_external_navigation(unsigned after,int track_direction,uint64_t pressed_ms); /* observe only; never send */
int lqui_transport_previous(void);
/* Logical, read-only display of the captured original tail while a live
 * session owns playback. more=-1 means preparation has not published it. */
int lqui_live_active(void);
int lqui_mode_locked(void); /* owner-published accepted queue dispatch; no worker access */
int lqui_live_forward_count(void);
int lqui_live_forward_row(int index,mdb_qrow_t *out);
int lqui_live_tail(mdb_qrow_t *out,int cap,int *more);
void lqui_song_menu(const mdb_song_t *song);
void lqui_group_menu(const mdb_song_t *const *songs,int n,const char *title);
void lqui_playlist_menu(long pid,const mdb_playlist_display_t *songs,int n,const char *title);
typedef void (*lqui_remove_track_cb)(long pid,long long occurrence);
void lqui_playlist_track_menu(long pid,const mdb_playlist_display_t *song,lqui_remove_track_cb remove_cb);
void lqui_close(void);
void lqui_refresh(void);
void lqui_deliver(void); /* owner consumes the worker mailbox on existing UI wake */
void lqui_watch_tick(unsigned now,const track_state_t *report,int playing); /* passive diagnostics */
int lqui_section(lv_obj_t *parent,int mode); /* 1 if the preview section was created */
void upnext_manual_changed(void);
#endif
