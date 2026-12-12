/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_UI_H
#define DISKOS_LOCAL_QUEUE_UI_H
#include "lvgl/lvgl.h"
#include "musicdb.h"
int lqui_enabled(void);
void lqui_song_menu(const mdb_song_t *song);
void lqui_group_menu(const mdb_song_t *const *songs,int n,const char *title);
void lqui_playlist_menu(long pid,const mdb_playlist_display_t *songs,int n,const char *title);
typedef void (*lqui_remove_track_cb)(long pid,long long occurrence);
void lqui_playlist_track_menu(long pid,const mdb_playlist_display_t *song,lqui_remove_track_cb remove_cb);
void lqui_close(void);
void lqui_refresh(void);
void lqui_watch_tick(unsigned now); /* passive preview diagnostics, owner thread */
int lqui_watch_urgent(unsigned now); /* short wake deadline near a boundary only */
int lqui_section(lv_obj_t *parent); /* 1 if the preview section was created */
void upnext_manual_changed(void);
#endif
