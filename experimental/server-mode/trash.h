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
static int trash_original(int dir,char encoded[4096],char decoded[PATH_LIMIT+1]){
    int f=resume_file(dir,"original",O_RDONLY);
    if(f<0)return 0;
    struct stat st;
    int ok=fstat(f,&st)==0&&st.st_size>0&&st.st_size<4096&&read(f,encoded,(size_t)st.st_size)==st.st_size;
    close(f);
    if(!ok||memchr(encoded,0,(size_t)st.st_size))return 0;
    encoded[st.st_size]=0;
    return decode_path(encoded,decoded)==0&&*decoded;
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
        if(safe_entry(d,"payload",&st)&&trash_original(d,encoded,path)){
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
