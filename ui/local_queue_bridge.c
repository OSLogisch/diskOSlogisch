/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_queue_bridge.h"
#include "sqlite3.h"
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <stdio.h>

void lqb_stock_free(lqb_stock *s){
    if(!s)return;
    if(s->base)for(size_t i=0;i<s->n;i++)free(s->base[i].path);
    free(s->base);free(s->order);free(s->sources);memset(s,0,sizeof *s);
}
static size_t find_id(const lqb_stock *s,int id){
    size_t lo=0,hi=s->n;
    while(lo<hi){size_t m=lo+(hi-lo)/2;if(s->base[m].id<id)lo=m+1;else hi=m;}
    return lo<s->n && s->base[lo].id==id?lo:s->n;
}
int lqb_capture_wait(const char *db,int shuffle,int current_id,const char *path,lqb_stock *out,int wait_ms){
    if(!out)return LQ_INVALID;
    memset(out,0,sizeof *out);
    if(!db || !path || !*path || current_id<=0 || (shuffle!=0 && shuffle!=1) ||
       wait_ms<0 || wait_ms>LQB_LIVE_WAIT_MS)return LQ_INVALID;
    sqlite3 *d=0;sqlite3_stmt *st=0;lqb_stock s={0};unsigned char *seen=0;
    int result=LQ_ERROR,step;
    if(sqlite3_open_v2(db,&d,SQLITE_OPEN_READONLY,0)!=SQLITE_OK)goto done;
    sqlite3_busy_timeout(d,wait_ms);
    if(sqlite3_exec(d,"BEGIN",0,0,0)!=SQLITE_OK)goto done;
    if(sqlite3_prepare_v2(d,"SELECT count(*) FROM LIST_SONG_0",-1,&st,0)!=SQLITE_OK || sqlite3_step(st)!=SQLITE_ROW)goto done;
    sqlite3_int64 n=sqlite3_column_int64(st,0);
    sqlite3_finalize(st);st=0;
    if(n<1){result=LQ_STALE;goto done;}
    if(n>LQB_STOCK_LIMIT){result=LQ_FULL;goto done;}
    s.n=(size_t)n;s.base=calloc(s.n,sizeof *s.base);s.order=calloc(s.n,sizeof *s.order);
    if(!s.base || !s.order)goto done;
    if(sqlite3_prepare_v2(d,"SELECT ID,PATH,IFNULL(TRACK,0),IFNULL(IS_CUE,0),IFNULL(IS_ISO,0),POS_ID,SONG_TYPE FROM LIST_SONG_0 ORDER BY ID",-1,&st,0)==SQLITE_OK){
        s.sources=calloc(s.n,sizeof *s.sources);if(!s.sources)goto done;
    }else{
        sqlite3_finalize(st);st=0;
        if(sqlite3_prepare_v2(d,"SELECT ID,PATH,IFNULL(TRACK,0),IFNULL(IS_CUE,0),IFNULL(IS_ISO,0) FROM LIST_SONG_0 ORDER BY ID",-1,&st,0)!=SQLITE_OK)goto done;
    }
    size_t i=0;
    while((step=sqlite3_step(st))==SQLITE_ROW){
        if(i>=s.n)goto done;
        sqlite3_int64 id=sqlite3_column_int64(st,0),track=sqlite3_column_int64(st,2);
        const unsigned char *p=sqlite3_column_text(st,1);int len=sqlite3_column_bytes(st,1);
        int flags=(sqlite3_column_int(st,3)?1:0)|(sqlite3_column_int(st,4)?2:0);
        if(id<=0 || id>INT_MAX || (i && id<=s.base[i-1].id) || track<0 || track>INT_MAX ||
           (flags && !track) || !p || len<=0 || len>=LQ_PATH || memchr(p,0,(size_t)len))goto done;
        lqb_row *r=&s.base[i];r->path=malloc((size_t)len+1);if(!r->path)goto done;
        memcpy(r->path,p,(size_t)len);r->path[len]=0;r->id=(int)id;r->track=(int)track;r->flags=flags;
        if(s.sources){
            s.sources[i].id=sqlite3_column_type(st,5)==SQLITE_INTEGER?sqlite3_column_int64(st,5):-1;
            s.sources[i].type=sqlite3_column_type(st,6)==SQLITE_INTEGER?sqlite3_column_int64(st,6):-1;
        }
        s.order[i]=i;i++;
    }
    if(step!=SQLITE_DONE || i!=s.n)goto done;
    sqlite3_finalize(st);st=0;
    size_t anchor=find_id(&s,current_id);
    if(anchor==s.n || strcmp(s.base[anchor].path,path)){result=LQ_STALE;goto done;}
    if(shuffle){
        seen=calloc(s.n,1);if(!seen)goto done;
        if(sqlite3_prepare_v2(d,"SELECT POS_ID FROM LIST_SONG_3 ORDER BY ID",-1,&st,0)!=SQLITE_OK)goto done;
        i=0;
        while((step=sqlite3_step(st))==SQLITE_ROW){
            sqlite3_int64 id=sqlite3_column_int64(st,0);
            size_t k=id>0 && id<=INT_MAX?find_id(&s,(int)id):s.n;
            if(i>=s.n || k==s.n || seen[k]){result=LQ_STALE;goto done;}
            seen[k]=1;s.order[i++]=k;
        }
        if(step!=SQLITE_DONE)goto done;
        if(i!=s.n){result=LQ_STALE;goto done;}
        sqlite3_finalize(st);st=0;
    }
    for(i=0;i<s.n;i++)if(s.order[i]==anchor){s.current=i;break;}
    if(i==s.n)goto done;
    *out=s;memset(&s,0,sizeof s);result=LQ_OK;
done:
    free(seen);sqlite3_finalize(st);if(d)sqlite3_close(d);lqb_stock_free(&s);return result;
}
int lqb_capture(const char *db,int shuffle,int current_id,const char *path,lqb_stock *out){
    return lqb_capture_wait(db,shuffle,current_id,path,out,0);
}
void lqb_plan_free(lqb_plan *p){if(p){free(p->rows);memset(p,0,sizeof *p);}}
int lqb_make_plan(const lq_view *q,const lqb_stock *s,int include_current,lqb_plan *out){
    if(!out)return LQ_INVALID;
    memset(out,0,sizeof *out);
    if(!q || !q->items || !q->n || q->n>LQ_LIMIT || q->revision<0 || !s || !s->base || !s->order ||
       !s->n || s->n>LQB_STOCK_LIMIT || s->current>=s->n || (include_current!=0 && include_current!=1))return LQ_INVALID;
    size_t first=s->current+(include_current?0:1);
    /* The post-send verifier has the same stock limit: do not create a plan
     * that cannot subsequently be captured in full. */
    if(q->n+s->n-first>LQB_STOCK_LIMIT)return LQ_FULL;
    lqb_plan p={.n=q->n+s->n-first,.revision=q->revision};
    p.rows=calloc(p.n,sizeof *p.rows);if(!p.rows)return LQ_ERROR;
    for(size_t i=0;i<q->n;i++){
        if(q->items[i].occurrence<=0){lqb_plan_free(&p);return LQ_INVALID;}
        p.rows[i]=(lqb_ref){1,i,q->items[i].occurrence};
    }
    for(size_t i=first;i<s->n;i++){
        size_t k=s->order[i];if(k>=s->n){lqb_plan_free(&p);return LQ_INVALID;}
        p.rows[q->n+i-first]=(lqb_ref){0,k,s->base[k].id};
    }
    *out=p;return LQ_OK;
}
size_t lqb_tail_remaining(const lqb_plan *p,size_t next){
    if(!p || !p->rows || next>=p->n)return 0;
    while(next<p->n && p->rows[next].manual)next++;
    return p->n-next;
}
size_t lqb_tail_preview(const char *db,const lqb_stock *o,const lqb_plan *p,lqb_tail_row *out,size_t cap){
    if(!o || !o->base || !p || !out || !cap)return 0;
    size_t n=lqb_tail_remaining(p,0),first=p->n-n;
    if(n>cap)n=cap;
    if(n>LQB_TAIL_PREVIEW)n=LQB_TAIL_PREVIEW;
    if(!n)return 0;
    sqlite3 *d=NULL;sqlite3_stmt *s=NULL;
    if(db && sqlite3_open_v2(db,&d,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK){
        sqlite3_busy_timeout(d,0);
        if(sqlite3_prepare_v2(d,"SELECT TITLE,NAME,ARTIST,DURATION FROM LIST_SONG_0 "
            "WHERE ID=?1 AND PATH=?2 AND IFNULL(TRACK,0)=?3 AND "
            "(CASE WHEN IS_CUE THEN 1 ELSE 0 END)=?4 AND (CASE WHEN IS_ISO THEN 1 ELSE 0 END)=?5",-1,&s,NULL)!=SQLITE_OK){
            sqlite3_finalize(s);s=NULL;
        }
    }
    size_t i;
    for(i=0;i<n;i++){
        const lqb_ref *r=&p->rows[first+i];
        if(r->manual || r->index>=o->n || o->base[r->index].id!=r->occurrence || !o->base[r->index].path)break;
        const lqb_row *row=&o->base[r->index];lqb_tail_row *v=&out[i];
        memset(v,0,sizeof *v);v->id=row->id;
        const char *base=strrchr(row->path,'/');base=base?base+1:row->path;
        snprintf(v->title,sizeof v->title,"%s",*base?base:"Untitled");
        if(s && sqlite3_reset(s)==SQLITE_OK && sqlite3_bind_int(s,1,row->id)==SQLITE_OK &&
           sqlite3_bind_text(s,2,row->path,-1,SQLITE_STATIC)==SQLITE_OK &&
           sqlite3_bind_int(s,3,row->track)==SQLITE_OK && sqlite3_bind_int(s,4,!!(row->flags&1))==SQLITE_OK &&
           sqlite3_bind_int(s,5,!!(row->flags&2))==SQLITE_OK && sqlite3_step(s)==SQLITE_ROW){
            const char *title=(const char*)sqlite3_column_text(s,0);
            if(!title || !*title)title=(const char*)sqlite3_column_text(s,1);
            const char *artist=(const char*)sqlite3_column_text(s,2);
            if(title && *title)snprintf(v->title,sizeof v->title,"%s",title);
            if(artist)snprintf(v->artist,sizeof v->artist,"%s",artist);
            sqlite3_int64 dur=sqlite3_column_int64(s,3);
            if(dur>0 && dur<=INT_MAX && dur!=86400000)v->dur_ms=(int)dur;
        }
    }
    sqlite3_finalize(s);if(d)sqlite3_close(d);return i;
}
int lqb_replan_suffix(const lq_view *q,const lqb_stock *original,
                      const lqb_plan *old,size_t next,lqb_plan *out){
    if(!out || out==old)return LQ_INVALID;
    memset(out,0,sizeof *out);
    if(!q || (q->n && !q->items) || q->n>LQ_LIMIT || q->revision<0 ||
       !original || !original->base || !old || !old->rows || !old->n ||
       old->n>LQB_STOCK_LIMIT || next>old->n)return LQ_INVALID;
    size_t tail=next;
    while(tail<old->n && old->rows[tail].manual)tail++;
    size_t remaining=old->n-tail;
    if(q->n+remaining>LQB_STOCK_LIMIT)return LQ_FULL;
    lqb_plan p={.n=q->n+remaining,.revision=q->revision};
    if(p.n){
        p.rows=calloc(p.n,sizeof *p.rows);if(!p.rows)return LQ_ERROR;
    }
    for(size_t i=0;i<q->n;i++){
        if(q->items[i].occurrence<=0){lqb_plan_free(&p);return LQ_INVALID;}
        p.rows[i]=(lqb_ref){1,i,q->items[i].occurrence};
    }
    for(size_t i=0;i<remaining;i++){
        lqb_ref r=old->rows[tail+i];
        if(r.manual || r.index>=original->n || original->base[r.index].id!=r.occurrence){
            lqb_plan_free(&p);return LQ_INVALID;
        }
        p.rows[q->n+i]=r;
    }
    *out=p;return LQ_OK;
}
int lqb_verify_segment(const lqb_plan *p,const lq_view *q,const lqb_stock *original,const lqb_stock *actual,size_t first,size_t count,size_t index){
    if(!p || !p->rows || !p->n || !q || (q->n && !q->items) || p->revision!=q->revision || !original || !original->base ||
       !actual || !actual->base || !actual->order || !count || first>=p->n || count>p->n-first ||
       actual->n!=count || index>=count || actual->current!=index || (q->n ? !p->rows[0].manual : p->rows[0].manual))return 0;
    for(size_t i=0;i<count;i++){
        const lqb_ref *r=&p->rows[first+i];const char *path;int track,flags;
        if(r->manual){
            if(r->index>=q->n || q->items[r->index].occurrence!=r->occurrence)return 0;
            const lq_song *m=&q->items[r->index].song;path=m->path;track=m->track;flags=m->flags;
        }else{
            if(r->index>=original->n || original->base[r->index].id!=r->occurrence)return 0;
            const lqb_row *m=&original->base[r->index];path=m->path;track=m->track;flags=m->flags;
        }
        const lqb_row *x=&actual->base[i];
        if(actual->order[i]!=i || x->id<=0 || !path || !x->path || strcmp(path,x->path) || track!=x->track || flags!=x->flags)return 0;
    }
    return actual->base[index].id;
}
int lqb_verify_at(const lqb_plan *p,const lq_view *q,const lqb_stock *original,const lqb_stock *actual,size_t index){
    return p?lqb_verify_segment(p,q,original,actual,0,p->n,index):0;
}
int lqb_verify_plan(const lqb_plan *p,const lq_view *q,const lqb_stock *original,const lqb_stock *actual){
    return lqb_verify_at(p,q,original,actual,0);
}
static int newer(unsigned a,unsigned b){return a!=b && (unsigned)(a-b)<0x80000000u;}
int lqb_ack_arm(lqb_ack *a,const lq_view *q,const lqb_observation *before,unsigned transport_after,unsigned now){
    if(!a)return LQ_INVALID;
    memset(a,0,sizeof *a);a->result=LQB_ABORT;
    if(!q || !q->items || !q->n || q->revision<0 || q->items[0].occurrence<=0 || !before || !before->local ||
       !before->confirmed || before->provisional || !newer(transport_after,before->transport))return LQ_INVALID;
    a->target=q->items[0];a->revision=q->revision;a->generation=before->generation;a->transport=transport_after;
    a->pre_token=before->token;a->pre_seq=before->pos_seq;a->library=before->library;a->media=before->media;
    a->at=now;a->result=LQB_WAIT;return LQ_OK;
}
int lqb_ack_poll(lqb_ack *a,const lqb_observation *o,unsigned now){
    if(!a || !o)return LQB_ABORT;
    if(a->result!=LQB_WAIT)return a->result;
    if(!o->local || o->generation!=a->generation || o->transport!=a->transport || o->library!=a->library || o->media!=a->media)
        return a->result=LQB_ABORT;
    if(now-a->at>=LQB_ACK_MS)return a->result=LQB_TIMEOUT;
    if(!o->confirmed || o->provisional || (o->token==a->pre_token && !a->verified_restart))return LQB_WAIT;
    if(a->row && o->token!=a->token)return a->result=LQB_ABORT;
    if(o->row_id<=0 || o->verified_row!=o->row_id || !o->path || strcmp(o->path,a->target.song.path) ||
       o->track!=a->target.song.track || o->flags!=a->target.song.flags){
        a->sampled=0;return LQB_WAIT;
    }
    if(a->row && o->row_id!=a->row)return a->result=LQB_ABORT;
    if(!a->row){a->row=o->row_id;a->token=o->token;}
    /* Same-path CUE transitions reset pos_seq in IPC. Never credit a reset
     * or a position report preceding the current track's path epoch. */
    if(!o->playing || o->position_ms<0 || !o->pos_seq || !newer(o->pos_seq,o->path_seq)){a->sampled=0;return LQB_WAIT;}
    if(!a->sampled){
        if(!newer(o->pos_seq,a->pre_seq) || o->position_ms>4000)return LQB_WAIT;
        a->sampled=1;a->last_seq=o->pos_seq;a->position=o->position_ms;a->sample_at=now;
        return LQB_WAIT;
    }
    if(!newer(o->pos_seq,a->last_seq)){
        /* Identical report is harmless; contradictory or regressed
         * evidence must not bridge two otherwise advancing samples. */
        if(o->pos_seq!=a->last_seq || o->position_ms!=a->position)a->sampled=0;
        return LQB_WAIT;
    }
    long delta=o->position_ms-a->position;unsigned elapsed=now-a->sample_at;
    if(delta>0 && delta<=5000 && (unsigned long)delta<=(unsigned long)elapsed+1000u){a->last_seq=o->pos_seq;a->position=o->position_ms;return a->result=LQB_STARTED;}
    if(delta<0 || delta>5000 || (delta>0 && (unsigned long)delta>(unsigned long)elapsed+1000u))return a->result=LQB_ABORT;
    return LQB_WAIT;
}
