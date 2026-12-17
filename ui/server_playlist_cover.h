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
static inline int spl_cover_read_typed(int folder,dev_t device,const char *name,int kind,unsigned char **image,size_t *len){
    *image=NULL;*len=0;
    int fd=openat(folder,name,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return -1;
    struct stat st;int ok=0;unsigned char *p=NULL;
    if(fstat(fd,&st)<0||!S_ISREG(st.st_mode)||st.st_dev!=device||st.st_nlink!=1||st.st_size<=0||st.st_size>FC_MAX)goto done;
    size_t n=(size_t)st.st_size,at=0;p=malloc(n);if(!p)goto done;
    while(at<n){ssize_t r=read(fd,p+at,n-at);if(r<0&&errno==EINTR)continue;if(r<=0)goto done;at+=(size_t)r;}
    if(kind<1||kind>3||!fc_cover_valid(p,n,kind>1))goto done;
    *image=p;*len=n;p=NULL;ok=1;
done:free(p);close(fd);return ok?0:-1;
}
static inline int spl_cover_read_named(int folder,dev_t device,const char *name,unsigned char **image,size_t *len){
    return spl_cover_read_typed(folder,device,name,1,image,len);
}
static inline const char *spl_cover_ext(int kind){
    return kind==1?".png":kind==2?".jpg":kind==3?".jpeg":"";
}
static inline int spl_cover_read(int folder,dev_t device,unsigned char **image,size_t *len){
    return spl_cover_read_named(folder,device,"server-test.m3u8.png",image,len);
}
/* 0 absent, 1 PNG, 2 JPG, 3 JPEG, -1 ambiguous/invalid/unsafe. */
static inline int spl_cover_probe_typed(int card,dev_t device,long long uid,unsigned char **image,size_t *len){
    *image=NULL;*len=0;
    if(uid<=0)return -1;
    int dir=openat(card,"PlaylistCovers",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0)return errno==ENOENT?0:-1;
    struct stat st;int result=-1;char name[64];
    if(fstat(dir,&st)<0||st.st_dev!=device)goto done;
    int found=0;
    for(int k=1;k<=3;k++){
        snprintf(name,sizeof name,"%lld%s",uid,spl_cover_ext(k));
        if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)==0){if(found)goto done;found=k;}
        else if(errno!=ENOENT)goto done;
    }
    if(!found){result=0;goto done;}
    snprintf(name,sizeof name,"%lld%s",uid,spl_cover_ext(found));
    if(spl_cover_read_typed(dir,device,name,found,image,len)==0)result=found;
done:close(dir);return result;
}
/* Legacy PNG-only proof deliberately treats JPEG as occupied. */
static inline int spl_cover_probe(int card,dev_t device,long long uid,unsigned char **image,size_t *len){
    int k=spl_cover_probe_typed(card,device,uid,image,len);
    if(k>1){free(*image);*image=NULL;*len=0;return -1;}return k;
}
/* Run only AFTER confirmed Local ownership and a committed new playlist.
 * Never replace an existing UID cover, even after DB reset. A filesystem
 * failure cannot roll back the already committed playlist; report separately.
 * 1 published+synced, 0 refused/not published, -1 published but sync uncertain. */
static inline int spl_cover_publish_typed(int card,dev_t device,long long uid,int kind,const unsigned char *p,size_t len){
    if(uid<=0||kind<1||kind>3||!p||!fc_cover_valid(p,len,kind>1))return 0;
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
    snprintf(name,sizeof name,"%lld%s",uid,spl_cover_ext(kind));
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
    /* Link is an alternative no-replace publication on filesystems without
     * renameat2. FAT commonly lacks both: the checked absence plus exclusive
     * Local writer contract permits ordinary rename in that case. */
    int published=0;
#ifdef SYS_renameat2
    if(syscall(SYS_renameat2,dir,tmp,dir,name,1u)==0)published=1;
    else if(errno!=ENOSYS&&errno!=EINVAL&&errno!=EOPNOTSUPP)goto done;
#endif
    if(!published){
        if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT||
           renameat(dir,tmp,dir,name)<0)goto done;
    }
    owns=0;result=fsync(dir)==0&&(!made||fsync(card)==0)?1:-1;
done:
    if(fd>=0)close(fd);
    if(owns)(void)unlinkat(dir,tmp,0);
    close(dir);return result;
}

static inline int spl_cover_publish(int card,dev_t device,long long uid,const unsigned char *p,size_t len){
    return spl_cover_publish_typed(card,device,uid,1,p,len);
}

