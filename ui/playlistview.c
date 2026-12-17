/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "indic.h"
#include "rowpool.h"
#include "screens.h"
#include "i18n.h"
#include "theme.h"
#include "theme_kit.h"
#include "musicdb.h"
#include "local_queue_ui.h"
#include "ui_dialog.h"
#include "playlist_cover.h"
#include "server_playlist_cover.h"
#include "custom_saver_picker.h"
#include "artcache.h"
#include "sdio.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

/* Playlist detail (SCR_PLVIEW): opened by tapping a playlist in the Library.
 * Header name + Play / Shuffle + a horizontal 3-dot menu (Edit name / Delete).
 * Deleting removes only the playlist + its membership rows; the SONG table and
 * the files are never touched. */

static long g_pid;
static char g_name[160];
static lv_obj_t *g_title_lbl, *g_song_list;
static lv_obj_t *g_play_btn, *g_shuffle_btn;   /* LV_STATE_DISABLED when the playlist is empty */
static lv_obj_t *g_menu, *g_dialog;
static lv_obj_t *g_picker_owner;
static csp_scan *g_picker;
static lv_timer_t *g_picker_timer;
static lv_obj_t *g_picker_content,*g_picker_status,*g_picker_rows;
static long g_picker_pid;
static unsigned long g_picker_mount;
static uint64_t g_picker_generation;
static int g_picker_page;
#define PL_PICK_DIR "/tmp/sdcard/PlaylistCoverImages"
static void picker_stop(void){
    if(g_picker_timer){lv_timer_del(g_picker_timer);g_picker_timer=NULL;}
    if(g_picker){csp_close(g_picker);g_picker=NULL;}
    g_picker_owner=g_picker_content=g_picker_status=g_picker_rows=NULL;
}   /* transient popups on lv_layer_top */

/* Deletes async: callers run inside LV_EVENT_CLICKED handlers on descendants of *p, so a
 * synchronous lv_obj_del here would free the very button whose click is still being
 * dispatched (UAF once the event returns). *p is cleared immediately so no path can
 * double-close while the async delete is pending. */
static void close_pop(lv_obj_t **p){ if(*p){ lv_obj_t *o=*p; *p=NULL; lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN); lv_obj_delete_async(o); } }
void plview_close_transients(void){picker_stop();close_pop(&g_menu);close_pop(&g_dialog);}
static void popup_deleted(lv_event_t *e){
    lv_obj_t *o=lv_event_get_target(e);
    if(o==g_menu)g_menu=NULL;
    if(o==g_picker_owner)picker_stop();
    if(o==g_dialog)g_dialog=NULL;
}

/* Enable/disable the transport buttons for an empty playlist: at 0 songs Play/Shuffle would only
 * toast, so show them disabled. LV_STATE_DISABLED (not clearing CLICKABLE) so the theme kit still
 * classifies and styles them like a populated playlist's, and LVGL sends no press/click to them.
 * The disabled look (one neutral colour for both labels, faded button) is set up in plview_create. */
static void pl_set_transport_enabled(int on){
    lv_obj_t *btns[2] = { g_play_btn, g_shuffle_btn };
    for(int i=0;i<2;i++){
        if(!btns[i]) continue;
        lv_obj_t *l = lv_obj_get_child(btns[i], 0);
        if(on){ lv_obj_remove_state(btns[i], LV_STATE_DISABLED); if(l) lv_obj_remove_state(l, LV_STATE_DISABLED); }
        else  { lv_obj_add_state(btns[i], LV_STATE_DISABLED);    if(l) lv_obj_add_state(l, LV_STATE_DISABLED); }
    }
}

