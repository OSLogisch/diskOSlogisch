/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_MANAGE_NAV_H
#define DISKOS_SERVER_MANAGE_NAV_H
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>
#ifndef SMN_BASE
#define SMN_BASE "/tmp/diskos-server-bundled"
#endif
#define SMN_REQUEST "manage-switch"
enum { SMN_FILES=1, SMN_NATIVE=2 };
typedef struct {int mode;unsigned playlists,tracks;} smn_view;
#define SMN_CODE_LEN 12
#define SMN_CODE_ALPHABET "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
static inline int smn_code_ok(const char *s){
    return s&&strlen(s)==SMN_CODE_LEN&&strspn(s,SMN_CODE_ALPHABET)==SMN_CODE_LEN;
}
static inline int smn_number(const char **s,unsigned *out){
    const char *p=*s;unsigned n=0;
    if(*p<'1'||*p>'9')return 0;
    do{unsigned d=(unsigned)(*p-'0');if(n>(UINT_MAX-d)/10)return 0;n=n*10+d;p++;}while(*p>='0'&&*p<='9');
    *s=p;*out=n;return 1;
}
static inline int smn_parse(const char *s,smn_view *v){
    smn_view next={0};if(!s)return 0;
    if(!strncmp(s,"files/",6)){next.mode=SMN_FILES;s+=6;}
    else if(!strncmp(s,"native/",7)){next.mode=SMN_NATIVE;s+=7;}
    else return 0;
    if(!smn_number(&s,&next.playlists)||*s++!='/'||!smn_number(&s,&next.tracks)||*s)return 0;
    if(next.mode==SMN_FILES&&(next.playlists!=1||next.tracks!=1))return 0;
    *v=next;return 1;
}
static inline int smn_format(char *buf,size_t size,const smn_view *v){
    int n=snprintf(buf,size,"%s/%u/%u",v->mode==SMN_NATIVE?"native":"files",v->playlists,v->tracks);
    return n>0&&(size_t)n<size?n:0;
}
static inline int smn_dir(void){
    int fd=open(SMN_BASE,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    struct stat st;struct statfs fs;
    if(fd>=0&&(fstat(fd,&st)<0||fstatfs(fd,&fs)<0||fs.f_type!=0x01021994L||st.st_uid!=geteuid()||(st.st_mode&0777)!=0700)){close(fd);fd=-1;}
    return fd;
}
/* Private tmpfs mailbox. The owner consumes it only after a clean child exit. */
static inline int smn_send(const smn_view *v){
    char b[64];int n=smn_format(b,sizeof b,v),dir=smn_dir();if(dir<0)return 0;
    int fd=n?openat(dir,SMN_REQUEST,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600):-1;
    int ok=fd>=0;
    if(ok){ssize_t written;do{written=write(fd,b,(size_t)n);}while(written<0&&errno==EINTR);
        ok=written==n;if(close(fd)<0)ok=0;if(!ok)(void)unlinkat(dir,SMN_REQUEST,0);}
    close(dir);return ok;
}
static inline int smn_take(smn_view *v){
    int dir=smn_dir();if(dir<0)return -1;
    int fd=openat(dir,SMN_REQUEST,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0){int absent=errno==ENOENT;close(dir);return absent?0:-1;}
    char b[64];struct stat st;ssize_t n=-1;
    int owned=fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_uid==geteuid()&&(st.st_mode&0777)==0600&&st.st_nlink==1;
    if(owned&&st.st_size>0&&st.st_size<(off_t)sizeof b){do{n=read(fd,b,sizeof b);}while(n<0&&errno==EINTR);}
    close(fd);
    int ok=n>0&&n<(ssize_t)sizeof b&&n==st.st_size&&!memchr(b,0,(size_t)n);
    if(ok){b[n]=0;ok=smn_parse(b,v);}
    if(!owned||unlinkat(dir,SMN_REQUEST,0)<0)ok=0;
    close(dir);return ok?1:-1;
}
#endif
