/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Uses the same DPA1 record as ui/artist_online.c. The SD root is already
 * pinned by the server's exclusive storage handoff. */
#define PORTRAIT_MAX (512u*1024u)
#define PORTRAIT_NOTE 1200u
static int portrait_key(const char *arg,char name[256]){
    size_t n=0;
    while(*arg){
        unsigned char c=(unsigned char)*arg++;
        if(c=='%'){
            if(!arg[0]||!arg[1])return 0;
            int a=hexval((unsigned char)arg[0]),b=hexval((unsigned char)arg[1]);
            if(a<0||b<0)return 0;
            c=(unsigned char)(16*a+b);arg+=2;
        }else if(!unreserved(c))return 0;
        if(c<32||c==127||n>=255)return 0;
        name[n++]=(char)c;
    }
    name[n]=0;return n&&ft_utf8((const unsigned char*)name,n);
}
static void portrait_name(char out[32],const char *artist){
    uint64_t hash=UINT64_C(14695981039346656037);
    for(const unsigned char *p=(const unsigned char*)artist;*p;p++)hash=(hash^*p)*UINT64_C(1099511628211);
    snprintf(out,32,".portrait-%016llx",(unsigned long long)hash);
}
static int portrait_child(int parent,const char *name,int create){
    if(create&&mkdirat(parent,name,0700)<0&&errno!=EEXIST)return -1;
    int fd=openat(parent,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    struct stat st;
    if(fd>=0&&(fstat(fd,&st)<0||st.st_dev!=rootdev)){close(fd);errno=EXDEV;return -1;}
    return fd;
}
static int portrait_dir(int create){
    int d=portrait_child(rootfd,".diskos",create);
    if(d<0)return -1;
    int a=portrait_child(d,"artists",create);int e=errno;
    if(create&&a>=0&&(fsync(d)<0||fsync(rootfd)<0)){e=errno;close(a);a=-1;}
    close(d);errno=e;return a;
}
static int portrait_image(const unsigned char *data,size_t n){
    return n>=64&&n<=PORTRAIT_MAX&&(fc_cover_valid(data,n,0)||fc_cover_valid(data,n,1));
}
/* 0 absent, 1 image, 2 tombstone, -1 invalid/collision. */
static int portrait_read(int dir,const char *artist,unsigned char **data,size_t *len){
    if(data)*data=NULL;
    if(len)*len=0;
    char file[32];portrait_name(file,artist);
    int fd=openat(dir,file,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)return errno==ENOENT?0:-1;
    unsigned char head[7],key[255];struct stat st;int result=-1;
    size_t n=strlen(artist);
    if(fstat(fd,&st)<0||!S_ISREG(st.st_mode)||st.st_dev!=rootdev||st.st_nlink!=1||
       ft_read(fd,head,sizeof head,0)<0||memcmp(head,"DPA1",4)||head[4]!=n||
       ft_read(fd,key,n,7)<0||memcmp(key,artist,n))goto done;
    unsigned note=(unsigned)head[5]*256+head[6];
    off_t at=(off_t)(7+n+note),left=st.st_size-at;
    if(note>PORTRAIT_NOTE||left<0||left>PORTRAIT_MAX||(note==0)!=(left==0))goto done;
    if(!left){result=2;goto done;}
    if(!data||!len){result=1;goto done;}
    *data=malloc((size_t)left);
    if(!*data||ft_read(fd,*data,(size_t)left,at)<0||!portrait_image(*data,(size_t)left)){free(*data);*data=NULL;goto done;}
    *len=(size_t)left;result=1;
done:close(fd);return result;
}
static int portrait_write_all(int fd,const void *data,size_t n){
    const unsigned char *p=data;
    while(n){ssize_t z=write(fd,p,n);if(z<0&&errno==EINTR)continue;if(z<=0)return 0;p+=z;n-=(size_t)z;}
    return 1;
}
static void portrait_save(int client,char *artist,const unsigned char *body,size_t n,long long until){
    size_t note=0,bytes=0;const unsigned char *image=NULL;
    if(n){
        if(n<2){plain(client,400,"Bad Request","Invalid portrait\n",until);return;}
        note=(size_t)body[0]*256+body[1];
        if(!note||note>PORTRAIT_NOTE||note>n-2||memchr(body+2,0,note)||
           !ft_utf8(body+2,note)||!portrait_image(body+2+note,n-2-note)){
            plain(client,400,"Bad Request","Invalid image or credit\n",until);return;
        }
        image=body+2+note;bytes=n-2-note;
    }
    if(!mutation_admitted()){plain(client,503,"Unavailable","SD ownership lost\n",until);return;}
    int dir=portrait_dir(1);if(dir<0){plain(client,503,"Unavailable","Artist folder unavailable\n",until);return;}
    int prior=portrait_read(dir,artist,NULL,NULL);
    if(prior<0){close(dir);plain(client,409,"Conflict","Existing portrait invalid or conflicting\n",until);return;}
    char name[32],tmp[80];portrait_name(name,artist);
    int fd=-1;for(unsigned i=0;i<32;i++){
        snprintf(tmp,sizeof tmp,"%s-%ld-%u.tmp",name,(long)getpid(),i);
        fd=openat(dir,tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd>=0||errno!=EEXIST)break;
    }
    if(fd<0){close(dir);plain(client,503,"Unavailable","Cannot stage portrait\n",until);return;}
    size_t keylen=strlen(artist);
    unsigned char head[7]={'D','P','A','1',(unsigned char)keylen,(unsigned char)(note>>8),(unsigned char)note};
    int ok=portrait_write_all(fd,head,7)&&portrait_write_all(fd,artist,keylen)&&
        (!note||(portrait_write_all(fd,body+2,note)&&portrait_write_all(fd,image,bytes)))&&fsync(fd)==0;
    if(close(fd)<0)ok=0;
    if(ok&&mutation_admitted()&&renameat(dir,tmp,dir,name)==0){
        session_dirty=1;
        if(fsync(dir)==0)plain(client,200,"OK",bytes?"Portrait saved\n":"Portrait removed\n",until);
        else{sd_sync_failed=1;stop=1;plain(client,503,"Unavailable","Portrait committed; sync uncertain\n",until);}
    }else{(void)unlinkat(dir,tmp,0);plain(client,503,"Unavailable","Portrait not committed\n",until);}
    close(dir);
}
static void portrait_get(int client,const char *artist,long long until){
    int dir=portrait_dir(0);
    if(dir<0){plain(client,errno==ENOENT?404:503,errno==ENOENT?"Not Found":"Unavailable","No managed portrait\n",until);return;}
    unsigned char *p=NULL;size_t n=0;int r=portrait_read(dir,artist,&p,&n);
    if(r==0&&!strchr(artist,'/')&&!strchr(artist,'\\')&&strcmp(artist,".")&&strcmp(artist,"..")){
        const char *ext[]={".jpg",".jpeg",".png"};
        for(unsigned i=0;i<3;i++){
            char name[264];snprintf(name,sizeof name,"%s%s",artist,ext[i]);
            int fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
            if(fd<0)continue;
            struct stat st;
            if(fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_dev==rootdev&&st.st_nlink==1&&st.st_size>=64&&st.st_size<=PORTRAIT_MAX){
                p=malloc((size_t)st.st_size);
                if(p&&ft_read(fd,p,(size_t)st.st_size,0)==0&&portrait_image(p,(size_t)st.st_size)){n=(size_t)st.st_size;r=1;}
                else{free(p);p=NULL;}
            }
            close(fd);if(r==1)break;
        }
    }
    close(dir);
    if(r==1)reply(client,200,"OK",p[0]==0xff?"image/jpeg":"image/png",(const char*)p,n,until);
    else plain(client,r<0?422:404,r<0?"Unprocessable Content":"Not Found","No managed portrait\n",until);
    free(p);
}