/* ---- song list ---------------------------------------------------------- */
static void plv_reload(void);
static row_pool_t g_rows;
static mdb_playlist_display_t *g_songs;
static int g_fill_n, g_two_line, g_row_height=46;
int playlistview_row_pos(lv_obj_t *row, int *rows, int *two_line){
    if(rows) *rows=g_fill_n;
    if(two_line) *two_line=g_two_line;
    row_slot_t *s=row_pool_slot(row);
    return s && s->pool==&g_rows ? row_slot_index(s)+1 : 0;
}
static void plv_remove_track(long pid,long long occurrence){
    if(pid!=g_pid || screen_current()!=SCR_PLVIEW){ui_toast("Playlist changed - try again");return;}
    if(mdb_playlist_remove_occurrence(pid,occurrence)){
        ui_toast("Removed from playlist"); plv_reload(); library_refresh();
    } else ui_toast("Couldn't remove song - try again");
}
static void plv_remove_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_LONG_PRESSED) return;
    int i=row_slot_index(lv_event_get_user_data(e));
    if(i<0 || i>=g_fill_n || !g_songs) return;
    if(lqui_enabled())lqui_playlist_track_menu(g_pid,&g_songs[i],plv_remove_track);
    else plv_remove_track(g_pid,g_songs[i].occurrence);
}
static void plv_song_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_SHORT_CLICKED) return;
    int i=row_slot_index(lv_event_get_user_data(e));
    if(i<0) return;
    int pos=mdb_playlist_occurrence_pos(g_pid,g_songs[i].occurrence);
    if(pos<=0){ ui_toast("Couldn't find that song"); return; }
    if(ui_play_playlist(g_pid,pos)) screen_show(SCR_NOWPLAYING);
}
static void plv_bind(row_slot_t *s, int fresh){
    if(fresh){
        s->row=lv_button_create(g_song_list);
        lv_obj_clear_flag(s->row,LV_OBJ_FLAG_SCROLLABLE);
        ui_on(s->row,plv_song_cb,LV_EVENT_SHORT_CLICKED,s,"playlistview.plv_song",UI_CORE);
        ui_on(s->row,plv_remove_cb,LV_EVENT_LONG_PRESSED,s,"playlistview.plv_remove.long",UI_CORE);
        for(int j=0;j<3;j++) s->label[j]=indic_label_create(s->row);
    }
    row_slot_reset(s);
    lv_obj_t *r=s->row,*t=s->label[0],*a=s->label[1],*d=s->label[2];
    mdb_playlist_display_t *song=&g_songs[s->index];
    lv_obj_set_size(r,268,g_row_height); lv_obj_set_style_radius(r,8,0);
    lv_obj_set_style_bg_color(r,TC(LIST_PRESSED),LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r,LV_OPA_70,LV_STATE_PRESSED);
    lv_label_set_text(t,song->title); lv_label_set_long_mode(t,LV_LABEL_LONG_DOT);
    lv_obj_set_pos(t,12,5); lv_obj_set_size(t,244,19);
    lv_obj_set_style_text_font(t,TF(USER_16),0); lv_obj_set_style_text_color(t,TC(TEXT_PRIMARY),0);
    lv_label_set_text(a,song->artist); lv_label_set_long_mode(a,LV_LABEL_LONG_DOT);
    lv_obj_set_pos(a,12,25); lv_obj_set_size(a,244,16);
    lv_obj_set_style_text_font(a,TF(USER_14),0); lv_obj_set_style_text_color(a,TC(TEXT_SECONDARY),0);
    lv_label_set_text(d,"");
    if(!strcmp(theme_kit()->id,"terminal") && song->dur_ms>0){
        long long sec=((long long)song->dur_ms+500)/1000;
        char dur[16]; snprintf(dur,sizeof dur,"%lld:%02lld",sec/60,sec%60);
        lv_label_set_text(d,dur); lv_obj_set_pos(d,198,17); lv_obj_set_size(d,58,18);
        lv_obj_set_style_text_font(d,TF(UI_14),0); lv_obj_set_style_text_color(d,TC(TEXT_SECONDARY),0);
        kit_row_value(r,t,a,d,KIT_VALUE_DURATION);
    } else lv_obj_add_flag(d,LV_OBJ_FLAG_HIDDEN);
    indic_row_fit(r,t,a); theme_list_row(r);
}
static int plv_reload_read(void){
    if(!g_song_list) return 0;
    mdb_playlist_display_t *songs=NULL;
    int n=mdb_playlist_display(g_pid,&songs);
    if(n<0){ ui_toast("Library busy - reopen to refresh"); return 0; }
    row_pool_clear(&g_rows);
    free(g_songs); g_songs=songs;
    lv_obj_clean(g_song_list); lv_obj_scroll_to_y(g_song_list,0,LV_ANIM_OFF);
    theme_title_text(g_title_lbl,g_name);
    g_fill_n=n; g_two_line=0; g_row_height=46;
    pl_set_transport_enabled(n>0);
    if(!n){
        lv_obj_t *l=indic_label_create(g_song_list);
        lv_label_set_text(l,"Empty playlist\nAdd songs from Now Playing");
        lv_obj_set_style_text_color(l,TC(TEXT_MUTED),0); lv_obj_set_style_text_font(l,TF(UI_14),0);
        lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
        return 1;
    }
    unsigned scripts=0;
    for(int i=0;i<n;i++){
        if(songs[i].title[0] && songs[i].artist[0]) g_two_line=1;
        scripts |= indic_scripts(songs[i].title) | indic_scripts(songs[i].artist);
    }
    if(scripts) g_row_height=LV_MAX(g_row_height,5+indic_font_height_scripts(TF(USER_16),scripts)+
        1+indic_font_height_scripts(TF(USER_14),scripts)+5);
    if(!row_pool_start(&g_rows,g_song_list,n,g_row_height,6,0,11,0,0,g_two_line,plv_bind)) ui_toast("Out of memory");
    { static int hinted=0; if(!hinted) hinted=ui_toast_hint("Hold a song to remove it"); }
    return 1;
}
static void plv_reload(void){
    static long shown_pid;
    static char shown_name[sizeof g_name]="Playlist";
    if(!mdb_ui_read_begin()){
        g_pid=shown_pid; snprintf(g_name,sizeof g_name,"%s",shown_name);
        ui_toast("Library busy - reopen to refresh"); return;
    }
    if(!plv_reload_read()){
        g_pid=shown_pid; snprintf(g_name,sizeof g_name,"%s",shown_name);
        mdb_ui_read_end(); return;
    }
    shown_pid=g_pid; snprintf(shown_name,sizeof shown_name,"%s",g_name);
    mdb_ui_read_end();
}
/* Public: rebuild the list from the DB. Called by the screen manager on EVERY entry
 * to SCR_PLVIEW (incl. back-nav), so tap positions can't go stale after the playlist's
 * membership changes elsewhere (e.g. add-to-playlist from Now Playing). */
