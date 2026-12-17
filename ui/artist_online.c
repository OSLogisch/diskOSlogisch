/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "artist_online.h"
#include "procrun.h"
#define JSMN_STATIC
#define JSMN_STRICT
#include "jsmn.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define AO_UA "diskOSlogisch/1.0 (github.com/OSLogisch/diskOSlogisch)"
#define AO_WGET "wget -qO- -T 8 --tries=1 --max-redirect=0 -U '" AO_UA "' '"
#define AO_TOKENS 768
typedef struct {const char *s;size_t n;jsmntok_t *t;int count;} ao_json;
static int next(const ao_json *j,int i){
    if(i<0||i>=j->count)return j->count;
    int end=j->t[i].end;for(i++;i<j->count&&j->t[i].start<end;i++){}
    return i;
}
static int field(const ao_json *j,int o,const char *key){
    if(o<0||o>=j->count||j->t[o].type!=JSMN_OBJECT)return -1;
    int found=-1;size_t len=strlen(key);
    for(int k=o+1;k<j->count&&j->t[k].start<j->t[o].end;k=next(j,k+1)){
        if(k+1>=j->count||j->t[k].type!=JSMN_STRING||j->t[k+1].end>j->t[o].end)return -1;
        if((size_t)(j->t[k].end-j->t[k].start)==len&&!memcmp(j->s+j->t[k].start,key,len)){
            if(found>=0)return -1;
            found=k+1;
        }
    }
    return found;
}
static int hex4(const char *s,unsigned *cp){
    *cp=0;
    for(int i=0;i<4;i++){
        unsigned char c=s[i];unsigned v;
        if(c>='0'&&c<='9')v=c-'0';else if(c>='a'&&c<='f')v=c-'a'+10;
        else if(c>='A'&&c<='F')v=c-'A'+10;else return 0;
        *cp=(*cp<<4)|v;
    }
    return 1;
}
static int string(const ao_json *j,int i,char *out,size_t cap){
    if(i<0||i>=j->count||j->t[i].type!=JSMN_STRING||j->t[i].start<0||
       j->t[i].end<j->t[i].start||(size_t)j->t[i].end>j->n)return 0;
    size_t w=0;const char *p=j->s+j->t[i].start,*end=j->s+j->t[i].end;
    while(p<end){
        unsigned c=(unsigned char)*p++;
        if(c=='\\'){
            if(p==end)return 0;
            c=(unsigned char)*p++;
            if(c=='u'){
                if(end-p<4||!hex4(p,&c))return 0;
                p+=4;
                if(c>=0xd800&&c<=0xdbff){
                    unsigned lo;if(end-p<6||p[0]!='\\'||p[1]!='u'||!hex4(p+2,&lo)||lo<0xdc00||lo>0xdfff)return 0;
                    c=0x10000+((c-0xd800)<<10)+(lo-0xdc00);p+=6;
                }else if(c>=0xdc00&&c<=0xdfff)return 0;
                if(c<32||c==127)return 0;
                unsigned char b[4];size_t n=1;
                if(c<128)b[0]=c;
                else if(c<2048){n=2;b[0]=192u|(c>>6);b[1]=128u|(c&63);}
                else if(c<65536){n=3;b[0]=224u|(c>>12);b[1]=128u|((c>>6)&63);b[2]=128u|(c&63);}
                else{n=4;b[0]=240u|(c>>18);b[1]=128u|((c>>12)&63);b[2]=128u|((c>>6)&63);b[3]=128u|(c&63);}
                if(w+n>=cap)return 0;
                memcpy(out+w,b,n);w+=n;continue;
            }
            if(c=='n'||c=='r'||c=='t')c=' ';
            else if(c!='"'&&c!='\\'&&c!='/')return 0;
        }
        if(c<32||c==127||w+1>=cap)return 0;
        out[w++]=(char)c;
    }
    out[w]=0;return w>0;
}
static int val(const ao_json *j,int o,const char *key,char *out,size_t cap){return string(j,field(j,o,key),out,cap);}
static int meta(const ao_json *j,int o,const char *key,char *out,size_t cap){return val(j,field(j,o,key),"value",out,cap);}
/* Metadata is HTML, never render HTML. Preserve author text while dropping
 * tag markup. The source link retained alongside it contains full attribution. */
