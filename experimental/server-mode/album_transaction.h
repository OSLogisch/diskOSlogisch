/* SPDX-License-Identifier: GPL-3.0-or-later */
#define ALBUM_MAX_TRACKS 256u
#define ALBUM_PATH_BYTES (ALBUM_MAX_TRACKS * (3u * PATH_LIMIT + 1u) + 1u)

static int album_exchange(int dir,const char *a,const char *b){
#ifdef SYS_renameat2
    return (int)syscall(SYS_renameat2,dir,a,dir,b,2u); /* RENAME_EXCHANGE */
#else
    (void)dir;(void)a;(void)b;errno=ENOSYS;return -1;
#endif
}

#define ALBUM_PENDING ".diskos-album-pending"
#define ALBUM_COMMITTED ".diskos-album-committed"
#define ALBUM_DRAFT ".diskos-album-draft"

static int album_inode(int dir,const char *name,uintmax_t *ino){
    struct stat st;
    if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)<0)return -1;
    if(!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_dev!=rootdev){errno=EINVAL;return -1;}
    *ino=st.st_ino;
    return 0;
}

/* Journal entries are durable before the first exchange. Each records both
 * inode identities so recovery can resume even if interrupted during cleanup. */
static int album_recover(const char *journal,int committed){
    int fd=openat(rootfd,journal,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)return errno==ENOENT?0:-1;
    struct stat st;
    if(fstat(fd,&st)<0||!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_dev!=rootdev){
        close(fd);return -1;
    }
    FILE *file=fdopen(fd,"r");
    if(!file){close(fd);return -1;}
    char line[3*PATH_LIMIT+192];
    unsigned count=0;
    int ok=1;
    while(ok&&fgets(line,sizeof line,file)){
        char temp[96],path[PATH_LIMIT+1];
        uintmax_t before,after,live,saved;
        int offset=0;
        char *end=strchr(line,'\n');
        if(!end||++count>ALBUM_MAX_TRACKS||
           sscanf(line,"%ju %ju %95[.a-z0-9-] %n",&before,&after,temp,&offset)!=3||
           !offset||line+offset>=end||strncmp(temp,".diskos-tag-",12)||before==after){
            ok=0;break;
        }
        *end=0;
        if(decode_path(line+offset,path)<0||(!ft_extension(path)&&!mp_ext(path))){
            ok=0;break;
        }
        const char *name;
        int dir=parent_for(path,&name);
        if(dir<0){ok=0;break;}
        if(sd_write_test&&!sd_test_root_current()){close(dir);ok=0;break;}
        int has_saved=album_inode(dir,temp,&saved)==0;
        int missing=!has_saved&&errno==ENOENT;
        ok=(has_saved||missing)&&album_inode(dir,name,&live)==0;
        uintmax_t expected=committed?after:before;
        uintmax_t discard=committed?before:after;
        if(ok&&!committed&&has_saved&&live==after&&saved==before){
            ok=album_exchange(dir,temp,name)==0&&fsync(dir)==0;
            if(ok){live=before;saved=after;}
        }
        if(ok)ok=live==expected&&(!has_saved||(saved==discard&&unlinkat(dir,temp,0)==0));
        if(ok)ok=fsync(dir)==0;
        close(dir);
    }
    if(ferror(file)||!count)ok=0;
    if(fclose(file)<0)ok=0;
    if(!ok)return -1;
    if(unlinkat(rootfd,journal,0)<0||fsync(rootfd)<0)return -1;
    if(committed)session_dirty=1;
    return 0;
}