void plview_refresh(void){ plv_reload(); }

void plview_open(long pid, const char *name){
    g_pid = pid;
    snprintf(g_name, sizeof g_name, "%s", name ? name : "Playlist");
    screen_show(SCR_PLVIEW);   /* transition() calls plview_refresh() -> plv_reload() */
}

/* ---- play / shuffle ----------------------------------------------------- */
static void play_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED) return;
    int count=mdb_playlist_count(g_pid);
    if(count < 1){ ui_toast(count<0 ? "Library busy - try again" : "Playlist is empty"); return; }
    ui_set_workmode(0);
    if(ui_play_playlist(g_pid, 1)) screen_show(SCR_NOWPLAYING);
}
static void shuffle_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED) return;
    int c = mdb_playlist_count(g_pid);
    if(c < 1){ ui_toast(c<0 ? "Library busy - try again" : "Playlist is empty"); return; }
    srand(lv_tick_get());
    ui_set_workmode(1);                       /* shuffle play-mode */
    if(ui_play_playlist(g_pid, rand()%c + 1)) screen_show(SCR_NOWPLAYING);   /* + random start track */
}

/* ---- delete confirm ----------------------------------------------------- */
static void del_yes_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED) return;
    close_pop(&g_dialog);
    int ok = mdb_playlist_delete(g_pid);
    if(ok){
        ui_toast("Playlist deleted");
        screen_back();                        /* back to the Playlists list */
        library_refresh();                    /* rebuild it so the deleted playlist is gone */
    } else {
        ui_toast("Delete failed");            /* stay put on failure */
    }
}
static void del_no_cb(lv_event_t *e){ if(lv_event_get_code(e)==LV_EVENT_CLICKED) close_pop(&g_dialog); }

