/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A durable item contains an encoded original path and one renamed tree.
 * Recovery ignores incomplete records, and restore never replaces a name. */
static int trash_base(int create){
    if(create&&mkdirat(rootfd,".diskos-trash",0700)==0){if(fsync(rootfd)<0)return -1;}
    else if(create&&errno!=EEXIST)return -1;
    int d=openat(rootfd,".diskos-trash",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    struct stat st;
    if(d>=0&&(fstat(d,&st)<0||st.st_dev!=rootdev)){close(d);errno=EXDEV;return -1;}
    return d;
}
static int trash_open(int base,const char *id){
    int d=openat(base,id,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    struct stat st;
    if(d>=0&&(fstat(d,&st)<0||st.st_dev!=rootdev)){close(d);return -1;}
    return d;
}
static int trash_record(int dir,const char *record,char encoded[4096],char decoded[PATH_LIMIT+1]){
    int f=resume_file(dir,record,O_RDONLY);
    if(f<0)return 0;
    struct stat st;
    int ok=fstat(f,&st)==0&&st.st_size>0&&st.st_size<4096&&read(f,encoded,(size_t)st.st_size)==st.st_size;
    close(f);
    if(!ok||memchr(encoded,0,(size_t)st.st_size))return 0;
    encoded[st.st_size]=0;
    return decode_path(encoded,decoded)==0&&*decoded;
}
static int trash_original(int dir,char encoded[4096],char decoded[PATH_LIMIT+1]){
    return trash_record(dir,"original",encoded,decoded);
}
static void trash_move(int client,char *path,const char *encoded,long long until){
    const char *name;int parent=parent_for(path,&name),base=-1,slot=-1;
    struct stat st;char id[33];int moved=0,err=EIO;
    if(parent<0||!safe_entry(parent,name,&st)){err=ENOENT;goto done;}
    if(!mutation_admitted()||now_ms()>=until)goto done;
    base=trash_base(1);
    if(base<0||random_hex(id)<0)goto done;
    if(mkdirat(base,id,0700)<0)goto done;
    slot=trash_open(base,id);
    if(slot<0)goto done;
    int f=resume_file(slot,"original",O_WRONLY|O_CREAT|O_EXCL);
    if(f<0)goto done;
    int ok=write_all_file(f,encoded,strlen(encoded))==0&&fsync(f)==0;
    if(close(f)<0)ok=0;
    if(!ok||fsync(slot)<0||fsync(base)<0||!mutation_admitted()||now_ms()>=until)goto done;
    if(rename_between(parent,name,slot,"payload")<0){err=errno;goto done;}
    moved=1;synced_result(client,slot,parent,until);
done:
    if(slot>=0){if(!moved){unlinkat(slot,"original",0);unlinkat(base,id,AT_REMOVEDIR);}close(slot);}
    if(base>=0)close(base);
    if(parent>=0)close(parent);
    if(!moved)mutation_error(client,err,until);
}
static void trash_restore(int client,const char *id,long long until){
    int base=trash_base(0),slot=base>=0?trash_open(base,id):-1,parent=-1,err=ENOENT;
    char encoded[4096],path[PATH_LIMIT+1];struct stat st;const char *name;
    if(slot<0||!safe_entry(slot,"payload",&st)||!trash_original(slot,encoded,path))goto done;
    if(fstatat(slot,"purging",&st,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT){err=EEXIST;goto done;}
    parent=parent_for(path,&name);if(parent<0)goto done;
    err=EIO;
    if(!mutation_admitted()||now_ms()>=until)goto done;
    if(rename_between(slot,"payload",parent,name)<0){err=errno;goto done;}
    int durable=synced_result(client,slot,parent,until);err=0;
    /* Do not erase the original-path recovery record after uncertain sync. */
    if(durable){
        if(unlinkat(slot,"original",0)==0){
            (void)fsync(slot);
            if(unlinkat(base,id,AT_REMOVEDIR)==0)(void)fsync(base);
        }
    }
done:
    if(parent>=0)close(parent);
    if(slot>=0)close(slot);
    if(base>=0)close(base);
    if(err)mutation_error(client,err,until);
}
/* Purge is deliberately irreversible. Preflight validates the whole tree
 * before publishing a durable intent. An interrupted purge is listed as
 * such and can be retried, but can never restore a partially removed tree.
 * The server serializes requests; the root must remain exclusively owned. */
static int trash_purge_tree(int parent,const char *name,unsigned depth,int remove,long long until){
    struct stat st,opened;
    if(depth>COPY_DEPTH||now_ms()>=until||!mutation_admitted()||!safe_entry(parent,name,&st))return 0;
    if(!S_ISDIR(st.st_mode))return !remove||unlinkat(parent,name,0)==0;
    int d=openat(parent,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(d<0)return 0;
    if(fstat(d,&opened)<0||opened.st_dev!=st.st_dev||opened.st_ino!=st.st_ino){close(d);return 0;}
    DIR *entries=fdopendir(d);
    if(!entries){close(d);return 0;}
    int ok=1;
    for(;;){
        if(now_ms()>=until||stop){ok=0;break;}
        errno=0;struct dirent *e=readdir(entries);
        if(!e){ok=!errno;break;}
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
        if(!trash_purge_tree(d,e->d_name,depth+1,remove,until)){ok=0;break;}
    }
    if(remove&&fsync(d)<0){if(sd_write_test)sd_sync_failed=1;ok=0;}
    if(closedir(entries)<0)ok=0;
    return ok&&(!remove||(mutation_admitted()&&now_ms()<until&&unlinkat(parent,name,AT_REMOVEDIR)==0));
}
static void trash_purge(int client,const char *id,long long until){
    int base=trash_base(0),slot=base>=0?trash_open(base,id):-1,status=503;
    char encoded[4096],path[PATH_LIMIT+1];struct stat st;
    const char *reason="Unavailable",*body="Purge incomplete; refresh Trash and retry\n";
    if(slot<0){status=404;reason="Not Found";body="Trash item unavailable\n";goto done;}
    if(!mutation_admitted()||now_ms()>=until)goto done;
    int pending=trash_record(slot,"purging",encoded,path);
    if(pending){
        if(fstatat(slot,"original",&st,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT)goto done;
    }else{
        if(!trash_original(slot,encoded,path)){status=404;reason="Not Found";body="Trash item unavailable\n";goto done;}
        if(!trash_purge_tree(slot,"payload",0,0,until)){
            status=409;reason="Conflict";body="Trash tree cannot be safely purged; nothing deleted\n";goto done;
        }
        if(!mutation_admitted()||now_ms()>=until||rename_between(slot,"original",slot,"purging")<0)goto done;
    }
    /* Also re-sync on recovery before deleting any remaining payload. */
    if(fsync(slot)<0||fsync(base)<0)goto sync_failed;
    if(fstatat(slot,"payload",&st,AT_SYMLINK_NOFOLLOW)==0){
        if(!trash_purge_tree(slot,"payload",0,1,until))goto done;
    }else if(errno!=ENOENT)goto done;
    if(fsync(slot)<0)goto sync_failed;
    if(!mutation_admitted()||now_ms()>=until||unlinkat(slot,"purging",0)<0)goto done;
    if(fsync(slot)<0)goto sync_failed;
    if(unlinkat(base,id,AT_REMOVEDIR)<0)goto done;
    if(fsync(base)<0)goto sync_failed;
    status=200;reason="OK";body="Permanently deleted\n";goto done;
sync_failed:
    if(sd_write_test)sd_sync_failed=1;
    body="Purge durability not confirmed; check Trash before retrying\n";
done:
    if(slot>=0)close(slot);
    if(base>=0)close(base);
    plain(client,status,reason,body,until);
}
static void trash_list(int client,const char *after,long long until){
    int base=trash_base(0);
    if(base<0){if(errno==ENOENT)plain(client,after?409:200,after?"Conflict":"OK",after?"Trash changed; reload the first page\n":"",until);else mutation_error(client,EIO,until);return;}
    DIR *entries=fdopendir(base);
    if(!entries){close(base);mutation_error(client,EIO,until);return;}
    struct stat before,latest;char start[LIST_CURSOR],cursor[LIST_CURSOR];
    long position=0;
    if(fstat(base,&before)<0||page_position(start,&before,0)>=(int)sizeof start){
        closedir(entries);mutation_error(client,EIO,until);return;
    }
    if(after){
        const char *offset=strrchr(after,'.');char *end=NULL;
        errno=0;position=offset&&offset[1]?strtol(offset+1,&end,16):-1;
        if(position<0||errno||!end||*end||strlen(after)>=LIST_CURSOR){
            closedir(entries);plain(client,400,"Bad Request","Invalid Trash cursor\n",until);return;
        }
        if(page_position(cursor,&before,position)>=(int)sizeof cursor||strcmp(after,cursor)){
            closedir(entries);plain(client,409,"Conflict","Trash changed; reload the first page\n",until);return;
        }
        seekdir(entries,position);
    }
    char *out=malloc(16*4140+LIST_CURSOR+4);size_t used=0;unsigned scanned=0,count=0;int ok=out!=NULL;
    while(ok&&count<16&&scanned<128){
        if(stop||now_ms()>=until){ok=0;break;}
        errno=0;struct dirent *e=readdir(entries);
        if(!e){ok=!errno;break;}
        scanned++;
        if(!upload_id_ok(e->d_name))continue;
        int d=trash_open(base,e->d_name);if(d<0)continue;
        struct stat st;char encoded[4096],path[PATH_LIMIT+1];
        int purging=trash_record(d,"purging",encoded,path);
        if(purging){
            used+=(size_t)snprintf(out+used,4140,"%s\t%s\tpurging\n",e->d_name,encoded);count++;
        }else if(safe_entry(d,"payload",&st)&&trash_original(d,encoded,path)){
            used+=(size_t)snprintf(out+used,4140,"%s\t%s\n",e->d_name,encoded);count++;
        }
        close(d);
    }
    if(ok&&(count==16||scanned==128)){
        long next=telldir(entries);
        if(next<0||next==position||page_position(cursor,&before,next)>=(int)sizeof cursor)ok=0;
        else used+=(size_t)snprintf(out+used,LIST_CURSOR+4,">\t%s\n",cursor);
    }
    if(ok&&(fstat(base,&latest)<0||page_position(cursor,&latest,0)>=(int)sizeof cursor))ok=0;
    if(ok&&strcmp(start,cursor)){
        closedir(entries);free(out);
        plain(client,409,"Conflict","Trash changed; reload the first page\n",until);return;
    }
    closedir(entries);
    if(ok)reply(client,200,"OK","text/plain; charset=utf-8",out,used,until);
    else mutation_error(client,EIO,until);
    free(out);
}