static void plain(char *s){
    char *w=s;int tag=0;
    for(char *r=s;*r;r++){
        if(*r=='<'){tag=1;continue;}
        if(tag){if(*r=='>')tag=0;continue;}
        *w++=*r;
    }
    *w=0;
}
static int safe_url(const char *s,const char *prefix){
    size_t n=strlen(prefix);
    if(strncmp(s,prefix,n)||!s[n])return 0;
    for(const unsigned char *p=(const unsigned char*)s+n;*p;p++)
        if(!((*p>='A'&&*p<='Z')||(*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||strchr("/._-%~+,:()!@=&",*p)))return 0;
    return 1;
}
static int accepted_license(const ao_candidate *c){
    if(!strncmp(c->license,"CC BY ",6)||!strncmp(c->license,"CC BY-SA ",9)||!strcmp(c->license,"CC0"))
        return safe_url(c->license_url,"https://creativecommons.org/");
    return !strcmp(c->license,"Public domain")||!strcmp(c->license,"PDM");
}
int ao_parse(const char *s,size_t n,ao_candidate out[AO_RESULTS]){
    if(!s||!out||!n||n>=AO_JSON_CAP||memchr(s,0,n))return -1;
    jsmntok_t *t=calloc(AO_TOKENS,sizeof *t);if(!t)return -1;
    jsmn_parser p;jsmn_init(&p);ao_json j={s,n,t,jsmn_parse(&p,s,n,t,AO_TOKENS)};
    int count=-1;
    if(j.count<1||t[0].type!=JSMN_OBJECT||next(&j,0)!=j.count||field(&j,0,"error")>=0)goto done;
    int q=field(&j,0,"query"),pages=field(&j,q,"pages");
    if(q<0||pages<0||t[pages].type!=JSMN_ARRAY)goto done;
    count=0;
    for(int i=pages+1;i<j.count&&t[i].start<t[pages].end&&count<AO_RESULTS;i=next(&j,i)){
        ao_candidate c={0};int images=field(&j,i,"imageinfo");
        if(images<0||t[images].type!=JSMN_ARRAY||images+1>=j.count||t[images+1].start>=t[images].end)continue;
        int ii=images+1,m=field(&j,ii,"extmetadata");char mime[32];
        if(!val(&j,i,"title",c.title,sizeof c.title)||strncmp(c.title,"File:",5)||
           !val(&j,ii,"thumburl",c.url,sizeof c.url)||!safe_url(c.url,"https://upload.wikimedia.org/")||
           !val(&j,ii,"descriptionurl",c.source,sizeof c.source)||!safe_url(c.source,"https://commons.wikimedia.org/wiki/File:")||
           !val(&j,ii,"mime",mime,sizeof mime)||(strcmp(mime,"image/jpeg")&&strcmp(mime,"image/png"))||
           !meta(&j,m,"Artist",c.author,sizeof c.author)||
           !meta(&j,m,"LicenseShortName",c.license,sizeof c.license))continue;
        (void)meta(&j,m,"LicenseUrl",c.license_url,sizeof c.license_url);
        plain(c.author);plain(c.license);
        if(!c.author[0]||!accepted_license(&c))continue;
        out[count++]=c;
    }
done:
    free(t);return count;
}
int ao_name_valid(const char *s){
    if(!s||!*s||strlen(s)>180||!strcmp(s,".")||!strcmp(s,".."))return 0;
    size_t n=strlen(s);
    if(s[n-1]==' '||s[n-1]=='.')return 0;
    for(const unsigned char *p=(const unsigned char*)s;*p;p++)if(*p<32||*p==127||strchr("/\\:*?\"<>|",*p))return 0;
    size_t base=strcspn(s,".");
    if(base==3&&(!strncasecmp(s,"CON",3)||!strncasecmp(s,"PRN",3)||!strncasecmp(s,"AUX",3)||!strncasecmp(s,"NUL",3)))return 0;
    return !(base==4&&(!strncasecmp(s,"COM",3)||!strncasecmp(s,"LPT",3))&&s[3]>='1'&&s[3]<='9');
}
int ao_search_cmd(const char *artist,char *cmd,size_t cap){
    if(!artist||!*artist||strlen(artist)>255)return 0;
    char q[766];size_t w=0;const char *hex="0123456789ABCDEF";
    for(const unsigned char *p=(const unsigned char*)artist;*p;p++){
        unsigned c=*p;
        if(c<32||c==127||w+3>=sizeof q)return 0;
        if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.')q[w++]=c;
        else{q[w++]='%';q[w++]=hex[c>>4];q[w++]=hex[c&15];}
    }
    q[w]=0;
    int n=snprintf(cmd,cap,AO_WGET "https://commons.wikimedia.org/w/api.php?action=query&format=json&formatversion=2&generator=search&gsrnamespace=6&gsrlimit=5&gsrsearch=%s&prop=imageinfo&iiprop=url%%7Cmime%%7Cextmetadata&iiurlwidth=320&iiextmetadatafilter=Artist%%7CLicenseShortName%%7CLicenseUrl' 2>/dev/null",q);
    return n>0&&(size_t)n<cap;
}
int ao_image_cmd(const ao_candidate *c,char *cmd,size_t cap){
    if(!c||!safe_url(c->url,"https://upload.wikimedia.org/")||!accepted_license(c))return 0;
    int n=snprintf(cmd,cap,AO_WGET "%s' 2>/dev/null",c->url);
    return n>0&&(size_t)n<cap;
}
static int fetch(const char *cmd,char *out,int cap,int *n,atomic_uint *handle,const atomic_int *cancel){
    if(atomic_load(cancel))return 0;
    unsigned h=proc_start(cmd,15000,cap);if(!h)return 0;
    atomic_store(handle,h);
    if(atomic_load(cancel))proc_cancel(h);
    int rc=proc_wait_data(h,out,cap,n);atomic_store(handle,0);
    return rc==PROC_COMPLETE&&!atomic_load(cancel);
}
int ao_search(const char *artist,ao_candidate out[AO_RESULTS],atomic_uint *handle,const atomic_int *cancel){
    char cmd[1200];if(!ao_search_cmd(artist,cmd,sizeof cmd))return -1;
    char *body=malloc(AO_JSON_CAP);if(!body)return -1;
    int n=0,r=fetch(cmd,body,AO_JSON_CAP,&n,handle,cancel)?ao_parse(body,(size_t)n,out):-1;
    free(body);return r;
}
static int dimensions(unsigned w,unsigned h){return w>0&&h>0&&w<=2048&&h<=2048;}
static unsigned be16(const unsigned char *p){return (unsigned)p[0]*256+p[1];}
static uint32_t be32(const unsigned char *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static const char *image_ext(const unsigned char *data,size_t n){
    if(!data||n<64||n>=AO_IMAGE_CAP)return NULL;
    if(!memcmp(data,"\x89PNG\r\n\x1a\n",8)&&be32(data+8)==13&&!memcmp(data+12,"IHDR",4)&&
       dimensions(be32(data+16),be32(data+20))&&!memcmp(data+n-8,"IEND\xae\x42\x60\x82",8))return ".png";
    if(data[0]!=255||data[1]!=216||data[n-2]!=255||data[n-1]!=217)return NULL;
    size_t pos=2;
    while(pos+4<n){
        if(data[pos++]!=255)return NULL;
        while(pos<n&&data[pos]==255)pos++;
        if(pos>=n)return NULL;
        unsigned mark=data[pos++];
        if(mark==218||mark==217||mark==0||mark==1||(mark>=208&&mark<=215))return NULL;
        if(pos+2>n)return NULL;
        unsigned len=be16(data+pos);
        if(len<2||len>n-pos)return NULL;
        if((mark>=192&&mark<=195)||(mark>=197&&mark<=199)||(mark>=201&&mark<=203)||(mark>=205&&mark<=207)){
            if(len<8)return NULL;
            return dimensions(be16(data+pos+5),be16(data+pos+3))?".jpg":NULL;
        }
        pos+=len;
    }
    return NULL;
}
int ao_download(const ao_candidate *c,unsigned char **data,size_t *n,atomic_uint *handle,const atomic_int *cancel){
    *data=NULL;*n=0;char cmd[512];
    if(!ao_image_cmd(c,cmd,sizeof cmd))return 0;
    unsigned char *b=malloc(AO_IMAGE_CAP);if(!b)return 0;
    int got=0;
    if(!fetch(cmd,(char*)b,AO_IMAGE_CAP,&got,handle,cancel)||!image_ext(b,(size_t)got)){free(b);return 0;}
    *data=b;*n=(size_t)got;return 1;
}
static int child_dir(int parent,const char *name){
    if(mkdirat(parent,name,0755)&&errno!=EEXIST)return -1;
    return openat(parent,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
}
static int write_bytes(int fd,const void *buf,size_t n){
    const char *p=buf;
    while(n){
        ssize_t r=write(fd,p,n);
        if(r<0&&errno==EINTR)continue;
        if(r<=0)return 0;
        p+=r;n-=(size_t)r;
    }
    return 1;
}
static int write_all(int fd,const void *buf,size_t n){return write_bytes(fd,buf,n)&&fsync(fd)==0;}
int ao_store(const char *root,const char *artist,const ao_candidate *c,const unsigned char *data,size_t n){
    const char *ext=image_ext(data,n);
    if(!ext||!ao_name_valid(artist)||!c||!accepted_license(c)||!c->author[0]||
       !safe_url(c->source,"https://commons.wikimedia.org/wiki/File:"))return 0;
    int r=open(root,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC),d=-1,a=-1,ok=0;
    if(r<0)return 0;
    d=child_dir(r,".diskos");if(d<0)goto end;
    a=child_dir(d,"artists");if(a<0)goto end;
    char name[224],credit[224];struct stat st;
    const char *const suffix[]={".jpg",".jpeg",".png",".bmp",".credit.json",".credit.txt"};
    for(unsigned i=0;i<sizeof suffix/sizeof suffix[0];i++){
        snprintf(name,sizeof name,"%s%s",artist,suffix[i]);
        if(!fstatat(a,name,&st,AT_SYMLINK_NOFOLLOW)||errno!=ENOENT)goto end;
    }
    snprintf(name,sizeof name,"%s%s",artist,ext);
    snprintf(credit,sizeof credit,"%s.credit.txt",artist);
    char note[1200];int len=snprintf(note,sizeof note,"File: %s\nAuthor: %s\nLicense: %s\nLicense URL: %s\nSource: %s\n",c->title,c->author,c->license,c->license_url,c->source);
    if(len<=0||(size_t)len>=sizeof note)goto end;
    int fd=openat(a,credit,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644);
    if(fd<0)goto end;
    int wrote=write_all(fd,note,(size_t)len);if(close(fd))wrote=0;
    if(!wrote){unlinkat(a,credit,0);goto end;}
    fd=openat(a,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644);
    if(fd<0){unlinkat(a,credit,0);goto end;}
    wrote=write_all(fd,data,n);if(close(fd))wrote=0;
    if(!wrote){unlinkat(a,name,0);unlinkat(a,credit,0);goto end;}
    ok=1;
end:
    if(a>=0)close(a);
    if(d>=0)close(d);
    close(r);return ok;
}

static int managed_dir(const char *root,int create){
    int flags=O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC;
    int r=open(root,flags);
    if(r<0)return -1;
    int d=create?child_dir(r,".diskos"):openat(r,".diskos",flags);
    int err=errno;close(r);errno=err;
    if(d<0)return -1;
    int a=create?child_dir(d,"artists"):openat(d,"artists",flags);
    err=errno;close(d);errno=err;
    return a;
}
static void managed_name(char out[32],const char *artist){
    uint64_t hash=UINT64_C(14695981039346656037);
    for(const unsigned char *p=(const unsigned char*)artist;*p;p++)hash=(hash^*p)*UINT64_C(1099511628211);
    snprintf(out,32,".portrait-%016llx",(unsigned long long)hash);
}
static int read_exact(int fd,void *data,size_t n){
    unsigned char *out=data;
    while(n){
        ssize_t got=read(fd,out,n);
        if(got<0&&errno==EINTR)continue;
        if(got<=0)return 0;
        out+=got;n-=(size_t)got;
    }
    return 1;
}
/* The complete artist key is checked even when the filename hash matches. */
static int managed_header(int fd,const char *artist,size_t *bytes){
    struct stat st;unsigned char header[7];char name[256];
    size_t len=strlen(artist);
    if(fstat(fd,&st)<0||!S_ISREG(st.st_mode)||st.st_nlink!=1||
       !read_exact(fd,header,sizeof header)||memcmp(header,"DPA1",4)||header[4]!=len||
       !read_exact(fd,name,len)||memcmp(name,artist,len))return 0;
    unsigned note=be16(header+5);
    off_t left=st.st_size-(off_t)(sizeof header+len+note);
    if(note>1200||left<0||left>=AO_IMAGE_CAP||(note==0)!=(left==0)||lseek(fd,note,SEEK_CUR)<0)return 0;
    *bytes=(size_t)left;return 1;
}
int ao_managed_read(const char *root,const char *artist,unsigned char **data,size_t *n){
    *data=NULL;*n=0;
    if(!artist||!*artist||strlen(artist)>255)return 0;
    int dir=managed_dir(root,0);
    if(dir<0)return errno==ENOENT?0:-1;
    char file[32];managed_name(file,artist);
    int fd=openat(dir,file,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    int err=errno;close(dir);
    if(fd<0)return err==ENOENT?0:-1;
    size_t len=0;unsigned char *out=NULL;
    if(managed_header(fd,artist,&len)&&len){
        out=malloc(len);
        if(out&&(!read_exact(fd,out,len)||!image_ext(out,len))){free(out);out=NULL;}
    }
    close(fd);
    if(!out)return -1;
    *data=out;*n=len;return 1;
}
int ao_managed_store(const char *root,const char *artist,const ao_candidate *c,const unsigned char *data,size_t n){
    if(!artist||!*artist||strlen(artist)>255||(!n&&c))return 0;
    char note[1200];int len=0;
    if(n){
        if(!image_ext(data,n)||!c||!accepted_license(c)||!c->author[0]||
           !safe_url(c->source,"https://commons.wikimedia.org/wiki/File:"))return 0;
        len=snprintf(note,sizeof note,"File: %s\nAuthor: %s\nLicense: %s\nLicense URL: %s\nSource: %s\n",
                     c->title,c->author,c->license,c->license_url,c->source);
        if(len<=0||(size_t)len>=sizeof note)return 0;
    }
    unsigned char header[7]={'D','P','A','1',(unsigned char)strlen(artist),(unsigned char)(len>>8),(unsigned char)len};
    int dir=managed_dir(root,1);
    if(dir<0)return 0;
    char file[32];managed_name(file,artist);
    int prior=openat(dir,file,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC),fd=-1,ok=0;
    if(prior>=0){
        size_t bytes;
        int same=managed_header(prior,artist,&bytes);close(prior);
        if(!same)goto done;
    }else if(errno!=ENOENT)goto done;
    char tmp[64];
    for(unsigned i=0;i<32;i++){
        snprintf(tmp,sizeof tmp,"%s-%ld-%u.tmp",file,(long)getpid(),i);
        fd=openat(dir,tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644);
        if(fd>=0||errno!=EEXIST)break;
    }
    if(fd<0)goto done;
    /* A single fsync followed by rename leaves either complete record. */
    ok=write_bytes(fd,header,sizeof header)&&write_bytes(fd,artist,header[4])&&
       (!n||(write_bytes(fd,note,(size_t)len)&&write_bytes(fd,data,n)))&&fsync(fd)==0;
    if(close(fd)<0)ok=0;
    if(ok&&renameat(dir,tmp,dir,file)==0){
        if(fsync(dir)<0)ok=-1; /* committed, durability uncertain */
    }else{ok=0;unlinkat(dir,tmp,0);}
done:
    close(dir);return ok;
}