static void show_delete_confirm(void){
    close_pop(&g_menu);close_pop(&g_dialog);
    ui_dialog_cfg_t cfg={.width=264,.margin=6,.scrim=1,.actions=1,.fit_width=1};
    ui_dialog_t d=ui_dialog_create(lv_layer_top(),&cfg);g_dialog=d.scrim;
    lv_obj_add_event_cb(g_dialog,popup_deleted,LV_EVENT_DELETE,NULL);
    lv_obj_t *t=ui_dialog_label(&d,"Delete playlist?");
    lv_obj_set_style_text_font(t,TF(UI_18),0);lv_obj_set_style_text_color(t,TC(TEXT_PRIMARY),0);
    lv_obj_t *s=ui_dialog_label(&d,"The songs are kept.");
    lv_obj_set_style_text_font(s,TF(UI_14),0);lv_obj_set_style_text_color(s,TC(TEXT_MUTED),0);
    ui_dialog_menu_button(&d,"Cancel",THEME_CLR_TEXT_SECONDARY,del_no_cb,"playlistview.delete.cancel");
    ui_dialog_menu_button(&d,"Delete",THEME_CLR_STATUS_DANGER,del_yes_cb,"playlistview.delete.confirm");
    ui_dialog_finalize(&d);
}

/* ---- rename ------------------------------------------------------------- */
static void rename_done(const char *name){
    if(!name || !name[0]) return;
    if(strlen(name) >= sizeof g_name){ ui_toast("Name too long"); return; }
    if(mdb_playlist_rename(g_pid, name)){
        snprintf(g_name, sizeof g_name, "%s", name);
        theme_title_text(g_title_lbl, g_name);
        library_refresh();   /* rebuild the Playlists list so its row shows the new name (delete already does this) */
        ui_toast("Renamed");
    } else {
        ui_toast("Rename failed");
    }
}
static void rename_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED) return;
    close_pop(&g_menu);
    kbinput_open_limited("Playlist name", g_name, rename_done, sizeof g_name-1);
}

