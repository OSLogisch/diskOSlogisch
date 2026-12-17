/* SPDX-License-Identifier: GPL-3.0-or-later */
/* One append-only partial file per client-generated transfer ID. A separate
 * atomic checkpoint records the durable prefix. Bytes written after that
 * checkpoint are discarded on retry, including after an unclean shutdown. */
#define RESUME_CHUNK (4u*1024u*1024u)
static int upload_id_ok(const char *id){
    return id&&strlen(id)==32&&strspn(id,"0123456789abcdef")==32;
}
static int upload_number(const char *s,unsigned long long *n){
    if(!s||!*s)return 0;
    const char *end=s;
    *n=range_number(&end);
    return !*end&&*n<=INT64_MAX&&end>s;
}
static int resume_file(int dir,const char *name,int flags){
    struct stat before,st;
    if(!(flags&O_CREAT)){
        if(fstatat(dir,name,&before,AT_SYMLINK_NOFOLLOW)<0)return -1;
        if(!S_ISREG(before.st_mode)||before.st_nlink!=1||before.st_dev!=rootdev){errno=EINVAL;return -1;}
    }
    int f=openat(dir,name,flags|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
    if(f<0)return -1;
    if(fstat(f,&st)==0&&S_ISREG(st.st_mode)&&st.st_nlink==1&&st.st_dev==rootdev&&
       ((flags&O_CREAT)||st.st_ino==before.st_ino))return f;
    close(f);errno=EINVAL;return -1;
}
static int resume_checkpoint(int stage,const char *name,unsigned long long total,unsigned long long offset){
    char record[320];int n=snprintf(record,sizeof record,"%llu %llu\n%s\n",total,offset,name);
    if(n<=0||(size_t)n>=sizeof record)return 0;
    if(unlinkat(stage,"checkpoint.new",0)<0&&errno!=ENOENT)return 0;
    int f=resume_file(stage,"checkpoint.new",O_WRONLY|O_CREAT|O_EXCL);
    if(f<0)return 0;
    int ok=write_all_file(f,record,(size_t)n)==0&&fsync(f)==0;
    if(close(f)<0)ok=0;
    if(ok&&mutation_admitted()&&renameat(stage,"checkpoint.new",stage,"checkpoint")==0)return fsync(stage)==0;
    return 0;
}
static int resume_offset(int stage,const char *name,unsigned long long total,unsigned long long *offset){
    int f=resume_file(stage,"checkpoint",O_RDONLY);
    if(f<0)return 0;
    struct stat st;char rec[321],expected[320];
    int ok=fstat(f,&st)==0&&st.st_size>0&&st.st_size<(off_t)sizeof rec&&
        read(f,rec,(size_t)st.st_size)==st.st_size;
    close(f);
    if(!ok)return 0;
    rec[st.st_size]=0;
    const char *p=rec,*start=p;
    unsigned long long saved_total=range_number(&p);
    if(p==start||*p!=' '||saved_total!=total)return 0;
    start=++p;*offset=range_number(&p);
    if(p==start||*p!='\n'||*offset>total)return 0;
    int n=snprintf(expected,sizeof expected,"%llu %llu\n%s\n",total,*offset,name);
    return n==st.st_size&&!memcmp(rec,expected,(size_t)n);
}
/* Only remove records owned by this transfer. Refuse unknown entries before
 * deleting anything, and never acknowledge a failed discard as successful. */
static int resume_owned(int stage){
    int scan=openat(stage,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    DIR *dir=scan>=0?fdopendir(scan):NULL;
    if(!dir){if(scan>=0)close(scan);return 0;}
    int ok=1;
    for(;;){
        errno=0;struct dirent *e=readdir(dir);
        if(!e){ok=!errno;break;}
        const char *n=e->d_name;struct stat st;
        if(!strcmp(n,".")||!strcmp(n,".."))continue;
        if((strcmp(n,"data")&&strcmp(n,"checkpoint.new")&&strcmp(n,"checkpoint"))||
           fstatat(stage,n,&st,AT_SYMLINK_NOFOLLOW)<0||
           !S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_dev!=rootdev){ok=0;break;}
    }
    closedir(dir);
    return ok;
}
static int resume_cleanup(int parent,int stage,const char *id){
    if(!resume_owned(stage))return 0;
    const char *names[]={"checkpoint.new","data","checkpoint"};
    for(unsigned i=0;i<sizeof names/sizeof names[0];i++){
        if(!mutation_admitted())return 0;
        if(unlinkat(stage,names[i],0)<0&&errno!=ENOENT)return 0;
    }
    if(fsync(stage)<0){if(sd_write_test)sd_sync_failed=1;return 0;}
    if(!mutation_admitted()||unlinkat(parent,id,AT_REMOVEDIR)<0)return 0;
    if(fsync(parent)<0){if(sd_write_test)sd_sync_failed=1;return 0;}
    return 1;
}
/* Transfer inventory shares the ordinary directory cursor and never
 * follows or removes unexpected entries. No recursive scan is necessary. */
static int resume_list_entry(int parent,const char *entry,char out[RESUME_LIST_BYTES]){
    static const char prefix[]=".diskos-resume-";
    if(strncmp(entry,prefix,sizeof prefix-1)||!upload_id_ok(entry+sizeof prefix-1))return 0;
    const char *id=entry+sizeof prefix-1,*state="blocked";
    char encoded[766]="-";unsigned long long total=0,saved=0;
    struct stat st;int stage=openat(parent,entry,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(stage>=0&&fstat(stage,&st)==0&&st.st_dev==rootdev&&resume_owned(stage)){
        state="incomplete";
        int f=resume_file(stage,"checkpoint",O_RDONLY);
        if(f>=0){
            char rec[321];
            ssize_t n=read(f,rec,sizeof rec-1);
            if(n>0&&fstat(f,&st)==0&&st.st_size==n&&!memchr(rec,0,(size_t)n)){
                rec[n]=0;
                const char *p=rec;unsigned long long t=range_number(&p);
                if(p>rec&&*p==' '&&t<=INT64_MAX){
                    const char *start=++p;unsigned long long o=range_number(&p);
                    if(p>start&&*p=='\n'&&o<=t){
                        char *name=(char*)p+1,*end=strchr(name,'\n');
                        if(end&&end[1]==0&&end>name){
                            *end=0;
                            if(visible(name)&&!strchr(name,'/')&&resume_offset(stage,name,t,&saved)){
                                total=t;encode_name(encoded,name);
                                struct stat data;
                                if(fstatat(stage,"data",&data,AT_SYMLINK_NOFOLLOW)==0&&
                                   S_ISREG(data.st_mode)&&data.st_nlink==1&&data.st_dev==rootdev&&
                                   data.st_size>=0&&(unsigned long long)data.st_size>=saved)state="partial";
                                else if(saved==total)state="record-only";
                            }
                        }
                    }
                }
            }
            close(f);
        }
    }
    if(stage>=0)close(stage);
    int n=snprintf(out,RESUME_LIST_BYTES,"%s\t%s\t%llu\t%llu\t%s\n",id,encoded,saved,total,state);
    return n>0&&n<RESUME_LIST_BYTES?n:-1;
}
static void resume_discard(int client,char *path,const char *id,long long until){
    int parent=open_path(path,1),stage=-1;
    struct stat st;char name[64];
    int status=503;const char *reason="Unavailable",*body="Cannot discard transfer; inspect before retrying\n";
    if(parent<0){status=404;reason="Not Found";goto done;}
    snprintf(name,sizeof name,".diskos-resume-%s",id);
    stage=openat(parent,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(stage<0){if(errno==ENOENT){status=404;reason="Not Found";}else if(errno==ELOOP||errno==ENOTDIR){status=409;reason="Conflict";}goto done;}
    if(fstat(stage,&st)<0||st.st_dev!=rootdev||!resume_owned(stage)){
        status=409;reason="Conflict";body="Unsafe transfer record; no files removed\n";goto done;
    }
    if(!mutation_admitted()||now_ms()>=until||!resume_cleanup(parent,stage,name))goto done;
    status=204;reason="No Content";body="";
done:
    if(stage>=0)close(stage);
    if(parent>=0)close(parent);
    plain(client,status,reason,body,until);
}
static int resume_body(int client,int file,const char *initial,size_t have,unsigned long long length,long long until){
    if(write_all_file(file,initial,have)<0)return 0;
    length-=have;
    char block[16384];
    while(length){
        if(!wait_fd(client,POLLIN,until))return 0;
        size_t want=length<sizeof block?(size_t)length:sizeof block;
        ssize_t n=recv(client,block,want,MSG_DONTWAIT);
        if(n<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(n<=0||write_all_file(file,block,(size_t)n)<0)return 0;
        length-=(size_t)n;
    }
    return fsync(file)==0;
}
/* Compare the selected source with the durable checkpoint (or the final
 * file after a lost Created response). Never write during verification.
 * Memory remains bounded; HTTP works on Safari without secure-context crypto. */
static int resume_compare_block(int file,const char *incoming,size_t n,int *equal){
    char disk[8192];
    while(n){
        size_t want=n<sizeof disk?n:sizeof disk;
        ssize_t got=read(file,disk,want);
        if(got<0&&errno==EINTR)continue;
        if(got<=0)return 0;
        if(memcmp(disk,incoming,(size_t)got))*equal=0;
        incoming+=got;n-=(size_t)got;
    }
    return 1;
}
static void upload_verify(int client,char *path,const char *id,const char *match,unsigned long long total,
            unsigned long long offset,unsigned long long length,const char *initial,size_t have,long long until){
    const char *name;int parent=parent_for(path,&name),stage=-1,file=-1,status=503;
    const char *reason="Unavailable",*body="Cannot verify source; transfer unchanged\n";
    struct stat before,after,st;char partial[64],position[32],tag[256];
    unsigned long long saved=0;int equal=1;
    if(parent<0){status=404;reason="Not Found";goto done;}
    if(!mutation_admitted())goto done;
    if(fstatat(parent,name,&st,AT_SYMLINK_NOFOLLOW)==0){
        file=resume_file(parent,name,O_RDONLY);
        saved=total;
        if(file<0||fstat(file,&before)<0||(unsigned long long)before.st_size!=total)goto mismatch;
    }else{
        if(errno!=ENOENT)goto done;
        snprintf(partial,sizeof partial,".diskos-resume-%s",id);
        stage=openat(parent,partial,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        if(stage<0){if(errno==ENOENT){status=404;reason="Not Found";}goto done;}
        if(fstat(stage,&st)<0||st.st_dev!=rootdev||!resume_offset(stage,name,total,&saved))goto mismatch;
        file=resume_file(stage,"data",O_RDONLY);
        if(file<0||fstat(file,&before)<0||before.st_size<(off_t)saved)goto done;
    }
    if(!download_tag(tag,&before))goto done;
    if(match&&strcmp(match,tag)){
        status=412;reason="Precondition Failed";body="Transfer changed during verification\n";goto done;
    }
    if(offset>saved||length>saved-offset)goto mismatch;
    if(lseek(file,(off_t)offset,SEEK_SET)<0||!resume_compare_block(file,initial,have,&equal))goto done;
    unsigned long long remaining=length-have;
    char block[8192];
    while(remaining){
        if(!wait_fd(client,POLLIN,until))goto done;
        size_t want=remaining<sizeof block?(size_t)remaining:sizeof block;
        ssize_t n=recv(client,block,want,MSG_DONTWAIT);
        if(n<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(n<=0||!resume_compare_block(file,block,(size_t)n,&equal))goto done;
        remaining-=(size_t)n;
    }
    if(fstat(file,&after)<0||!copy_unchanged(&before,&after))goto done;
    if(!equal)goto mismatch;
    snprintf(position,sizeof position,"%llu\n",offset+length);
    char response[640];
    int n=snprintf(response,sizeof response,
        "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
        "Content-Length: %zu\r\nETag: %s\r\nX-Upload-Target: %s\r\n"
        "Connection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
        "Referrer-Policy: no-referrer\r\n\r\n%s",
        strlen(position),tag,stage<0?"final":"partial",position);
    if(n>0&&(size_t)n<sizeof response){
        (void)send_all(client,response,(size_t)n,until);
        status=0;
    }
    goto done;
mismatch:
    status=409;reason="Conflict";body="Selected file does not match the saved transfer or destination\n";
done:
    if(file>=0)close(file);
    if(stage>=0)close(stage);
    if(parent>=0)close(parent);
    if(status)plain(client,status,reason,body,until);
}
static void upload_resume(int client,char *path,const char *method,const char *id,
            unsigned long long total,unsigned long long offset,unsigned long long length,
            const char *initial,size_t have,long long until){
    const char *name;
    int parent=parent_for(path,&name);
    if(parent<0){plain(client,404,"Not Found","Parent unavailable\n",until);return;}
    char partial[64];snprintf(partial,sizeof partial,".diskos-resume-%s",id);
    int append=!strcmp(method,"PUT"),abort=!strcmp(method,"DELETE"),stage=-1,file=-1;
    int made=0,initialized=0,status=503;
    const char *reason="Unavailable",*body="Transfer unavailable; retry from checkpoint\n";
    char position[32];struct stat st;
    if(!mutation_admitted())goto done;
    if(!abort){
        if(fstatat(parent,name,&st,AT_SYMLINK_NOFOLLOW)==0){
            status=409;reason="Conflict";body="Destination already exists; check its contents\n";goto done;
        }
        if(errno!=ENOENT)goto done;
    }
    if(append&&offset==0&&(length||!total)){
        made=mkdirat(parent,partial,0700)==0;
        if(!made&&errno!=EEXIST)goto done;
    }
    stage=openat(parent,partial,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(stage<0){if(errno==ENOENT){status=404;reason="Not Found";body="No saved transfer\n";}goto done;}
    if(fstat(stage,&st)<0||st.st_dev!=rootdev)goto done;
    unsigned long long saved=0;
    if(made){
        file=resume_file(stage,"data",O_RDWR|O_CREAT|O_EXCL);
        if(file<0||fsync(file)<0||!resume_checkpoint(stage,name,total,0)||fsync(parent)<0)goto done;
        initialized=1;
    }else if(!resume_offset(stage,name,total,&saved)){
        status=409;reason="Conflict";body="Transfer ID, destination or size mismatch\n";goto done;
    }
    if(abort){
        if(!mutation_admitted()||!resume_cleanup(parent,stage,partial))goto done;
        status=204;reason="No Content";body="";goto done;
    }
    if(append&&offset!=saved){status=409;reason="Conflict";body="Upload offset changed\n";goto done;}
    if(file<0)file=resume_file(stage,"data",append?O_RDWR:O_RDONLY);
    if(file<0||fstat(file,&st)<0||st.st_size<(off_t)saved)goto done;
    if(append){
        if(ftruncate(file,(off_t)saved)<0||lseek(file,(off_t)saved,SEEK_SET)<0||
           !resume_body(client,file,initial,have,length,until)||!mutation_admitted())goto done;
        saved+=length;
        if(!resume_checkpoint(stage,name,total,saved))goto done;
        if(saved==total){
            if(!mutation_admitted()||now_ms()>=until)goto done;
            if(rename_between(stage,"data",parent,name)<0){
                if(errno==EEXIST){status=409;reason="Conflict";body="Destination already exists\n";}
                goto done;
            }
            /* Final name exists now. Sync both sides before acknowledging. */
            int stage_synced=fsync(stage)==0;
            int parent_synced=fsync(parent)==0;
            session_dirty=1;
            if(!stage_synced||!parent_synced){
                if(sd_write_test)sd_sync_failed=1;
                fprintf(stderr,"warning: resumable upload directory sync failed after commit\n");
                plain(client,201,"Created","Created; directory sync not confirmed\n",until);
                /* Keep the recovery record if either side is uncertain. */
            }else{
                /* Acknowledgement follows cleanup: the next request/client
                 * must never see a successful upload with a live checkpoint. */
                int removed=resume_cleanup(parent,stage,partial);
                if(!removed)fprintf(stderr,"warning: completed upload recovery record retained\n");
                plain(client,201,"Created",removed?"Created\n":"Created; recovery record retained\n",until);
            }
            status=0;goto done;
        }
    }
    snprintf(position,sizeof position,"%llu\n",saved);
    status=200;reason="OK";body=position;
done:
    if(file>=0)close(file);
    if(stage>=0){
        if(made&&!initialized&&!resume_cleanup(parent,stage,partial))
            fprintf(stderr,"warning: incomplete upload recovery record retained\n");
        close(stage);
    }
    close(parent);
    if(status)plain(client,status,reason,body,until);
}