/* Only the Local owner may call this, with the exclusive writer contract. */
static inline int spl_cover_dir_matches_typed(int dir,dev_t device,long long uid,int kind,const unsigned char *old,size_t oldn){
    struct stat st;char name[64];
    if(uid<=0||kind<1||kind>3||fstat(dir,&st)<0||st.st_dev!=device)return 0;
    for(int k=1;k<=3;k++)if(k!=kind){
        snprintf(name,sizeof name,"%lld%s",uid,spl_cover_ext(k));
        if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT)return 0;
    }
    snprintf(name,sizeof name,"%lld%s",uid,spl_cover_ext(kind));
    unsigned char *live=NULL;size_t n=0;
    int same=spl_cover_read_typed(dir,device,name,kind,&live,&n)==0&&n==oldn&&old&&!memcmp(live,old,n);
    free(live);return same;
}
static inline int spl_cover_matches_typed(int card,dev_t device,long long uid,int kind,const unsigned char *old,size_t oldn){
    if(!oldn){
        unsigned char *p=NULL;size_t n=0;int state=spl_cover_probe(card,device,uid,&p,&n);free(p);return state==0;
    }
    int dir=openat(card,"PlaylistCovers",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0)return 0;
    int same=spl_cover_dir_matches_typed(dir,device,uid,kind,old,oldn);close(dir);return same;
}
/* 1 durable, 0 refused, -1 completed but sync uncertain. */
static inline int spl_cover_update_typed(int card,dev_t device,long long uid,int kind,const unsigned char *old,size_t oldn,const unsigned char *next,size_t nextn){
    if(kind<1||kind>3)return 0;
    if(!oldn)return nextn?spl_cover_publish_typed(card,device,uid,kind,next,nextn):0;
    if(!old||!fc_cover_valid(old,oldn,kind>1)||(nextn&&(!next||!fc_cover_valid(next,nextn,kind>1))))return 0;
    int dir=openat(card,"PlaylistCovers",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0)return 0;
    char name[64],tmp[96];int result=0,fd=-1,owns=0;
    snprintf(name,sizeof name,"%lld%s",uid,spl_cover_ext(kind));
    if(!spl_cover_dir_matches_typed(dir,device,uid,kind,old,oldn))goto done;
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
    if(!spl_cover_dir_matches_typed(dir,device,uid,kind,old,oldn))goto done;
    if(renameat(dir,tmp,dir,name)<0)goto done;
    owns=0;result=fsync(dir)==0?1:-1;
done:
    if(fd>=0)close(fd);
    if(owns)(void)unlinkat(dir,tmp,0);
    close(dir);return result;
}
/* On-device picker: validate by magic, not the user-supplied source name.
 * If a cross-format rename was interrupted, recover the valid image under
 * its old suffix on the next selection rather than losing it. */
static inline int spl_cover_pick_install(int card,dev_t device,long long uid,const unsigned char *next,size_t nextn){
    int kind=fc_cover_valid(next,nextn,0)?1:fc_cover_valid(next,nextn,1)?2:0;
    if(!kind||uid<=0)return 0;
    int dir=openat(card,"PlaylistCovers",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0)return errno==ENOENT?spl_cover_publish_typed(card,device,uid,kind,next,nextn):0;
    struct stat st,old;
    char name[64],target[64],tmp[96];int existing=0,fd=-1,owns=0,result=0;
    if(fstat(dir,&st)<0||st.st_dev!=device)goto done;
    for(int k=1;k<=3;k++){
        snprintf(target,sizeof target,"%lld%s",uid,spl_cover_ext(k));
        if(fstatat(dir,target,&st,AT_SYMLINK_NOFOLLOW)==0){
            if(existing||!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_dev!=device)goto done;
            existing=k;old=st;strcpy(name,target);
        }else if(errno!=ENOENT)goto done;
    }
    if(!existing){close(dir);return spl_cover_publish_typed(card,device,uid,kind,next,nextn);}
    if(kind==2&&existing==3)kind=3;
    snprintf(target,sizeof target,"%lld%s",uid,spl_cover_ext(kind));
    for(unsigned i=0;i<32;i++){
        snprintf(tmp,sizeof tmp,".diskos-playlist-pick-%ld-%u",(long)getpid(),i);
        fd=openat(dir,tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd>=0||errno!=EEXIST)break;
    }
    if(fd<0)goto done;
    owns=1;size_t at=0;
    while(at<nextn){ssize_t n=write(fd,next+at,nextn-at);if(n<0&&errno==EINTR)continue;if(n<=0)goto done;at+=(size_t)n;}
    if(fsync(fd)<0)goto done;
    if(close(fd)<0){fd=-1;goto done;}fd=-1;
    if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)<0||st.st_dev!=old.st_dev||
       st.st_ino!=old.st_ino||st.st_size!=old.st_size||st.st_nlink!=1||
       st.st_mtim.tv_sec!=old.st_mtim.tv_sec||st.st_mtim.tv_nsec!=old.st_mtim.tv_nsec)goto done;
    if(kind!=existing&&(fstatat(dir,target,&st,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT))goto done;
    if(renameat(dir,tmp,dir,name)<0)goto done;
    owns=0;
    if(kind!=existing&&renameat(dir,name,dir,target)<0){result=-1;goto done;}
    result=fsync(dir)==0?1:-1;
done:
    if(fd>=0)close(fd);
    if(owns)(void)unlinkat(dir,tmp,0);
    close(dir);return result;
}
static inline int spl_cover_matches(int card,dev_t device,long long uid,const unsigned char *old,size_t oldn){
    return spl_cover_matches_typed(card,device,uid,1,old,oldn);
}
static inline int spl_cover_update(int card,dev_t device,long long uid,const unsigned char *old,size_t oldn,const unsigned char *next,size_t nextn){
    return spl_cover_update_typed(card,device,uid,1,old,oldn,next,nextn);
}
#endif