/* ---- 3-dot menu --------------------------------------------------------- */
static void menu_dismiss_cb(lv_event_t *e){ if(lv_event_get_code(e)==LV_EVENT_CLICKED) close_pop(&g_menu); }
static void del_menu_cb(lv_event_t *e){ if(lv_event_get_code(e)==LV_EVENT_CLICKED) show_delete_confirm(); }
static void export_cb(lv_event_t *e){   /* L37: write the playlist to /tmp/sdcard/<name>.m3u */
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED) return;
    close_pop(&g_menu);
    char fn[112];
    if(mdb_playlist_export(g_pid, g_name, fn, sizeof fn)){
        char msg[160]; snprintf(msg, sizeof msg, "Exported to %s", fn);
        ui_toast(msg);
    } else ui_toast("Couldn't export playlist");
}
static int picker_image_kind(const char *name){
    const char *ext=strrchr(name,'.');
    return ext&&(!strcasecmp(ext,".jpg")||!strcasecmp(ext,".jpeg")||!strcasecmp(ext,".png"));
}
static int picker_current(void){
    uint64_t gen;unsigned long mount=sd_io_mount_snapshot(&gen);
    return g_picker&&g_picker_owner==g_dialog&&g_picker_pid==g_pid&&
        screen_current()==SCR_PLVIEW&&mount&&mount==g_picker_mount&&gen==g_picker_generation;
}
static void picker_choose(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED||!picker_current())return;
    int i=(int)(intptr_t)lv_event_get_user_data(e);
    const csp_entry *entry=csp_entry_at(g_picker,i);
    if(!entry||!picker_image_kind(entry->name)||csp_revalidate(g_picker,i)!=CSP_REV_OK){
        ui_toast("Image changed or unavailable");return;
    }
    char name[CSP_NAME_MAX];snprintf(name,sizeof name,"%s",entry->name);
    if(!sd_io_begin()){ui_toast("SD card unavailable");return;}
    if(!sd_write_begin()){sd_io_end();ui_toast("SD card is busy");return;}
    int card=-1,folder=-1,fd=-1,result=0;unsigned char *image=NULL;struct stat root,dir,st;
    card=open("/tmp/sdcard",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(card<0||fstat(card,&root)<0)goto done;
    folder=openat(card,"PlaylistCoverImages",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(folder<0||fstat(folder,&dir)<0||dir.st_dev!=root.st_dev)goto done;
    fd=openat(folder,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0||fstat(fd,&st)<0||!S_ISREG(st.st_mode)||st.st_dev!=root.st_dev||
       st.st_nlink!=1||st.st_size<=0||st.st_size>FC_MAX||st.st_size!=entry->size)goto done;
    size_t n=(size_t)st.st_size,at=0;image=malloc(n);if(!image)goto done;
    while(at<n){ssize_t k=read(fd,image+at,n-at);if(k<0&&errno==EINTR)continue;if(k<=0)goto done;at+=(size_t)k;}
    if(!picker_current()||!sd_io_allowed()||(!fc_cover_valid(image,n,0)&&!fc_cover_valid(image,n,1)))goto done;
    long long uid=mdb_playlist_cover_uid(g_picker_pid,1);
    if(uid>0&&picker_current()&&sd_io_allowed())result=spl_cover_pick_install(card,root.st_dev,uid,image,n);
done:
    free(image);if(fd>=0)close(fd);if(folder>=0)close(folder);if(card>=0)close(card);
    sd_write_end();sd_io_end();
    if(result){
        picker_stop();close_pop(&g_dialog);sd_io_invalidate();library_refresh();
        ui_toast(result>0?"Playlist cover saved":"Cover saved; sync or rename uncertain");
    }else ui_toast("Image invalid, too large or SD unavailable");
}
static void picker_render(void);
static void picker_page(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED||!picker_current())return;
    g_picker_page+=(int)(intptr_t)lv_event_get_user_data(e);
    if(g_picker_page<0)g_picker_page=0;
    picker_render();
}
static void picker_cancel(lv_event_t *e){
    if(lv_event_get_code(e)==LV_EVENT_CLICKED){picker_stop();close_pop(&g_dialog);}
}
static void picker_render(void){
    if(!g_picker_content||!g_picker)return;
    /* Replace page rows asynchronously: the current callback may belong to
     * one of them. Hide the old container before deleting it. */
    lv_obj_t *old=g_picker_rows;
    if(old){lv_obj_add_flag(old,LV_OBJ_FLAG_HIDDEN);lv_obj_delete_async(old);}
    lv_obj_t *rows=g_picker_rows=lv_obj_create(g_picker_content);lv_obj_remove_style_all(rows);
    lv_obj_set_width(rows,LV_PCT(100));lv_obj_set_height(rows,LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(rows,LV_FLEX_FLOW_COLUMN);lv_obj_set_style_pad_row(rows,4,0);
    int total=0;
    for(int i=0;i<csp_count(g_picker);i++){
        const csp_entry *entry=csp_entry_at(g_picker,i);
        if(!entry||!picker_image_kind(entry->name))continue;
        if(total>=g_picker_page*8&&total<(g_picker_page+1)*8)
            ui_menu_list_row(rows,entry->name,NULL,NULL,THEME_CLR_TEXT_PRIMARY,picker_choose,(void*)(intptr_t)i,"playlistview.cover.pick.image");
        total++;
    }
    if(g_picker_page>0)ui_menu_list_row(rows,"Previous page",NULL,NULL,THEME_CLR_TEXT_PRIMARY,picker_page,(void*)(intptr_t)-1,"playlistview.cover.pick.prev");
    if(total>(g_picker_page+1)*8)ui_menu_list_row(rows,"Next page",NULL,NULL,THEME_CLR_TEXT_PRIMARY,picker_page,(void*)(intptr_t)1,"playlistview.cover.pick.next");
    char msg[96];
    if(total)snprintf(msg,sizeof msg,"%d images · page %d",total,g_picker_page+1);
    else snprintf(msg,sizeof msg,"Put JPG/PNG in PlaylistCoverImages");
    lv_label_set_text(g_picker_status,msg);
}
static void picker_tick(lv_timer_t *t){
    (void)t;
    if(!picker_current()){picker_stop();close_pop(&g_dialog);return;}
    csp_state state=csp_step(g_picker,24);
    if(state==CSP_SCANNING)return;
    lv_timer_del(g_picker_timer);g_picker_timer=NULL;
    if(state==CSP_READY||state==CSP_EMPTY)picker_render();
    else lv_label_set_text(g_picker_status,"Cannot read image folder");
}
static void cover_file_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    close_pop(&g_menu);picker_stop();close_pop(&g_dialog);
    g_picker_mount=sd_io_mount_snapshot(&g_picker_generation);
    if(!g_picker_mount){ui_toast("SD card unavailable");return;}
    g_picker=csp_open(PL_PICK_DIR);
    if(!g_picker){ui_toast("Image picker unavailable");return;}
    g_picker_pid=g_pid;g_picker_page=0;
    ui_dialog_t d=ui_dialog_menu_create(lv_layer_top());g_dialog=g_picker_owner=d.scrim;
    lv_obj_add_event_cb(g_dialog,popup_deleted,LV_EVENT_DELETE,NULL);
    lv_obj_t *title=ui_dialog_label(&d,"Choose playlist cover");
    lv_obj_set_style_text_font(title,TF(UI_18),0);
    g_picker_status=ui_dialog_label(&d,"Reading PlaylistCoverImages...");
    g_picker_content=lv_obj_create(d.content);lv_obj_remove_style_all(g_picker_content);
    lv_obj_set_width(g_picker_content,LV_PCT(100));lv_obj_set_height(g_picker_content,LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(g_picker_content,LV_FLEX_FLOW_COLUMN);
    ui_dialog_menu_button(&d,"Cancel",THEME_CLR_TEXT_SECONDARY,picker_cancel,"playlistview.cover.pick.cancel");
    ui_dialog_finalize(&d);
    g_picker_timer=lv_timer_create(picker_tick,30,NULL);
    if(!g_picker_timer){picker_stop();close_pop(&g_dialog);}
}
static struct {
    long pid;
    long long uid;
    unsigned long mount;
    uint64_t generation;
    struct stat directory;
    playlist_cover_entry cover;
} g_cover_remove;

static int open_cover_directory(struct stat *stamp){
    int root=open("/tmp/sdcard",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(root<0)return -1;
    int dir=openat(root,"PlaylistCovers",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir>=0){
        struct stat card;
        if(fstat(root,&card)||fstat(dir,stamp)||card.st_dev!=stamp->st_dev){
            close(dir);dir=-1;errno=EIO;
        }
    }
    int saved_errno=errno;
    close(root);
    errno=saved_errno;
    return dir;
}

static void remove_cover_yes(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED||!g_dialog)return;
    close_pop(&g_dialog);
    if(!sd_io_begin()){ui_toast("SD card unavailable");return;}
    struct stat stamp;
    uint64_t generation;
    int dir=open_cover_directory(&stamp),removed=0;
    if(dir>=0&&g_pid==g_cover_remove.pid&&mdb_playlist_cover_uid(g_pid,0)==g_cover_remove.uid&&
       stamp.st_dev==g_cover_remove.directory.st_dev&&stamp.st_ino==g_cover_remove.directory.st_ino&&
       sd_io_mount_snapshot(&generation)==g_cover_remove.mount&&generation==g_cover_remove.generation&&
       sd_io_allowed()){
        removed=playlist_cover_remove_at(dir,stamp.st_dev,g_cover_remove.uid,&g_cover_remove.cover);
    }
    if(dir>=0)close(dir);
    sd_io_end();
    if(removed){sd_io_invalidate();library_refresh();}
    ui_toast(removed>0?"Cover removed":removed<0?"Cover removed - sync failed":"Cover changed or unavailable");
}

static void remove_cover_menu(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    close_pop(&g_menu);
    if(!sd_io_begin()){ui_toast("SD card unavailable");return;}
    uint64_t generation;
    unsigned long mount=sd_io_mount_snapshot(&generation);
    long long uid=mdb_playlist_cover_uid(g_pid,0);
    int found=0;
    if(mount&&uid>0){
        int dir=open_cover_directory(&g_cover_remove.directory);
        if(dir>=0){
            found=playlist_cover_find_at(dir,g_cover_remove.directory.st_dev,uid,&g_cover_remove.cover);
            close(dir);
        }else if(errno!=ENOENT)found=-1;
    }
    sd_io_end();
    if(found!=1){ui_toast(found<0||!mount?"Cover unavailable":"No custom cover");return;}
    g_cover_remove.pid=g_pid;g_cover_remove.uid=uid;
    g_cover_remove.mount=mount;g_cover_remove.generation=generation;
    close_pop(&g_dialog);
    ui_dialog_t d=ui_dialog_menu_create(lv_layer_top());g_dialog=d.scrim;
    lv_obj_add_event_cb(g_dialog,popup_deleted,LV_EVENT_DELETE,NULL);
    char title[64];
    snprintf(title,sizeof title,"Remove %s?",g_cover_remove.cover.name);
    lv_obj_t *label=ui_dialog_label(&d,title);
    lv_obj_set_style_text_font(label,TF(UI_18),0);
    ui_menu_list_row(d.content,"Remove Cover",NULL,NULL,THEME_CLR_STATUS_DANGER,remove_cover_yes,NULL,"playlistview.cover.remove.confirm");
    ui_dialog_menu_button(&d,"Cancel",THEME_CLR_TEXT_SECONDARY,del_no_cb,"playlistview.cover.remove.cancel");
    ui_dialog_finalize(&d);
}

static void queue_all_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    close_pop(&g_menu);
    if(g_fill_n<=0 || !g_songs){ui_toast("Nothing to add");return;}
    lqui_playlist_menu(g_pid,g_songs,g_fill_n,g_name);
}
static void open_menu_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    close_pop(&g_menu);
    ui_dialog_t d=ui_dialog_menu_create(lv_layer_top());g_menu=d.scrim;
    lv_obj_add_event_cb(g_menu,popup_deleted,LV_EVENT_DELETE,NULL);
    ui_on(g_menu,menu_dismiss_cb,LV_EVENT_CLICKED,NULL,"playlistview.menu_dismiss",UI_CORE);
    lv_obj_t *t=ui_dialog_label(&d,g_name[0]?g_name:"Playlist");
    lv_obj_set_style_text_font(t,TF(USER_18),0);lv_obj_set_style_text_color(t,TC(TEXT_PRIMARY),0);
    lv_label_set_long_mode(t,LV_LABEL_LONG_DOT);
    if(lqui_enabled())ui_menu_list_row(d.content,"Add to Queue",NULL,NULL,THEME_CLR_TEXT_PRIMARY,queue_all_cb,NULL,"playlistview.queue");
    ui_menu_list_row(d.content,"Edit Name",NULL,NULL,THEME_CLR_TEXT_PRIMARY,rename_cb,NULL,"playlistview.rename");
    ui_menu_list_row(d.content,"Export to SD",NULL,NULL,THEME_CLR_TEXT_PRIMARY,export_cb,NULL,"playlistview.export");
    ui_menu_list_row(d.content,"Choose Cover",NULL,NULL,THEME_CLR_TEXT_PRIMARY,cover_file_cb,NULL,"playlistview.cover");
    ui_menu_list_row(d.content,"Remove Cover",NULL,NULL,THEME_CLR_TEXT_PRIMARY,remove_cover_menu,NULL,"playlistview.cover.remove");
    ui_menu_list_row(d.content,"Delete Playlist",NULL,NULL,THEME_CLR_STATUS_DANGER,del_menu_cb,NULL,"playlistview.delete");
    ui_dialog_menu_button(&d,"Cancel",THEME_CLR_TEXT_SECONDARY,menu_dismiss_cb,"playlistview.cancel");
    ui_dialog_finalize(&d);
}

