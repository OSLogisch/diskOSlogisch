/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_PLAYLIST_COVER_H
#define DISKOS_SERVER_PLAYLIST_COVER_H
#include "server_png.h"
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
/* Fixed sibling file only; no symlink or unbounded decode. */
static inline int spl_cover_read_named(int folder,dev_t device,const char *name,unsigned char **image,size_t *len){
    *image=NULL;*len=0;
    int fd=openat(folder,name,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return -1;
    struct stat st;int ok=0;unsigned char *p=NULL;
    if(fstat(fd,&st)<0||!S_ISREG(st.st_mode)||st.st_dev!=device||st.st_nlink!=1||st.st_size<=0||st.st_size>FC_MAX)goto done;
    size_t n=(size_t)st.st_size,at=0;p=malloc(n);if(!p)goto done;
    while(at<n){ssize_t r=read(fd,p+at,n-at);if(r<0&&errno==EINTR)continue;if(r<=0)goto done;at+=(size_t)r;}
    uint32_t w,h,d;if(fc_png(p,n,&w,&h,&d)<0)goto done;
    *image=p;*len=n;p=NULL;ok=1;
done:free(p);close(fd);return ok?0:-1;
}
static inline int spl_cover_read(int folder,dev_t device,unsigned char **image,size_t *len){
    return spl_cover_read_named(folder,device,"server-test.m3u8.png",image,len);
}
/* 0 confirmed absent, 1 valid PNG preview, -1 existing/unsafe/unknown.
 * A JPEG or ambiguous set is deliberately locked, never treated as absent. */
static inline int spl_cover_probe(int card,dev_t device,long long uid,unsigned char **image,size_t *len){
    *image=NULL;*len=0;
    if(uid<=0)return -1;
    int dir=openat(card,"PlaylistCovers",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0)return errno==ENOENT?0:-1;
    struct stat st;int result=-1;char name[64];
    if(fstat(dir,&st)<0||st.st_dev!=device)goto done;
    const char *ext[]={".jpg",".jpeg"};
    for(unsigned i=0;i<2;i++){
        snprintf(name,sizeof name,"%lld%s",uid,ext[i]);
        if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT)goto done;
    }
    snprintf(name,sizeof name,"%lld.png",uid);
    if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)<0){if(errno==ENOENT)result=0;goto done;}
    if(spl_cover_read_named(dir,device,name,image,len)==0)result=1;
done:close(dir);return result;
}
/* Run only AFTER confirmed Local ownership and a committed new playlist.
 * Never replace an existing UID cover, even after DB reset. A filesystem
 * failure cannot roll back the already committed playlist; report separately.
 * 1 published+synced, 0 refused/not published, -1 published but sync uncertain. */
static inline int spl_cover_publish(int card,dev_t device,long long uid,const unsigned char *p,size_t len){
    uint32_t w,h,d;
    if(uid<=0||!p||fc_png(p,len,&w,&h,&d)<0)return 0;
    int made=mkdirat(card,"PlaylistCovers",0700)==0;
    if(!made&&errno!=EEXIST)return 0;
    int dir=openat(card,"PlaylistCovers",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0)return 0;
    int result=0,fd=-1,owns=0;char name[64],tmp[96];struct stat st;
    if(fstat(dir,&st)<0||st.st_dev!=device)goto done;
    const char *ext[]={".jpg",".jpeg",".png"};
    for(unsigned i=0;i<3;i++){
        snprintf(name,sizeof name,"%lld%s",uid,ext[i]);
        if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT)goto done;
    }
    snprintf(name,sizeof name,"%lld.png",uid);
    for(unsigned i=0;i<32;i++){
        snprintf(tmp,sizeof tmp,".diskos-playlist-cover-%ld-%u",(long)getpid(),i);
        fd=openat(dir,tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd>=0||errno!=EEXIST)break;
    }
    if(fd<0)goto done;
    owns=1;size_t at=0;
    while(at<len){ssize_t n=write(fd,p+at,len-at);if(n<0&&errno==EINTR)continue;if(n<=0)goto done;at+=(size_t)n;}
    if(fsync(fd)<0)goto done;
    if(close(fd)<0){fd=-1;goto done;}fd=-1;
