/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included by the standalone preview after its guarded file helpers. */
#include <stdint.h>
#include "../../ui/release_tag_key.h"
#define FT_COMMENT_MAX (256u*1024u)
#define FT_META_MAX (32u*1024u*1024u)
#define FT_PATCH_MAX (64u*1024u)
#define FT_COUNT_MAX 4096u
#define FT_PATCH_COUNT 128u

static const char *const ft_keys[]={"TITLE","ARTIST","ALBUMARTIST","ALBUM","DATE","GENRE","TRACKNUMBER","TRACKTOTAL","DISCNUMBER","DISCTOTAL","RELEASETYPE","TOTALTRACKS","TOTALDISCS","COMMENT","COMPOSER","LYRICS","UNSYNCEDLYRICS","SYNCEDLYRICS"};
#define FT_KEYS (sizeof ft_keys/sizeof ft_keys[0])
typedef struct { off_t audio,last,comment,marker; unsigned comment_len,blocks; unsigned char lastflag; unsigned char *data; } ft_info;
typedef struct { const unsigned char *vendor; uint32_t vendor_n,count; size_t entries; } ft_view;
typedef struct { unsigned key; char *value; size_t n; } ft_edit;
static uint32_t ft_le(const unsigned char *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void ft_put(unsigned char *p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(i*8));}
static int ft_read(int fd,void *dst,size_t n,off_t off){
    unsigned char *p=dst;
    while(n){ssize_t k=pread(fd,p,n,off);if(k<0&&errno==EINTR)continue;if(k<=0)return -1;p+=k;n-=(size_t)k;off+=k;}
    return 0;
}
static int ft_view_parse(const unsigned char *p,size_t n,ft_view *v){
    if(n<8)return -1;
    v->vendor_n=ft_le(p);if(v->vendor_n>n-8)return -1;
    v->vendor=p+4;size_t at=4u+v->vendor_n;
    v->count=ft_le(p+at);at+=4;v->entries=at;
    if(v->count>FT_COUNT_MAX)return -1;
    for(uint32_t i=0;i<v->count;i++){if(n-at<4)return -1;uint32_t z=ft_le(p+at);at+=4;if(z>n-at)return -1;at+=z;}
    return at==n?0:-1;
}
static int ft_scan(int fd,off_t size,ft_info *f){
    memset(f,0,sizeof *f);f->comment=-1;
    unsigned char h[10];if(size<42||ft_read(fd,h,4,0)<0)return -1;
    if(memcmp(h,"fLaC",4)){
        if(memcmp(h,"ID3",3)||ft_read(fd,h,10,0)<0)return -1;
        unsigned v=h[3],flags=h[5];uint32_t z=0;
        if((v!=3&&v!=4)||h[4]==255||(flags&(v==3?0x1fu:0x0fu)))return -1;
        for(unsigned i=6;i<10;i++){if(h[i]&128)return -1;z=(z<<7)|h[i];}
        if(z>16u*1024u*1024u)return -1;
        f->marker=10+(off_t)z;
        if(v==4&&(flags&0x10)){
            unsigned char foot[10];
            if(ft_read(fd,foot,10,f->marker)<0||memcmp(foot,"3DI",3)||memcmp(foot+3,h+3,7))return -1;
            f->marker+=10;
        }
        if(f->marker>size-42||ft_read(fd,h,4,f->marker)<0||memcmp(h,"fLaC",4))return -1;
    }
    off_t at=f->marker+4;
    for(unsigned i=0;i<1024;i++){
        if(at<0||at>size-4||at-f->marker>FT_META_MAX||ft_read(fd,h,4,at)<0)return -1;
        unsigned type=h[0]&127u,z=((unsigned)h[1]<<16)|((unsigned)h[2]<<8)|h[3];
        if(type==127||(!i&&(type!=0||z!=34))||(i&&type==0)||z>(unsigned long long)(size-at-4)||at+4+z-f->marker>FT_META_MAX)return -1;
        if(type==4){if(f->comment>=0||z>FT_COMMENT_MAX)return -1;f->comment=at;f->comment_len=z;f->lastflag=h[0]&128u;}
        f->blocks=i+1;
        if(h[0]&128){f->last=at;f->audio=at+4+z;break;}
        at+=4+z;
    }
    if(!f->audio||f->audio>=size)return -1;
    if(f->comment>=0){
        f->data=malloc(f->comment_len?f->comment_len:1);ft_view v;
        if(!f->data||ft_read(fd,f->data,f->comment_len,f->comment+4)<0||ft_view_parse(f->data,f->comment_len,&v)<0){free(f->data);f->data=NULL;return -1;}
    }
    return 0;
}
static int ft_key(const unsigned char *p,size_t n){
    for(unsigned i=0;i<FT_KEYS;i++)if(strlen(ft_keys[i])==n&&!strncasecmp((const char*)p,ft_keys[i],n))return (int)i;
    return release_key((const char*)p,n)?10:-1;
}
static int ft_entry_key(const unsigned char *p,size_t n){
    const unsigned char *eq=memchr(p,'=',n);return eq?ft_key(p,(size_t)(eq-p)):-1;
}
/* Strict Unicode scalar validation; preserve unknown existing bytes without interpreting them. */
static int ft_utf8(const unsigned char *p,size_t n){
    for(size_t i=0;i<n;){
        unsigned a=p[i++],cp=a,more=0,min=0;
        if(!a)return 0;
        if(a<128){if(a<32&&a!=9&&a!=10&&a!=13)return 0;continue;}
        if(a>=0xc2&&a<=0xdf){cp=a&31;more=1;min=0x80;}
        else if(a>=0xe0&&a<=0xef){cp=a&15;more=2;min=0x800;}
        else if(a>=0xf0&&a<=0xf4){cp=a&7;more=3;min=0x10000;}
        else return 0;
        if(more>n-i)return 0;
        while(more--){unsigned b=p[i++];if((b&192)!=128)return 0;cp=(cp<<6)|(b&63);}
        if(cp<min||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff))return 0;
    }
    return 1;
}
static int ft_decode_value(char *p,size_t *len){
    char *out=p;
    for(char *s=p;*s;s++){
        unsigned char ch=(unsigned char)*s;
        if(ch=='%'){if(!s[1]||!s[2])return -1;int a=hexval((unsigned char)s[1]),b=hexval((unsigned char)s[2]);if(a<0||b<0)return -1;ch=(unsigned char)(a*16+b);s+=2;}
        else if(!unreserved(ch))return -1;
        if(!ch)return -1;
        *out++=(char)ch;
    }
    *out=0;*len=(size_t)(out-p);return ft_utf8((unsigned char*)p,*len)?0:-1;
}
static int ft_parse_patch(char *p,ft_edit *ed,unsigned *count,uint32_t *mask){
    *count=0;*mask=0;uint32_t cleared=0;
    while(*p){
        if(*count==FT_PATCH_COUNT)return -1;
        char *end=strchr(p,'\n');if(end)*end=0;
        char *tab=strchr(p,'\t');if(tab)*tab=0;
        int k=ft_key((unsigned char*)p,strlen(p));if(k<0)return -1;
        uint32_t bit=1u<<(unsigned)k;ft_edit *e=&ed[(*count)++];e->key=(unsigned)k;e->value=NULL;e->n=0;
        if(tab){
            e->value=tab+1;
            if((cleared&bit)||ft_decode_value(e->value,&e->n)<0||!e->n||e->n>16384)return -1;
        }else{if(*mask&bit)return -1;cleared|=bit;}
        *mask|=bit;if(!end)break;p=end+1;
    }
    return *count?0:-1;
}
static int ft_extension(const char *path){size_t n=strlen(path);return n>5&&!strcasecmp(path+n-5,".flac");}
/* Library views only need these fields, not lyrics or artwork. */
static int ft_summary_key(int k){return k>=0&&(k<=12||k==14);}
static void ft_get_to(int client,char *path,long long until,int summary,tag_sink *sink){
    if(!ft_extension(path)){tag_error(sink,client,415,"Unsupported Media Type","FLAC only\n",until);return;}
    int fd=open_path(path,0);struct stat st;ft_info f;
    if(fd<0||fstat(fd,&st)<0){if(fd>=0)close(fd);tag_error(sink,client,404,"Not Found","File unavailable\n",until);return;}
    if(ft_scan(fd,st.st_size,&f)<0){close(fd);tag_error(sink,client,422,"Unprocessable Content","Invalid or unsupported FLAC metadata\n",until);return;}
    uint64_t fingerprint=summary?ri_cover(fd):0;
    close(fd);
    if(!f.data){tag_reply(sink,client,200,"OK","text/plain; charset=utf-8","",0,until);return;}
    ft_view v;if(ft_view_parse(f.data,f.comment_len,&v)<0){free(f.data);tag_error(sink,client,422,"Unprocessable Content","Invalid tags\n",until);return;}
    size_t cap=(size_t)f.comment_len*4+64,used=0,at=v.entries;if(summary&&cap>65536)cap=65536;char *out=malloc(cap);
    if(!out){free(f.data);tag_error(sink,client,503,"Unavailable","Memory unavailable\n",until);return;}
    static const char hex[]="0123456789ABCDEF";
    for(uint32_t i=0;i<v.count;i++){
        unsigned z=ft_le(f.data+at);at+=4;const unsigned char *p=f.data+at;at+=z;int k=ft_entry_key(p,z);
        if(k<0||(summary&&!ft_summary_key(k)))continue;
        const unsigned char *val=memchr(p,'=',z)+1;size_t n=(size_t)(p+z-val);
        /* Refuse to present a lossy editable view of a known malformed field. */
        if(!ft_utf8(val,n)||n>16384){free(out);free(f.data);tag_error(sink,client,422,"Unprocessable Content","Unsupported existing tag value\n",until);return;}
        size_t kn=strlen(ft_keys[k]);if(used+kn+2+n*3>cap){free(out);free(f.data);tag_error(sink,client,503,"Unavailable","Tag view too large\n",until);return;}
        memcpy(out+used,ft_keys[k],kn);used+=kn;out[used++]='\t';
        for(size_t j=0;j<n;j++){unsigned char b=val[j];if(unreserved(b))out[used++]=(char)b;else{out[used++]='%';out[used++]=hex[b>>4];out[used++]=hex[b&15];}}
        out[used++]='\n';
    }
    if(fingerprint&&cap-used>=32)
        used+=(size_t)snprintf(out+used,cap-used,"COVERHASH\t%016llx\n",(unsigned long long)fingerprint);
    tag_reply(sink,client,200,"OK","text/plain; charset=utf-8",out,used,until);free(out);free(f.data);
}
static void ft_get(int client,char *path,long long until,int summary){ft_get_to(client,path,until,summary,NULL);}
static unsigned char *ft_build(const ft_info *f,const ft_edit *ed,unsigned count,uint32_t mask,size_t *length){
    static const unsigned char vendor[]="diskOSlogisch";
    ft_view v={vendor,sizeof vendor-1,0,0};
    if(f->data&&ft_view_parse(f->data,f->comment_len,&v)<0)return NULL;
    unsigned char *out=malloc(FT_COMMENT_MAX);if(!out)return NULL;
    ft_put(out,v.vendor_n);memcpy(out+4,v.vendor,v.vendor_n);
    size_t used=4u+v.vendor_n,count_at=used;used+=4;uint32_t entries=0;
    size_t at=v.entries;
    for(uint32_t i=0;i<v.count;i++){
        unsigned z=ft_le(f->data+at);const unsigned char *p=f->data+at+4;at+=4+z;
        int k=ft_entry_key(p,z);
        if(k>=0&&(mask&(1u<<(unsigned)k)))continue;
        if(used+4u+z>FT_COMMENT_MAX)goto fail;
        ft_put(out+used,z);memcpy(out+used+4,p,z);used+=4u+z;entries++;
    }
    for(unsigned i=0;i<count;i++){
        if(!ed[i].value)continue;
        const char *key=ft_keys[ed[i].key];size_t kn=strlen(key),z=kn+1+ed[i].n;
        if(used+4+z>FT_COMMENT_MAX||entries==FT_COUNT_MAX)goto fail;
        ft_put(out+used,(uint32_t)z);used+=4;memcpy(out+used,key,kn);used+=kn;out[used++]='=';
        memcpy(out+used,ed[i].value,ed[i].n);used+=ed[i].n;entries++;
    }
    ft_put(out+count_at,entries);*length=used;return out;
fail:
    free(out);return NULL;
}
static int ft_copy_range(int in,int out,off_t start,off_t end,long long until){
    char block[16384];
    while(start<end){if(stop||now_ms()>=until)return -1;size_t n=end-start>(off_t)sizeof block?sizeof block:(size_t)(end-start);
        if(ft_read(in,block,n,start)<0||write_all_file(out,block,n)<0)return -1;
        start+=(off_t)n;
    }return 0;
}
static int ft_same(const struct stat *a,const struct stat *b){
    return a->st_dev==b->st_dev&&a->st_ino==b->st_ino&&a->st_size==b->st_size&&a->st_nlink==b->st_nlink&&
      a->st_mtim.tv_sec==b->st_mtim.tv_sec&&a->st_mtim.tv_nsec==b->st_mtim.tv_nsec&&
      a->st_ctim.tv_sec==b->st_ctim.tv_sec&&a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static void ft_save(int client,char *path,char *patch,long long until){
    ft_edit edits[FT_PATCH_COUNT];unsigned count;uint32_t mask;
    if(!ft_extension(path)){plain(client,415,"Unsupported Media Type","FLAC only\n",until);return;}
    if(ft_parse_patch(patch,edits,&count,&mask)<0){plain(client,400,"Bad Request","Invalid tag patch\n",until);return;}
    const char *name;int dir=parent_for(path,&name),in=-1,out=-1,owns=0,committed=0;char temp[96];
    ft_info f={0};unsigned char *data=NULL;struct stat st,check;size_t len=0;
    if(dir<0){plain(client,404,"Not Found","File unavailable\n",until);goto done;}
    in=open_path(path,0);
    if(in<0||fstat(in,&st)<0||fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&st,&check)||!S_ISREG(check.st_mode)){
        plain(client,404,"Not Found","File unavailable\n",until);goto done;}
    if(ft_scan(in,st.st_size,&f)<0){plain(client,422,"Unprocessable Content","Invalid or unsupported FLAC metadata\n",until);goto done;}
    data=ft_build(&f,edits,count,mask,&len);
    if(!data||f.audio+(off_t)len-(f.comment>=0?(off_t)f.comment_len:-4)>FT_META_MAX||(f.comment<0&&f.blocks>=1024)){plain(client,422,"Unprocessable Content","Metadata exceeds safe limits\n",until);goto done;}
    /* Preserve old metadata blocks and audio byte for byte; only comment
     * header/body and the previous last-block flag (when inserting) change. */
    unsigned char h[4]={(unsigned char)(4|(f.comment>=0?f.lastflag:128)),(unsigned char)(len>>16),(unsigned char)(len>>8),(unsigned char)len};
    for(unsigned i=0;i<32;i++){
        snprintf(temp,sizeof temp,".diskos-tag-%ld-%u",(long)getpid(),++temp_sequence);
        out=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(out>=0||errno!=EEXIST)break;
    }
    if(out<0){mutation_error(client,errno,until);goto done;}
    owns=1;int ok;
    if(f.comment>=0){
        ok=ft_copy_range(in,out,0,f.comment,until)==0&&write_all_file(out,(char*)h,4)==0&&
           write_all_file(out,(char*)data,len)==0&&ft_copy_range(in,out,f.comment+4+f.comment_len,st.st_size,until)==0;
    }else{
        unsigned char flag;
        ok=ft_read(in,&flag,1,f.last)==0;
        flag=ok?(unsigned char)(flag&127):0;
        ok=ok&&ft_copy_range(in,out,0,f.last,until)==0&&write_all_file(out,(char*)&flag,1)==0&&
           ft_copy_range(in,out,f.last+1,f.audio,until)==0&&write_all_file(out,(char*)h,4)==0&&
           write_all_file(out,(char*)data,len)==0&&ft_copy_range(in,out,f.audio,st.st_size,until)==0;
    }
    if(ok&&fchmod(out,st.st_mode&0777)<0)ok=0;
    if(ok&&fsync(out)<0)ok=0;
    if(close(out)<0)ok=0;
    out=-1;
    if(!ok||!mutation_admitted()||now_ms()>=until){plain(client,503,"Unavailable","Tag edit not committed\n",until);goto done;}
    if(fstat(in,&check)<0||!ft_same(&st,&check)||fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&st,&check)){
        plain(client,409,"Conflict","Source changed; not replaced\n",until);goto done;}
    /* Exclusive disposable root required: stat + rename is not a CAS against
     * concurrent external writers. Atomic same-directory replacement only. */
    committed=publish_metadata(client,dir,temp,name,&st,until)==0;
done:
    if(out>=0)close(out);
    if(owns&&!committed&&unlinkat(dir,temp,0)<0)perror("remove incomplete tag edit");
    if(in>=0)close(in);
    if(dir>=0)close(dir);
    free(data);free(f.data);
}
static void ft_receive(int client,char *path,unsigned long long length,const char *initial,size_t have,long long until,void (*save)(int,char*,char*,long long)){
    if(!length||length>FT_PATCH_MAX){plain(client,400,"Bad Request","Invalid tag patch size\n",until);return;}
    char *body=malloc((size_t)length+1);if(!body){plain(client,503,"Unavailable","Memory unavailable\n",until);return;}
    memcpy(body,initial,have);size_t n=have;
    while(n<(size_t)length){
        if(!wait_fd(client,POLLIN,until)){free(body);return;}
        ssize_t k=recv(client,body+n,(size_t)length-n,MSG_DONTWAIT);
        if(k<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(k<=0){free(body);return;}
        n+=(size_t)k;
    }
    if(memchr(body,0,n)){free(body);plain(client,400,"Bad Request","Invalid patch\n",until);return;}
    body[n]=0;save(client,path,body,until);free(body);
}
