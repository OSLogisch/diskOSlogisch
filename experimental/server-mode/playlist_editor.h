/* SPDX-License-Identifier: GPL-3.0-or-later */
#define PL_FILE_MAX (1024u*1024u)
#include "../../ui/server_preview_limits.h"
#define PL_NATIVE_MAX SP_NATIVE_TRACKS
#define PL_NATIVE_BYTES SP_NATIVE_DRAFT_BYTES
static int pl_name(const char *path){
    size_t n=strlen(path);
    if(n<6||n>105||strcmp(path+n-5,".m3u8")||path[0]=='.'||strpbrk(path,"/\\:*?\"<>|"))return 0;
    return path[0]!=' '&&path[n-6]!=' ';
}
static int pl_native_marker(const char *slot,const char *suffix){
    char marker[128];int n=snprintf(marker,sizeof marker,"%s%s",slot,suffix);
    if(n<0||(size_t)n>=sizeof marker)return 0;
    int fd=open_path(marker,0);if(fd<0)return 0;
    struct stat st;int ok=fstat(fd,&st)==0&&st.st_size==0;close(fd);return ok;
}
/* Only canonical root-level drafts produced by this UI. No comments or
 * arbitrary absolute paths are silently discarded during an update. */
static int pl_valid(const char *path,const unsigned char *data,size_t n){
    if(!pl_name(path)||!n||n>(native_test?PL_NATIVE_BYTES:PL_FILE_MAX)||!ft_utf8(data,n)||data[n-1]!='\n')return 0;
    const char *p=(const char*)data,*end=p+n;
    const char *line=memchr(p,'\n',end-p);
    if(!line||line-p!=7||memcmp(p,"#EXTM3U",7))return 0;
    p=line+1;line=memchr(p,'\n',end-p);size_t name=strlen(path)-5;
    if(!line)return 0;
    size_t prefix=10;
    if(native_test&&line-p==17&&!memcmp(p,"#NEW:New playlist",17))return line+1==end&&pl_native_marker(path,".allow-new");
    if(native_test&&line-p>8&&!memcmp(p,"#DELETE:",8)&&pl_native_marker(path,".allow-delete"))prefix=8;
    else if(line-p<11||memcmp(p,"#PLAYLIST:",10))return 0;
    if(native_test){
        size_t nn=(size_t)(line-p-prefix);const char *v=p+prefix;
        if(nn>100||v[0]=='.'||v[0]==' '||v[nn-1]==' ')return 0;
        for(size_t j=0;j<nn;j++)if(!safe_byte((unsigned char)v[j])||strchr("/:*?\"<>|",v[j]))return 0;
    }else if((size_t)(line-p)!=10+name||memcmp(p+10,path,name))return 0;
    p=line+1;unsigned count=0;
    /* Track uniqueness is also enforced server-side without allocating paths. */
    const char *starts[1024];size_t lengths[1024];
    while(p<end){
        line=memchr(p,'\n',end-p);if(!line||line==p||count>=(native_test?PL_NATIVE_MAX:1024u)||*p=='#')return 0;
        const char *q=p;if(line-q>=2&&!memcmp(q,"./",2))q+=2;
        size_t z=(size_t)(line-q);
        if(!z||z>450)return 0;
        char track[PATH_LIMIT+1];memcpy(track,q,z);track[z]=0;
        if(!ft_extension(track)&&!mp_ext(track))return 0;
        for(const char *v=q;v<line;){
            const char *slash=memchr(v,'/',line-v);const char *last=slash?slash:line;
            if(v==last||last-v>255||*v=='.')return 0;
            for(const char *x=v;x<last;x++)if(!safe_byte((unsigned char)*x))return 0;
            if(!slash)break;
            v=slash+1;if(v==line)return 0;
        }
        for(unsigned i=0;i<count;i++)if(lengths[i]==z&&!memcmp(starts[i],q,z))return 0;
        starts[count]=q;lengths[count++]=z;p=line+1;
    }
    return native_test||count>0;
}
static void pl_get(int client,char *path,long long until,int art){
    if(!pl_name(path)){plain(client,400,"Bad Request","Root M3U8 only\n",until);return;}
    int jpeg=art&&native_test&&pl_native_marker(path,".jpeg-art");
    char target[110];size_t pn=strlen(path);memcpy(target,path,pn);
    memcpy(target+pn,art?(jpeg?".jpg":".png"):"",art?5:1);
    int fd=open_path(target,0);struct stat st;unsigned char *data=NULL;
    if(fd<0){
        struct stat s;int absent=fstatat(rootfd,target,&s,AT_SYMLINK_NOFOLLOW)<0&&errno==ENOENT;
        plain(client,absent?404:422,absent?"Not Found":"Unprocessable Content",absent?"Playlist or cover absent\n":"Unsafe or unavailable file\n",until);return;
    }
    if(fstat(fd,&st)<0||st.st_size<=0||st.st_size>(art?FC_MAX:(native_test?PL_NATIVE_BYTES:PL_FILE_MAX)))goto invalid;
    size_t n=(size_t)st.st_size;data=malloc(n);
    if(!data){plain(client,503,"Unavailable","Memory unavailable\n",until);goto done;}
    if(ft_read(fd,data,n,0)<0)goto invalid;
    if(art){if(!fc_cover_valid(data,n,jpeg))goto invalid;}
    else if(!pl_valid(path,data,n))goto invalid;
    reply(client,200,"OK",art?(jpeg?"image/jpeg":"image/png"):"text/plain; charset=utf-8",(const char*)data,n,until);goto done;
invalid:plain(client,422,"Unprocessable Content","Unsupported playlist or artwork\n",until);
done:free(data);close(fd);
}
/* Body: ASCII old byte length, newline, exact old file bytes, new bytes.
 * Exclusive test root as with metadata writers; compare content before staged
 * publication and check inode/stat again immediately before rename. */
