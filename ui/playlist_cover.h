/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOSLOGISCH_PLAYLIST_COVER_H
#define DISKOSLOGISCH_PLAYLIST_COVER_H
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#define PLAYLIST_COVER_EXTS 3
/* Monotone playlist-lifetime UID is rename-stable and not a recycled PID.
 * Numeric filenames cannot escape the dedicated folder. */
static inline int playlist_cover_format(char *out,size_t cap,const char *folder,long long id,int ext){
    static const char *const suffix[]={"jpg","png","jpeg"};
    if(!out || !cap) return 0;
    out[0]=0;
    if(id<=0 || ext<0 || ext>=PLAYLIST_COVER_EXTS) return 0;
    size_t prefix=strlen(folder);
    if(prefix>=cap||cap-prefix<6)return 0;
    memcpy(out,folder,prefix);
    int n=snprintf(out+prefix,cap-prefix,"%lld.%s",id,suffix[ext]);
    if(n<0 || (size_t)n>=cap-prefix){ out[0]=0; return 0; }
    return 1;
}

static inline int playlist_cover_path(char *out,size_t cap,long long id,int ext){
    return playlist_cover_format(out,cap,"/tmp/sdcard/PlaylistCovers/",id,ext);
}

typedef struct {
    char name[32];
    struct stat file;
} playlist_cover_entry;

/* Only fixed UID filenames, in the same priority order as Cover Flow. */
static inline int playlist_cover_find_at(int dir,dev_t device,long long uid,playlist_cover_entry *entry){
    for(int ext=0;ext<PLAYLIST_COVER_EXTS;ext++){
        if(!playlist_cover_format(entry->name,sizeof entry->name,"",uid,ext))return -1;
        if(fstatat(dir,entry->name,&entry->file,AT_SYMLINK_NOFOLLOW)==0)
            return S_ISREG(entry->file.st_mode)&&entry->file.st_nlink==1&&entry->file.st_dev==device?1:-1;
        if(errno!=ENOENT)return -1;
    }
    return 0;
}

static inline int playlist_cover_same(const struct stat *a,const struct stat *b){
    return a->st_dev==b->st_dev&&a->st_ino==b->st_ino&&a->st_size==b->st_size&&
        a->st_mtim.tv_sec==b->st_mtim.tv_sec&&a->st_mtim.tv_nsec==b->st_mtim.tv_nsec&&
        a->st_ctim.tv_sec==b->st_ctim.tv_sec&&a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}

/* Call with a Local SD lease and a pinned directory. 0 refused, -1 removed
 * but directory sync failed, 1 durable removal. */
static inline int playlist_cover_remove_at(int dir,dev_t device,long long uid,
                                           const playlist_cover_entry *expected){
    playlist_cover_entry live;
    if(playlist_cover_find_at(dir,device,uid,&live)!=1||
       strcmp(live.name,expected->name)||!playlist_cover_same(&live.file,&expected->file)||
       unlinkat(dir,live.name,0))return 0;
    return fsync(dir)==0?1:-1;
}
/* Purge only exact, known retired UID names. Never follow a link and never
 * delete an unknown file discovered by scanning the cover directory. */
static inline int playlist_cover_purge_at(int dir,dev_t device,long long uid){
    struct stat st;char name[32];int changed=0;
    for(int ext=0;ext<PLAYLIST_COVER_EXTS;ext++){
        if(!playlist_cover_format(name,sizeof name,"",uid,ext))return 0;
        if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)<0){if(errno==ENOENT)continue;return 0;}
        if(!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_dev!=device)return 0;
    }
    for(int ext=0;ext<PLAYLIST_COVER_EXTS;ext++){
        if(!playlist_cover_format(name,sizeof name,"",uid,ext))return 0;
        if(unlinkat(dir,name,0)==0)changed=1;
        else if(errno!=ENOENT)return 0;
    }
    return !changed||fsync(dir)==0;
}
#endif