#ifdef SYS_renameat2
    if(syscall(SYS_renameat2,dir,tmp,dir,name,1u)<0)goto done;
    owns=0;result=fsync(dir)==0&&(!made||fsync(card)==0)?1:-1;
#endif
done:
    if(fd>=0)close(fd);
    if(owns)(void)unlinkat(dir,tmp,0);
    close(dir);return result;
}

/* Only the Local owner may call this, with the exclusive writer contract. */
static inline int spl_cover_dir_matches(int dir,dev_t device,long long uid,const unsigned char *old,size_t oldn){
    struct stat st;char name[64];
    if(uid<=0||fstat(dir,&st)<0||st.st_dev!=device)return 0;
    const char *ext[]={".jpg",".jpeg"};
    for(unsigned i=0;i<2;i++){
        snprintf(name,sizeof name,"%lld%s",uid,ext[i]);
        if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT)return 0;
    }
    snprintf(name,sizeof name,"%lld.png",uid);
    unsigned char *live=NULL;size_t n=0;
    int same=spl_cover_read_named(dir,device,name,&live,&n)==0&&n==oldn&&old&&!memcmp(live,old,n);
    free(live);return same;
}
static inline int spl_cover_matches(int card,dev_t device,long long uid,const unsigned char *old,size_t oldn){
    if(!oldn){
        unsigned char *p=NULL;size_t n=0;int state=spl_cover_probe(card,device,uid,&p,&n);free(p);return state==0;
    }
    int dir=openat(card,"PlaylistCovers",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0)return 0;
    int same=spl_cover_dir_matches(dir,device,uid,old,oldn);close(dir);return same;
}
/* 1 durable, 0 refused, -1 completed but sync uncertain. */
static inline int spl_cover_update(int card,dev_t device,long long uid,const unsigned char *old,size_t oldn,const unsigned char *next,size_t nextn){
    uint32_t w,h,d;
    if(!oldn)return nextn?spl_cover_publish(card,device,uid,next,nextn):0;
    if(!old||fc_png(old,oldn,&w,&h,&d)<0||(nextn&&(!next||fc_png(next,nextn,&w,&h,&d)<0)))return 0;
    int dir=openat(card,"PlaylistCovers",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0)return 0;
    char name[64],tmp[96];int result=0,fd=-1,owns=0;
    snprintf(name,sizeof name,"%lld.png",uid);
    if(!spl_cover_dir_matches(dir,device,uid,old,oldn))goto done;
    if(!nextn){
        if(unlinkat(dir,name,0)==0)result=fsync(dir)==0?1:-1;
        goto done;
    }
    for(unsigned i=0;i<32;i++){
        snprintf(tmp,sizeof tmp,".diskos-playlist-replace-%ld-%u",(long)getpid(),i);
        fd=openat(dir,tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd>=0||errno!=EEXIST)break;
    }
    if(fd<0)goto done;
    owns=1;size_t at=0;
    while(at<nextn){ssize_t n=write(fd,next+at,nextn-at);if(n<0&&errno==EINTR)continue;if(n<=0)goto done;at+=(size_t)n;}
    if(fsync(fd)<0)goto done;
    if(close(fd)<0){fd=-1;goto done;}fd=-1;
    if(!spl_cover_dir_matches(dir,device,uid,old,oldn))goto done;
    if(renameat(dir,tmp,dir,name)<0)goto done;
    owns=0;result=fsync(dir)==0?1:-1;
done:
    if(fd>=0)close(fd);
    if(owns)(void)unlinkat(dir,tmp,0);
    close(dir);return result;
}
#endif