static void pl_save(int client,char *path,unsigned long long len,const char *initial,size_t have,long long until){
    if(!pl_name(path)||!len||len>2u*(native_test?PL_NATIVE_BYTES:PL_FILE_MAX)+16){plain(client,400,"Bad Request","Invalid playlist update\n",until);return;}
    unsigned char *body=malloc((size_t)len),*prior=NULL;int in=-1,out=-1,dir=-1,owns=0;char temp[96];struct stat old,check;
    if(!body){plain(client,503,"Unavailable","Memory unavailable\n",until);return;}
    memcpy(body,initial,have);size_t n=have;
    while(n<(size_t)len){
        if(!wait_fd(client,POLLIN,until))goto done;
        ssize_t k=recv(client,body+n,(size_t)len-n,MSG_DONTWAIT);
        if(k<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(k<=0)goto done;
        n+=(size_t)k;
    }
    size_t i=0,z=0;while(i<n&&i<8&&body[i]>='0'&&body[i]<='9'){z=z*10+body[i++]-'0';}
    if(!i||i>=n||body[i++]!='\n'||!z||z>PL_FILE_MAX||z>=n-i||!pl_valid(path,body+i,z)||!pl_valid(path,body+i+z,n-i-z)){plain(client,400,"Bad Request","Invalid canonical playlist update\n",until);goto done;}
    const unsigned char *next=body+i+z;size_t next_n=n-i-z;
    in=open_path(path,0);dir=open_path("",1);
    if(in<0||dir<0||fstat(in,&old)<0||old.st_size!=(off_t)z){plain(client,409,"Conflict","Playlist changed or missing\n",until);goto done;}
    prior=malloc(z);if(!prior){plain(client,503,"Unavailable","Memory unavailable\n",until);goto done;}
    if(ft_read(in,prior,z,0)<0||memcmp(prior,body+i,z)){plain(client,409,"Conflict","Playlist changed; reopen\n",until);goto done;}
    /* Reject updates containing absent or unsafe song paths. */
    const char *q=(const char*)next,*end=q+next_n;
    q=memchr(q,'\n',end-q);q++;q=memchr(q,'\n',end-q);q++;
    while(!native_test&&q<end){
        const char *line=memchr(q,'\n',end-q);const char *start=q;
        if(line-q>=2&&!memcmp(q,"./",2))start+=2;
        char song[PATH_LIMIT+1];size_t size=(size_t)(line-start);memcpy(song,start,size);song[size]=0;
        int fd=open_path(song,0);if(fd<0){plain(client,409,"Conflict","Song missing or unavailable\n",until);goto done;}close(fd);q=line+1;
    }
    if(!mutation_admitted()||now_ms()>=until)goto done;
    for(unsigned k=0;k<32;k++){
        snprintf(temp,sizeof temp,".diskos-playlist-%ld-%u",(long)getpid(),++temp_sequence);
        out=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(out>=0||errno!=EEXIST)break;
    }
    if(out<0){mutation_error(client,errno,until);goto done;}owns=1;
    int ok=write_all_file(out,(const char*)next,next_n)==0&&fchmod(out,old.st_mode&0777)==0&&fsync(out)==0;
    if(close(out)<0)ok=0;
    out=-1;
    if(!ok||!mutation_admitted()||now_ms()>=until){plain(client,503,"Unavailable","Update not committed\n",until);goto done;}
    if(fstat(in,&check)<0||!ft_same(&old,&check)||fstatat(dir,path,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&old,&check)){plain(client,409,"Conflict","Playlist changed; reopen\n",until);goto done;}
    if(renameat(dir,temp,dir,path)<0){mutation_error(client,errno,until);goto done;}
    owns=0;
    if(native_test){
        if(fsync(dir)<0){native_sync_failed=1;plain(client,503,"Unavailable","RAM update uncertain; session will not apply\n",until);}
        else{session_dirty=1;plain(client,200,"OK","Done\n",until);}
    }else synced_result(client,dir,-1,until);
done:
    if(out>=0)close(out);
    if(owns)(void)unlinkat(dir,temp,0);
    if(in>=0)close(in);
    if(dir>=0)close(dir);
    free(prior);free(body);
}

/* Cover update: playlist length LF, old PNG length LF, playlist bytes,
 * old PNG bytes, new PNG bytes. Zero old length means absent; zero new
 * length means removal. The exclusive test-root contract still applies. */
static int pl_length(const unsigned char *body,size_t n,size_t *at,size_t *out){
    size_t start=*at,z=0;
    while(*at<n&&*at-start<8&&body[*at]>='0'&&body[*at]<='9')z=z*10+body[(*at)++]-'0';
    if(*at==start||*at>=n||body[(*at)++]!='\n')return 0;
    *out=z;return 1;
}
static int pl_same_bytes(int fd,const unsigned char *expected,size_t n,struct stat *st){
    if(fstat(fd,st)<0||st->st_size!=(off_t)n)return 0;
    unsigned char buf[4096];size_t at=0;
    while(at<n){
        size_t k=n-at<sizeof buf?n-at:sizeof buf;
        if(ft_read(fd,buf,k,at)<0||memcmp(buf,expected+at,k))return 0;
        at+=k;
    }
    return 1;
}
static int pl_still(int dir,const char *name,int fd,const struct stat *old){
    struct stat a,b;
    return fstat(fd,&a)==0&&ft_same(old,&a)&&fstatat(dir,name,&b,AT_SYMLINK_NOFOLLOW)==0&&ft_same(old,&b);
}
/* Marker is created only by the native owner for a confirmed missing UID. */
static int pl_native_art_allowed(const char *slot){
    char marker[128];int n=snprintf(marker,sizeof marker,"%s.allow-art",slot);
    if(n<0||(size_t)n>=sizeof marker)return 0;
    int fd=open_path(marker,0);if(fd<0)return 0;
    struct stat st;int ok=fstat(fd,&st)==0&&st.st_size==0;close(fd);return ok;
}
static void pl_art_result(int client,int dir,long long until){
    if(!native_test){synced_result(client,dir,-1,until);return;}
    if(fsync(dir)<0){native_sync_failed=1;plain(client,503,"Unavailable","RAM cover update uncertain; session will not apply\n",until);}
    else{session_dirty=1;plain(client,200,"OK","Done\n",until);}
}
static void pl_art_save(int client,char *path,unsigned long long len,const char *initial,size_t have,long long until){
    if(!pl_name(path)||!len||len>PL_FILE_MAX+2u*FC_MAX+32){plain(client,400,"Bad Request","Invalid artwork update\n",until);return;}
    unsigned char *body=malloc((size_t)len);
    int dir=-1,playlist=-1,in=-1,out=-1,owns=0;
    char target[110],temp[96];struct stat plst,old,check;
    if(!body){plain(client,503,"Unavailable","Memory unavailable\n",until);return;}
    memcpy(body,initial,have);size_t n=have;
    while(n<(size_t)len){
        if(!wait_fd(client,POLLIN,until))goto done;
        ssize_t k=recv(client,body+n,(size_t)len-n,MSG_DONTWAIT);
        if(k<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(k<=0)goto done;
        n+=(size_t)k;
    }
    size_t at=0,pn=0,oldn=0;
    if(!pl_length(body,n,&at,&pn)||!pl_length(body,n,&at,&oldn)||!pn||pn>PL_FILE_MAX||oldn>FC_MAX||pn>n-at||oldn>n-at-pn)goto invalid;
    const unsigned char *p=body+at,*previous=p+pn,*next=previous+oldn;
    size_t nextn=n-at-pn-oldn;int jpeg=native_test&&pl_native_marker(path,".jpeg-art");
    if(nextn>FC_MAX||!pl_valid(path,p,pn)||(oldn&&!fc_cover_valid(previous,oldn,jpeg))||(nextn&&!fc_cover_valid(next,nextn,jpeg)))goto invalid;
    size_t name_n=strlen(path);memcpy(target,path,name_n);memcpy(target+name_n,jpeg?".jpg":".png",5);
    dir=open_path("",1);playlist=open_path(path,0);
    if(dir<0||playlist<0||!pl_same_bytes(playlist,p,pn,&plst))goto conflict;
    if(oldn){
        in=open_path(target,0);if(in<0||!pl_same_bytes(in,previous,oldn,&old))goto conflict;
    }else if(fstatat(dir,target,&check,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT)goto conflict;
    if(!mutation_admitted()||now_ms()>=until)goto done;
    if(!nextn){
        if(!pl_still(dir,path,playlist,&plst))goto conflict;
        if(!oldn){plain(client,200,"OK","No cover to remove\n",until);goto done;}
        if(!pl_still(dir,target,in,&old))goto conflict;
        if(unlinkat(dir,target,0)<0){mutation_error(client,errno,until);goto done;}
        pl_art_result(client,dir,until);goto done;
    }
    for(unsigned k=0;k<32;k++){
        snprintf(temp,sizeof temp,".diskos-playlist-art-%ld-%u",(long)getpid(),++temp_sequence);
        out=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(out>=0||errno!=EEXIST)break;
    }
    if(out<0){mutation_error(client,errno,until);goto done;}owns=1;
    int ok=write_all_file(out,(const char*)next,nextn)==0&&(!oldn||fchmod(out,old.st_mode&0777)==0)&&fsync(out)==0;
    if(close(out)<0)ok=0;
    out=-1;
    if(!ok||!mutation_admitted()||now_ms()>=until){plain(client,503,"Unavailable","Cover not committed\n",until);goto done;}
    if(!pl_still(dir,path,playlist,&plst))goto conflict;
    if(oldn&&!pl_still(dir,target,in,&old))goto conflict;
    if((oldn?renameat(dir,temp,dir,target):rename_between(dir,temp,dir,target))<0){mutation_error(client,errno,until);goto done;}
    owns=0;pl_art_result(client,dir,until);goto done;
invalid:plain(client,400,"Bad Request","Invalid playlist or artwork snapshot\n",until);goto done;
conflict:plain(client,409,"Conflict","Playlist or cover changed; reopen\n",until);
done:
    if(out>=0)close(out);
    if(owns)(void)unlinkat(dir,temp,0);
    if(in>=0)close(in);
    if(playlist>=0)close(playlist);
    if(dir>=0)close(dir);
    free(body);
}