static int album_prepare_journal(album_edit *items,const char **paths,unsigned count){
    int fd=openat(rootfd,ALBUM_DRAFT,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(fd<0)return -1;
    int ok=1;
    for(unsigned i=0;ok&&i<count;i++){
        album_edit *item=&items[i];
        if(item->dir<0)continue;
        uintmax_t after;
        ok=album_inode(item->dir,item->temp,&after)==0&&fsync(item->dir)==0&&
           dprintf(fd,"%ju %ju %s %s\n",(uintmax_t)item->original.st_ino,after,item->temp,paths[i])>0;
    }
    if(ok)ok=fsync(fd)==0;
    if(close(fd)<0)ok=0;
    if(ok)ok=renameat(rootfd,ALBUM_DRAFT,rootfd,ALBUM_PENDING)==0;
    if(!ok){unlinkat(rootfd,ALBUM_DRAFT,0);return -1;}
    return 0;
}

static int album_recover_startup(void){
    /* A draft alone predates the first exchange. It never owns originals. */
    if(unlinkat(rootfd,ALBUM_DRAFT,0)<0&&errno!=ENOENT)return -1;
    return album_recover(ALBUM_PENDING,0)<0||album_recover(ALBUM_COMMITTED,1)<0?-1:0;
}

/* The server runs one request at a time. Negative client descriptors let the
 * existing editors report staging results without writing an HTTP response. */
static void album_receive(int client,int cover,unsigned long long length,
                          const char *initial,size_t have,long long until){
    const size_t payload_max=cover?FC_MAX:FT_PATCH_MAX;
    if(!length||length>ALBUM_PATH_BYTES+payload_max){
        plain(client,400,"Bad Request","Invalid album request size\n",until);return;
    }
    char *body=malloc((size_t)length+1);
    album_edit *items=calloc(ALBUM_MAX_TRACKS,sizeof *items);
    char *patch=cover?NULL:malloc(FT_PATCH_MAX+1);
    const char *paths[ALBUM_MAX_TRACKS];
    unsigned count=0,staged=0;
    int journaled=0,has_changes=0;
    int status=400,cleanup_failed=0;
    const char *reason="Bad Request",*message="Invalid album request\n";
    if(!body||!items||(!cover&&!patch)){
        status=503;reason="Unavailable";message="Memory unavailable\n";goto done;
    }
    memcpy(body,initial,have);
    while(have<length){
        if(!wait_fd(client,POLLIN,until))goto done;
        ssize_t n=recv(client,body+have,(size_t)length-have,MSG_DONTWAIT);
        if(n<0&&(errno==EINTR||errno==EAGAIN))continue;
        if(n<=0)goto done;
        have+=(size_t)n;
    }
    body[length]=0;
    char *payload=NULL;
    for(char *line=body;line<body+length;){
        char *end=memchr(line,'\n',(size_t)(body+length-line));
        if(!end||memchr(line,0,(size_t)(end-line)))goto done;
        *end=0;
        if(end==line){payload=end+1;break;}
        if(count==ALBUM_MAX_TRACKS||decode_path(line,items[count].path)<0||
           (!ft_extension(items[count].path)&&!mp_ext(items[count].path)))goto done;
        for(unsigned j=0;j<count;j++)if(!strcmp(items[j].path,items[count].path))goto done;
        paths[count]=line;
        items[count++].dir=-1;
        line=end+1;
    }
    if(!payload||!count||(size_t)(body+length-payload)>payload_max)goto done;
    size_t size=(size_t)(body+length-payload);
    if(!cover){
        ft_edit fields[FT_PATCH_COUNT];unsigned field_count;uint32_t mask;
        const uint32_t allowed=(1u<<1)|(1u<<2)|(1u<<3)|(1u<<4)|(1u<<5)|(1u<<10);
        memcpy(patch,payload,size+1);
        if(memchr(payload,0,size)||ft_parse_patch(patch,fields,&field_count,&mask)<0||(mask&~allowed))goto done;
    }

    for(unsigned i=0;i<count;i++){
        album_edit *item=&items[i];
        album_stage=item;
        album_status=0;
        album_message="Track could not be staged\n";
        int mp3=mp_ext(item->path);
        if(cover)(mp3?mp_art_save:fc_save)(-1,item->path,(unsigned char*)payload,size,until);
        else{
            memcpy(patch,payload,size+1);
            (mp3?mp_save:ft_save)(-1,item->path,patch,until);
        }
        album_stage=NULL;
        staged=i+1;
        if(album_status!=200){
            status=album_status?album_status:503;reason="Album edit aborted";message=album_message;goto done;
        }
        if(item->dir>=0){
            has_changes=1;
            for(unsigned j=0;j<i;j++){
                if(items[j].dir>=0&&items[j].original.st_ino==item->original.st_ino){
                    status=409;reason="Conflict";message="Album includes the same file twice\n";goto done;
                }
            }
        }
    }

    if(!has_changes){status=200;reason="OK";message="Album already up to date\n";goto done;}
    status=503;reason="Unavailable";message="Album edit rolled back\n";
    if(!mutation_admitted()||album_prepare_journal(items,paths,count)<0)goto done;
    journaled=1;
    if(fsync(rootfd)<0)goto rollback;
    for(unsigned i=0;i<count;i++){
        album_edit *item=&items[i];
        if(item->dir>=0){
            struct stat current;
            if(!mutation_admitted()||now_ms()>=until||
               fstatat(item->dir,item->name,&current,AT_SYMLINK_NOFOLLOW)<0||
               !ft_same(&current,&item->original))goto rollback;
            if(album_exchange(item->dir,item->temp,item->name)<0){
                if(errno==ENOSYS||errno==EOPNOTSUPP||errno==EINVAL){
                    status=501;reason="Not Implemented";message="Filesystem does not support transactional album edits\n";
                }
                goto rollback;
            }
        }
    }
    for(unsigned i=0;i<count;i++)
        if(items[i].dir>=0&&fsync(items[i].dir)<0)goto rollback;
    if(!mutation_admitted())goto rollback;

    if(renameat(rootfd,ALBUM_PENDING,rootfd,ALBUM_COMMITTED)<0)goto rollback;
    if(fsync(rootfd)<0||album_recover(ALBUM_COMMITTED,1)<0)cleanup_failed=1;
    status=200;reason="OK";message="Album saved\n";
    goto done;

rollback:
    if(album_recover(ALBUM_PENDING,0)<0)cleanup_failed=1;
done:
    for(unsigned i=0;i<staged;i++){
        album_edit *item=&items[i];
        if(item->dir<0)continue;
        if(!journaled&&unlinkat(item->dir,item->temp,0)<0)cleanup_failed=1;
        close(item->dir);
    }
    if(cleanup_failed){
        if(sd_write_test)sd_sync_failed=1;
        fprintf(stderr,"Album transaction needs recovery; stopping server\n");
        plain(client,503,"Unavailable","Album transaction needs recovery; check server log\n",until);
        stop=1;
    }else plain(client,status,reason,message,until);
    free(patch);free(items);free(body);
}
