/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Independent local listening history. No network, stock database writes
 * or additional timer/worker. Writes only on boundaries/checkpoints. */
#include "screens.h"
#include "theme.h"
#include "feature_contrast.h"
#include "theme_kit.h"
#include "ui_dialog.h"
#include "musicdb.h"
#include "indic.h"
#include "listening_stats_logic.h"
#include "sqlite3.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef LS_DB
#define LS_DB "/usr/data/diskos_listening.db"
#endif
#define LS_PENDING 8
typedef struct {
    char path[TRACK_PATH_MAX],title[IPC_TITLE_CAPACITY],artist[160],album[160];
    uint64_t ms;
    sqlite3_int64 at;
    uint64_t session;
    int play;
} ls_event;
static struct {
    ls_event meta;
    ls_clock clock;
    uint64_t token,total,saved;
    unsigned generation;
    time_t day_end;
    long duration;
    int active,counted;
} rec;
static ls_event pending[LS_PENDING];
static unsigned pending_n,last_try;
static uint64_t record_serial;
static struct {uint64_t session;sqlite3_int64 row,at,day;} last_row;
static int failed;
static lv_obj_t *list;
static int period=1; /* 7 days / 30 days / 365 days / all */
static const int days[]={7,30,365,0};
static const char *periods[]={"7 days","30 days","365 days","All time"};

