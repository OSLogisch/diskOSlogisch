/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Standalone, read-only Server Mode proof. Not part of the firmware. */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LIMIT 8192
#define LIST_LIMIT 65536
static volatile sig_atomic_t stop;
static char token[33], authority[64];
static int rootfd;
static void stopped(int s) { (void)s; stop=1; }
static long long now_ms(void) {
    struct timespec ts;
    if(clock_gettime(CLOCK_MONOTONIC,&ts)<0) return -1;
    return (long long)ts.tv_sec*1000+ts.tv_nsec/1000000;
}
static int wait_fd(int fd, short event, long long until) {
    while(!stop) {
        long long n=now_ms(), left=until-n;
        if(n<0 || left<=0) return 0;
        struct pollfd p={fd,event,0};
        int r=poll(&p,1,left>1000?1000:(int)left);
        if(r>0) return (p.revents&event)!=0;
        if(r<0 && errno!=EINTR) return 0;
    }
    return 0;
}
static int send_all(int fd,const char *s,size_t n,long long until) {
    while(n && wait_fd(fd,POLLOUT,until)) {
        ssize_t k=send(fd,s,n,MSG_DONTWAIT);
        if(k<0 && (errno==EAGAIN || errno==EINTR)) continue;
        if(k<=0) return -1;
        s+=k; n-=(size_t)k;
    }
    return n?-1:0;
}
static void reply(int fd,int status,const char *reason,const char *type,
                  const char *body,size_t len,long long until) {
    char h[768];
    int n=snprintf(h,sizeof h,"HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
      "Connection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
      "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
      "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n\r\n",
      status,reason,type,len);
    if(n>0 && (size_t)n<sizeof h && send_all(fd,h,(size_t)n,until)==0)
        (void)send_all(fd,body,len,until);
}
static void plain(int fd,int status,const char *reason,const char *body,long long until) {
    reply(fd,status,reason,"text/plain; charset=utf-8",body,strlen(body),until);
}
static const char page[] =
"<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>diskOSlogisch Server Preview</title><style>"
":root{color-scheme:light dark;font:16px system-ui}body{max-width:42rem;margin:auto;padding:24px}h1{font-size:25px}"
"input,button{font:inherit;padding:12px;border-radius:10px;margin:5px 0;max-width:100%;box-sizing:border-box}input{width:100%}"
"pre{white-space:pre-wrap;overflow-wrap:anywhere;border:1px solid #8885;padding:12px;border-radius:10px}"
"</style><h1>diskOSlogisch</h1><p>Server Preview / Read-only</p>"
"<p>Enter the temporary access code shown on the server. Use a trusted private network only.</p>"
"<input id=code type=password autocomplete=off autocapitalize=none spellcheck=false aria-label='Access code'>"
"<button id=open>Open library</button> <button id=lock>Lock</button><pre id=out aria-live=polite>Locked</pre>"
"<script>const code=document.getElementById('code'),out=document.getElementById('out');let generation=0;"
"document.getElementById('open').onclick=async()=>{const g=++generation;out.textContent='Loading...';"
"try{const r=await fetch('/api/files',{headers:{Authorization:'Bearer '+code.value.trim()},cache:'no-store',redirect:'error'});"
"const t=await r.text();if(g===generation)out.textContent=r.ok?t:'Access failed ('+r.status+')';}"
"catch(e){if(g===generation)out.textContent='Connection failed';}};"
"document.getElementById('lock').onclick=()=>{generation++;code.value='';out.textContent='Locked';};"
"</script></html>";
static int equal_token(const char *v) {
    if(strlen(v)!=39 || strncmp(v,"Bearer ",7)) return 0;
    unsigned diff=0;
    for(size_t i=0;i<32;i++) diff|=(unsigned char)v[i+7]^(unsigned char)token[i];
    return diff==0;
}
static void list_root(int fd,long long until) {
    int d=openat(rootfd,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if(d<0){plain(fd,503,"Unavailable","Library unavailable\n",until);return;}
    DIR *dir=fdopendir(d);
    if(!dir){close(d);plain(fd,503,"Unavailable","Library unavailable\n",until);return;}
    char *out=malloc(LIST_LIMIT);
    if(!out){closedir(dir);plain(fd,503,"Unavailable","Memory unavailable\n",until);return;}
    size_t used=0; unsigned count=0; struct dirent *e;
    int truncated=0;
    while((e=readdir(dir))) {
        if(stop || now_ms()>=until || ++count>4096){truncated=1;break;}
        if(e->d_name[0]=='.') continue;
        struct stat st;
        if(fstatat(d,e->d_name,&st,AT_SYMLINK_NOFOLLOW)<0) continue;
        if(!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) continue;
        size_t n=strlen(e->d_name);
        if(used+n+16>=LIST_LIMIT){truncated=1;break;}
        const char *prefix=S_ISDIR(st.st_mode)?"[Folder] ":"[File]   ";
        memcpy(out+used,prefix,9);used+=9;
        for(size_t i=0;i<n;i++){unsigned char ch=(unsigned char)e->d_name[i];out[used++]=(ch<32 || ch==127)?'?':(char)ch;}
        out[used++]='\n';
    }
    closedir(dir);
    if(truncated){const char msg[]="... (listing limited)\n";if(used+sizeof msg<LIST_LIMIT){memcpy(out+used,msg,sizeof msg-1);used+=sizeof msg-1;}}
    if(!used){memcpy(out,"No visible files\n",17);used=17;}
    reply(fd,200,"OK","text/plain; charset=utf-8",out,used,until);
    free(out);
}
static void handle(int fd,long long end) {
    char buf[LIMIT+1];size_t n=0;char *endhdr=NULL;
    long long until=now_ms()+5000;if(until>end)until=end;
    while(n<LIMIT && wait_fd(fd,POLLIN,until)){
        ssize_t k=recv(fd,buf+n,LIMIT-n,MSG_DONTWAIT);
        if(k<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(k<=0)return;
        if(memchr(buf+n,0,(size_t)k))return;
        n+=(size_t)k;buf[n]=0;
        if((endhdr=strstr(buf,"\r\n\r\n")))break;
    }
    if(!endhdr){plain(fd,400,"Bad Request","Invalid request\n",until);return;}
    if(endhdr+4!=buf+n){plain(fd,400,"Bad Request","Unexpected body\n",until);return;}
    char *line=strstr(buf,"\r\n");
    if(!line)return;
    *line=0;
    char method[12],path[256],version[16],extra;
    if(sscanf(buf,"%11s %255s %15s %c",method,path,version,&extra)!=3 || strcmp(version,"HTTP/1.1")){
        plain(fd,400,"Bad Request","Invalid request\n",until);return;}
    int hosts=0,auths=0,hostok=0,authok=0;
    for(char *p=line+2;p<endhdr;){
        char *next=strstr(p,"\r\n");if(!next)return;*next=0;
        char *colon=strchr(p,':');if(!colon){plain(fd,400,"Bad Request","Invalid header\n",until);return;}
        *colon=0;char *v=colon+1;while(*v==' '||*v=='\t')v++;
        if(!strcasecmp(p,"Host")){hosts++;hostok=!strcmp(v,authority);}
        if(!strcasecmp(p,"Authorization")){auths++;authok=equal_token(v);}
        if(!strcasecmp(p,"Transfer-Encoding")||(!strcasecmp(p,"Content-Length")&&strcmp(v,"0"))){
            plain(fd,400,"Bad Request","Bodies unsupported\n",until);return;}
        p=next+2;
    }
    if(hosts!=1||!hostok||auths>1){plain(fd,400,"Bad Request","Invalid host or headers\n",until);return;}
    if(strcmp(method,"GET")){plain(fd,405,"Method Not Allowed","Read-only\n",until);return;}
    if(!strcmp(path,"/")){reply(fd,200,"OK","text/html; charset=utf-8",page,sizeof page-1,until);return;}
    if(auths!=1||!authok){plain(fd,401,"Unauthorized","Access code required\n",until);return;}
    if(!strcmp(path,"/api/files")){list_root(fd,until);return;}
    plain(fd,404,"Not Found","Not found\n",until);
}
static int random_token(void) {
    unsigned char bytes[16];int fd=open("/dev/urandom",O_RDONLY|O_CLOEXEC);
    if(fd<0)return -1;
    size_t n=0;while(n<sizeof bytes){ssize_t k=read(fd,bytes+n,sizeof bytes-n);if(k<0&&errno==EINTR)continue;if(k<=0){close(fd);return -1;}n+=(size_t)k;}
    close(fd);for(size_t i=0;i<sizeof bytes;i++)snprintf(token+i*2,3,"%02x",(unsigned)bytes[i]);return 0;
}
int main(int argc,char **argv) {
    if(argc!=4){fprintf(stderr,"usage: %s PRIVATE_IPV4 PORT TEST_MUSIC_DIRECTORY\n",argv[0]);return 2;}
    struct sockaddr_in addr={0};addr.sin_family=AF_INET;
    char *tail;errno=0;long port=strtol(argv[2],&tail,10);
    if(errno||*tail||port<1024||port>65535||inet_pton(AF_INET,argv[1],&addr.sin_addr)!=1)return 2;
    unsigned a=ntohl(addr.sin_addr.s_addr);
    if(!((a>>24)==10||(a>>24)==127||(a>>20)==0xac1||(a>>16)==0xc0a8)){fprintf(stderr,"Private IPv4 or loopback required\n");return 2;}
    addr.sin_port=htons((unsigned short)port);
    snprintf(authority,sizeof authority,"%s:%ld",argv[1],port);
    rootfd=open(argv[3],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(rootfd<0||random_token()<0){perror("initialization");if(rootfd>=0)close(rootfd);return 1;}
    int server=socket(AF_INET,SOCK_STREAM,0);
    if(server<0){perror("socket");close(rootfd);return 1;}
    int yes=1;(void)setsockopt(server,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
    if(bind(server,(struct sockaddr*)&addr,sizeof addr)<0||listen(server,4)<0){perror("listen");close(server);close(rootfd);return 1;}
    signal(SIGPIPE,SIG_IGN);signal(SIGINT,stopped);signal(SIGTERM,stopped);
    long long start=now_ms();if(start<0){close(server);close(rootfd);return 1;}
    long long end=start+15*60*1000LL;
    printf("URL http://%s/\nCODE %s\n",authority,token);fflush(stdout);
    while(!stop&&wait_fd(server,POLLIN,end)){
        int fd=accept(server,NULL,NULL);
        if(fd<0){if(errno==EINTR)continue;break;}
        handle(fd,end);close(fd);
    }
    close(server);close(rootfd);return 0;
}