static void back_cb(lv_event_t *e){ if(lv_event_get_code(e)==LV_EVENT_CLICKED) screen_back(); }

/* ---- screen ------------------------------------------------------------- */
static lv_obj_t *icon_btn(lv_obj_t *root, int x, int y, int w, const char *sym,
                          lv_color_t fg, lv_event_cb_t cb){
    lv_obj_t *b = lv_button_create(root);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, 40);
    lv_obj_set_ext_click_area(b, 6);   /* easier hit, esp. the 36px menu button */
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_bg_color(b, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
    ui_on(b, cb, LV_EVENT_CLICKED, NULL, "playlistview.cb", UI_CORE);
    lv_obj_t *l = indic_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_set_width(l, w - 8);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(l, fg, 0);
    lv_obj_center(l);
    return b;
}
void plview_create(lv_obj_t *root){
    lv_obj_set_style_bg_color(root, TC(CANVAS), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);

    g_title_lbl = ui_header_cb(root, "Playlist", back_cb);   /* shared header; dynamic title = playlist name */
    lv_obj_set_style_text_align(g_title_lbl, LV_TEXT_ALIGN_CENTER, 0);
    if(!ui_edge_nav()) lv_obj_align(g_title_lbl, LV_ALIGN_TOP_MID, 0, 30);   /* edge-nav themes place their own */

    /* Play / Shuffle / 3-dots row */
    /* 84 + 6 + 108 + 6 + 36 = 240, centred (60..300): Shuffle is the longer word, and holds it in a monospace face */
    /* Play is the go colour: Default's green, a unique theme's own accent */
    g_play_btn    = icon_btn(root, 60,  68, 84,  tr_sym(LV_SYMBOL_PLAY, "Play"),   theme_def() ? TC(ACCENT_PRIMARY) : TC(STATUS_SUCCESS), play_cb);
    g_shuffle_btn = icon_btn(root, 150, 68, 108, tr_sym(LV_SYMBOL_SHUFFLE, "Shuffle"), TC(TEXT_PRIMARY), shuffle_cb);
    /* disabled (empty playlist): one neutral colour for both - 40% of a dark accent read as dead while
     * 40% of white still read as live, so the pair looked mismatched */
    lv_obj_t *tb[2] = { g_play_btn, g_shuffle_btn };
    for(int i=0;i<2;i++){
        lv_obj_set_style_opa(tb[i], LV_OPA_60, LV_STATE_DISABLED);
        lv_obj_set_style_text_color(lv_obj_get_child(tb[i], 0), TC(TEXT_DISABLED), LV_STATE_DISABLED);
    }
    /* "more/options" (edit/rename/delete). Drawn "three dots" - Apple-Music-style More - because the
     * bullet glyph isn't in this tree's montserrat; LV_SYMBOL_LIST misread as a track list. */
    lv_obj_t *menu_btn = icon_btn(root, 264, 68, 36, "", TC(TEXT_SECONDARY), open_menu_cb);
    for(int i=0;i<3;i++){
        lv_obj_t *d = lv_obj_create(menu_btn);
        lv_obj_remove_style_all(d);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);   /* decorative: let taps fall through to the button */
        lv_obj_set_size(d, 4, 4);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(d, TC(TEXT_SECONDARY), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_align(d, LV_ALIGN_CENTER, (i-1)*7, 0);   /* -7 / 0 / +7 px */
    }

    g_song_list = lv_obj_create(root);
    lv_obj_remove_style_all(g_song_list);
    lv_obj_set_pos(g_song_list, 41, 118);   /* its 268 px rows (5 px in) land centred on the screen */
    lv_obj_set_size(g_song_list, 290, 226);
    lv_obj_set_style_pad_bottom(g_song_list, 44, 0);   /* last row scrolls clear of the round bottom bezel */
    lv_obj_set_style_bg_opa(g_song_list, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(g_song_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_song_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(g_song_list, 6, 0);
    lv_obj_set_scroll_dir(g_song_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_song_list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(g_song_list, LV_OBJ_FLAG_SCROLL_MOMENTUM);
}

lv_obj_t *playlistview_scroller(void){ return g_song_list; }