static sqlite3 *open_db(int write){
    sqlite3 *d=NULL;
    int flags=write?SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE:SQLITE_OPEN_READONLY;
    if(sqlite3_open_v2(LS_DB,&d,flags,NULL)!=SQLITE_OK){if(d)sqlite3_close(d);return NULL;}
    sqlite3_busy_timeout(d,0);
    if(write && sqlite3_exec(d,"CREATE TABLE IF NOT EXISTS LISTEN_LOG("
        "ID INTEGER PRIMARY KEY, AT INTEGER NOT NULL, PATH TEXT NOT NULL,"
        "TITLE TEXT, ARTIST TEXT, ALBUM TEXT, MS INTEGER NOT NULL, PLAYS INTEGER NOT NULL);"
        "CREATE INDEX IF NOT EXISTS LISTEN_AT ON LISTEN_LOG(AT);",NULL,NULL,NULL)!=SQLITE_OK){
        sqlite3_close(d);return NULL;
    }
    return d;
}
static void persist(unsigned now){
    if(!pending_n || (failed && now-last_try<5000u))return;
    last_try=now;failed=1;
    sqlite3 *d=open_db(1);if(!d)return;
    sqlite3_stmt *s=NULL,*merge=NULL;
    int ok=sqlite3_exec(d,"BEGIN",NULL,NULL,NULL)==SQLITE_OK &&
        sqlite3_prepare_v2(d,"INSERT INTO LISTEN_LOG(AT,PATH,TITLE,ARTIST,ALBUM,MS,PLAYS) VALUES(?,?,?,?,?,?,?)",-1,&s,NULL)==SQLITE_OK &&
        sqlite3_prepare_v2(d,"UPDATE LISTEN_LOG SET MS=MS+?1,PLAYS=PLAYS+?2 WHERE ID=?3 AND AT=?4 AND PATH=?5 AND TITLE=?6 AND ARTIST=?7 AND ALBUM=?8",-1,&merge,NULL)==SQLITE_OK;
    typeof(last_row) row=last_row;
    for(unsigned i=0;ok && i<pending_n;i++){
        const ls_event *e=&pending[i];
        sqlite3_int64 day=ls_period_start((time_t)e->at,1);
        if(row.session==e->session&&row.day==day&&row.row>0){
            ok=sqlite3_bind_int64(merge,1,(sqlite3_int64)e->ms)==SQLITE_OK &&
                sqlite3_bind_int(merge,2,e->play)==SQLITE_OK &&
                sqlite3_bind_int64(merge,3,row.row)==SQLITE_OK &&
                sqlite3_bind_int64(merge,4,row.at)==SQLITE_OK &&
                sqlite3_bind_text(merge,5,e->path,-1,SQLITE_STATIC)==SQLITE_OK &&
                sqlite3_bind_text(merge,6,e->title,-1,SQLITE_STATIC)==SQLITE_OK &&
                sqlite3_bind_text(merge,7,e->artist,-1,SQLITE_STATIC)==SQLITE_OK &&
                sqlite3_bind_text(merge,8,e->album,-1,SQLITE_STATIC)==SQLITE_OK && sqlite3_step(merge)==SQLITE_DONE;
            int merged=ok&&sqlite3_changes(d)==1;
            if(sqlite3_reset(merge)!=SQLITE_OK)ok=0;
            if(!ok||merged)continue;
        }
        ok=sqlite3_bind_int64(s,1,e->at)==SQLITE_OK &&
            sqlite3_bind_text(s,2,e->path,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
            sqlite3_bind_text(s,3,e->title,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
            sqlite3_bind_text(s,4,e->artist,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
            sqlite3_bind_text(s,5,e->album,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
            sqlite3_bind_int64(s,6,(sqlite3_int64)e->ms)==SQLITE_OK &&
            sqlite3_bind_int(s,7,e->play)==SQLITE_OK && sqlite3_step(s)==SQLITE_DONE;
        if(ok){row=(typeof(row)){.session=e->session,.row=sqlite3_last_insert_rowid(d),.at=e->at,.day=day};ok=sqlite3_reset(s)==SQLITE_OK;}
    }
    sqlite3_finalize(s);sqlite3_finalize(merge);
    if(ok && sqlite3_exec(d,"COMMIT",NULL,NULL,NULL)==SQLITE_OK){last_row=row;pending_n=0;failed=0;}
    else sqlite3_exec(d,"ROLLBACK",NULL,NULL,NULL);
    sqlite3_close(d);
}
static int checkpoint_at(unsigned now,time_t at){
    uint64_t ms=rec.total-rec.saved;
    int count=!rec.counted && ls_counts(rec.total,rec.duration);
    if(!ms && !count)return 1;
    if(at<1600000000){rec.saved=rec.total;rec.counted|=count;return 1;} /* no invented dates */
    if(pending_n==LS_PENDING){persist(now);if(pending_n==LS_PENDING)return 0;}
    ls_event *e=&pending[pending_n++];*e=rec.meta;e->ms=ms;e->at=at;e->play=count;
    rec.saved=rec.total;rec.counted|=count;persist(now);return 1;
}
static int checkpoint(unsigned now){
    time_t at=time(NULL);
    return checkpoint_at(now,rec.day_end&&at>=rec.day_end?rec.day_end-1:at);
}
static void start(const track_state_t *s){
    memset(&rec,0,sizeof rec);rec.active=1;rec.generation=s->player_generation;rec.token=s->playback_token;
    rec.meta.session=++record_serial;
    snprintf(rec.meta.path,sizeof rec.meta.path,"%s",s->path);
    snprintf(rec.meta.title,sizeof rec.meta.title,"%s",s->title);
    snprintf(rec.meta.artist,sizeof rec.meta.artist,"%s",s->artist);
    snprintf(rec.meta.album,sizeof rec.meta.album,"%s",s->album);
}
/* Track metadata usually stays identical for thousands of main-loop passes.
 * Avoid formatting/copying it repeatedly while music is playing. */
static void update_meta(char *dst,size_t cap,const char *src){
    if(src[0] && strncmp(dst,src,cap-1))snprintf(dst,cap,"%s",src);
}
void listening_stats_tick(const track_state_t *s,int playing,unsigned now,unsigned epoch){
    if(pending_n)persist(now);
    if(s && (!s->player_confirmed || s->provisional)){
        /* An empty song report can be the end of the last track. Save
         * accrued time even if no next confirmed track ever arrives.
         * Keep the session/token so a transient gap cannot double-count. */
        rec.clock.valid=0;
        if(rec.active)checkpoint(now);
        return;
    }
    int music=s && s->have_track && s->path[0] && !mdb_is_book_path(s->path);
    if(rec.active && (!music || rec.generation!=s->player_generation ||
        rec.token!=s->playback_token || strcmp(rec.meta.path,s->path))){
        rec.clock.valid=0;
        if(!checkpoint(now))return;
        rec.active=0;
    }
    if(!music)return;
    if(!rec.active)start(s);
    if(s->duration_ms>0)rec.duration=s->duration_ms;
    update_meta(rec.meta.title,sizeof rec.meta.title,s->title);
    update_meta(rec.meta.artist,sizeof rec.meta.artist,s->artist);
    update_meta(rec.meta.album,sizeof rec.meta.album,s->album);
    if(!s->pos_seq || s->pos_seq==s->path_seq || (unsigned)(s->pos_seq-s->path_seq)>=0x80000000u){
        rec.clock.valid=0;
        if(rec.active)checkpoint(now);
        return;
    }
    int was=rec.clock.valid && rec.clock.playing;
    unsigned accrued=ls_advance(&rec.clock,now,s->pos_seq,epoch,s->position_ms,playing);
    struct timespec wall;
    if(accrued&&clock_gettime(CLOCK_REALTIME,&wall)==0&&wall.tv_sec>=1600000000){
        if(!rec.day_end)rec.day_end=ls_next_day(wall.tv_sec-(time_t)((accrued+999)/1000));
        if(rec.day_end&&wall.tv_sec>=rec.day_end){
            unsigned before=ls_before_day(accrued,wall,rec.day_end);
            rec.total+=before;
            if(!checkpoint_at(now,rec.day_end-1)){rec.total+=accrued-before;return;}
            accrued-=before;rec.day_end=ls_next_day(wall.tv_sec);
        }
    }
    rec.total+=accrued;
    if(rec.total-rec.saved>=60000u || (was && !playing))checkpoint(now);
}

static lv_obj_t *line(const char *s,int size,int accent){
    lv_obj_t *l=indic_label_create(list);lv_label_set_text(l,s);lv_obj_set_width(l,248);
    lv_label_set_long_mode(l,LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l,size==20?TF(UI_20):TF(UI_14),0);
    lv_color_t ink=TC(TEXT_PRIMARY);
    if(accent){
        uint32_t rgb=lv_color_to_u32(TC(ACCENT_PRIMARY))&0xffffffu;
        uint32_t canvas=lv_color_to_u32(TC(CANVAS))&0xffffffu;
        ink=theme_color_from_rgb(fc_text_on_canvas(rgb,canvas));
    }
    lv_obj_set_style_text_color(l,ink,0);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);kit_keep(l);return l;
}
static void fmt(char *b,size_t n,sqlite3_int64 ms){
    long long m=(long long)(ms/60000);
    if(m>=60)snprintf(b,n,"%lldh %02lldm",m/60,m%60);
    else if(m)snprintf(b,n,"%lld min",m);
    else snprintf(b,n,"%lld sec",(long long)(ms/1000));
}
static void top(sqlite3 *d,sqlite3_int64 from,const char *heading,const char *sql){
    lv_obj_t *section=line(heading,14,0);kit_section(section);
    sqlite3_stmt *s=NULL;
    if(sqlite3_prepare_v2(d,sql,-1,&s,NULL)!=SQLITE_OK){line("Unavailable",14,0);return;}
    sqlite3_bind_int64(s,1,from);
    int n=0,rc;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        const char *name=(const char*)sqlite3_column_text(s,0);
        const char *sub=(const char*)sqlite3_column_text(s,1);
        char b[40];fmt(b,sizeof b,sqlite3_column_int64(s,2));
        ui_menu_list_row(list,name&&*name?name:"Unknown",sub,b,THEME_CLR_TEXT_PRIMARY,NULL,NULL,"listening.stats.row");
        n++;
    }
    if(rc!=SQLITE_DONE)line("Unavailable",14,0);else if(!n)line("No data yet",14,0);
    sqlite3_finalize(s);
}
static void rebuild(void);
static void period_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED)return;
    period=(period+1)%4;rebuild();
}
static void rebuild(void){
    lv_obj_clean(list);lv_obj_scroll_to_y(list,0,LV_ANIM_OFF);
    ui_menu_list_row(list,periods[period],NULL,">",THEME_CLR_TEXT_PRIMARY,period_cb,NULL,"listening.stats.period");
    sqlite3_int64 from=ls_period_start(time(NULL),days[period]);
    sqlite3 *d=open_db(0);
    if(!d){line(access(LS_DB,F_OK)==0?"History unavailable":"No listening data yet",14,0);return;}
    sqlite3_stmt *s=NULL;
    int ok=sqlite3_prepare_v2(d,"SELECT COALESCE(SUM(MS),0),COALESCE(SUM(PLAYS),0),COUNT(DISTINCT CASE WHEN MS>0 THEN PATH END),COUNT(DISTINCT CASE WHEN MS>0 THEN date(AT,'unixepoch','localtime') END) FROM LISTEN_LOG WHERE AT>=?",-1,&s,NULL)==SQLITE_OK;
    if(ok){sqlite3_bind_int64(s,1,from);ok=sqlite3_step(s)==SQLITE_ROW;}
    if(ok){
        char b[72],t[40];fmt(t,sizeof t,sqlite3_column_int64(s,0));snprintf(b,sizeof b,"%s listened",t);line(b,20,1);
        snprintf(b,sizeof b,"%lld qualified plays",(long long)sqlite3_column_int64(s,1));line(b,14,0);
        snprintf(b,sizeof b,"%lld different files",(long long)sqlite3_column_int64(s,2));line(b,14,0);
        sqlite3_int64 active_days=sqlite3_column_int64(s,3);
        if(active_days>0){
            fmt(t,sizeof t,sqlite3_column_int64(s,0)/active_days);
            snprintf(b,sizeof b,"%s / active day",t);line(b,14,0);
        }
    }else line("History unavailable",14,0);
    sqlite3_finalize(s);
    if(ok){
        top(d,from,"Top artists","SELECT ARTIST,'',SUM(MS) FROM LISTEN_LOG WHERE AT>=? AND ARTIST<>'' GROUP BY ARTIST ORDER BY SUM(MS) DESC,ARTIST LIMIT 5");
        top(d,from,"Top albums","SELECT ALBUM,ARTIST,SUM(MS) FROM LISTEN_LOG WHERE AT>=? AND ALBUM<>'' GROUP BY ALBUM,ARTIST ORDER BY SUM(MS) DESC,ALBUM LIMIT 5");
        top(d,from,"Top songs","SELECT TITLE,ARTIST,SUM(MS) FROM LISTEN_LOG WHERE AT>=? GROUP BY PATH,TITLE,ARTIST ORDER BY SUM(MS) DESC,TITLE LIMIT 5");
    }
    sqlite3_close(d);
    line("Local music only. Recorded from this version.",14,0);
    kit_pass(lv_obj_get_parent(list));
}
void listening_stats_create(lv_obj_t *root){
    lv_obj_set_style_bg_color(root,TC(CANVAS),0);lv_obj_set_style_bg_opa(root,LV_OPA_COVER,0);
    ui_header(root,"Listening Stats");
    list=lv_obj_create(root);lv_obj_remove_style_all(list);
    lv_obj_set_pos(list,46,74);lv_obj_set_size(list,268,258);
    lv_obj_set_style_pad_bottom(list,44,0);lv_obj_set_style_pad_row(list,6,0);
    lv_obj_set_flex_flow(list,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(list,LV_DIR_VER);lv_obj_set_scrollbar_mode(list,LV_SCROLLBAR_MODE_OFF);
}
lv_obj_t *listening_stats_scroller(void){return list;}
void listening_stats_open(void){
    if(rec.active)checkpoint(lv_tick_get());
    rebuild();screen_show(SCR_LISTENING_STATS);
}
