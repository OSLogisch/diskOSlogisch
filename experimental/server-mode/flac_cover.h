/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded PNG front-cover editor for the isolated FLAC preview. */
#define FC_MAX (2u*1024u*1024u)
static uint32_t fc_be(const unsigned char *p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
static void fc_put(unsigned char *p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(24-8*i));}
static uint32_t fc_crc(const unsigned char *p,size_t n){
    uint32_t crc=~0u;
    while(n--){crc^=*p++;for(unsigned i=0;i<8;i++)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1u)));}
    return ~crc;
}
/* Checks PNG structure/checksums, not compressed image pixels. */
static int fc_png(const unsigned char *p,size_t n,uint32_t *w,uint32_t *h,uint32_t *depth){
    static const unsigned char sig[]={137,80,78,71,13,10,26,10};
    if(n<45||n>FC_MAX||memcmp(p,sig,8))return -1;
    size_t at=8;int idat=0;
    for(unsigned count=0;count<4096&&n-at>=12;count++){
        uint32_t z=fc_be(p+at);const unsigned char *type=p+at+4,*data=type+4;
        if(z>n-at-12||fc_crc(type,(size_t)z+4)!=fc_be(data+z))return -1;
        if(!count){
            if(memcmp(type,"IHDR",4)||z!=13)return -1;
            *w=fc_be(data);*h=fc_be(data+4);
            if(!*w||!*h||*w>1200||*h>1200||data[8]!=8||(data[9]!=2&&data[9]!=6)||data[10]||data[11]||data[12])return -1;
            *depth=data[9]==2?24u:32u;
        }else if(!memcmp(type,"IHDR",4))return -1;
        else if(!memcmp(type,"IDAT",4)){if(z)idat=1;}
        else if(!memcmp(type,"IEND",4))return z==0&&idat&&at+12==n?0:-1;
        else if(!memcmp(type,"acTL",4)||!memcmp(type,"fcTL",4)||!memcmp(type,"fdAT",4))return -1;
        at+=(size_t)z+12;
    }
    return -1;
}
static int fc_front(int fd,off_t at,unsigned type,unsigned z){
    unsigned char b[4];
    if(type!=6)return 0;
    if(z<4||ft_read(fd,b,4,at+4)<0)return -1;
    return fc_be(b)==3u;
}
static int fc_count(int fd,const ft_info *f,unsigned *count,off_t *last){
    *count=0;*last=-1;
    for(off_t at=4;at<f->audio;){
        unsigned char b[4];if(ft_read(fd,b,4,at)<0)return -1;
        unsigned type=b[0]&127u,z=((unsigned)b[1]<<16)|((unsigned)b[2]<<8)|b[3];
        if(at+4+z>f->audio)return -1;
        int front=fc_front(fd,at,type,z);if(front<0)return -1;
        if(front)(*count)++;else *last=at;
        at+=4+z;
    }
    return *last<0?-1:0;
}
static void fc_get(int client,char *path,long long until){
    if(!ft_extension(path)){plain(client,415,"Unsupported Media Type","FLAC only\n",until);return;}
    int fd=open_path(path,0);struct stat st;ft_info f={0};unsigned count=0;off_t last;
    if(fd<0||fstat(fd,&st)<0){if(fd>=0)close(fd);plain(client,404,"Not Found","File unavailable\n",until);return;}
    int ok=ft_scan(fd,st.st_size,&f)==0&&fc_count(fd,&f,&count,&last)==0;
    close(fd);free(f.data);
    if(!ok){plain(client,422,"Unprocessable Content","Invalid FLAC metadata\n",until);return;}
    char msg[32];snprintf(msg,sizeof msg,"%u\n",count);plain(client,200,"OK",msg,until);
}
static int fc_u32(int fd,off_t *at,off_t end,uint32_t *v){
    unsigned char b[4];if(end-*at<4||ft_read(fd,b,4,*at)<0)return -1;
    *at+=4;*v=fc_be(b);return 0;
}
static void fc_preview(int client,char *path,long long until){
    if(!ft_extension(path)){plain(client,415,"Unsupported Media Type","FLAC only\n",until);return;}
    int fd=open_path(path,0);struct stat st;ft_info f={0};
    if(fd<0||fstat(fd,&st)<0){if(fd>=0)close(fd);plain(client,404,"Not Found","File unavailable\n",until);return;}
    if(ft_scan(fd,st.st_size,&f)<0){close(fd);plain(client,422,"Unprocessable Content","Invalid FLAC metadata\n",until);return;}
    int found=0;
    for(off_t at=4;at<f.audio&&!stop&&now_ms()<until;){
        unsigned char b[4];if(ft_read(fd,b,4,at)<0)break;
        unsigned type=b[0]&127u,z=((unsigned)b[1]<<16)|((unsigned)b[2]<<8)|b[3];
        off_t p=at+4,end=p+z;at=end;
        if(type!=6)continue;
        uint32_t kind,mime_n,desc,w,h,depth,colors,n;char mime[11]={0};
        if(fc_u32(fd,&p,end,&kind)<0||kind!=3)continue;
        found=1;
        if(fc_u32(fd,&p,end,&mime_n)<0||mime_n>10||mime_n>(uint64_t)(end-p)||ft_read(fd,mime,mime_n,p)<0)continue;
        p+=mime_n;
        int png=mime_n==9&&!memcmp(mime,"image/png",9),jpeg=mime_n==10&&!memcmp(mime,"image/jpeg",10);
        if(!png&&!jpeg)continue;
        if(fc_u32(fd,&p,end,&desc)<0||desc>(uint64_t)(end-p))continue;
        p+=desc;
        if(fc_u32(fd,&p,end,&w)<0||fc_u32(fd,&p,end,&h)<0||fc_u32(fd,&p,end,&depth)<0||fc_u32(fd,&p,end,&colors)<0||fc_u32(fd,&p,end,&n)<0)continue;
        if(!w||!h||w>4096||h>4096||n<8||n>FC_MAX||n!=(uint64_t)(end-p))continue;
        unsigned char *data=malloc(n);
        if(!data){plain(client,503,"Unavailable","Memory unavailable\n",until);goto done;}
        static const unsigned char sig[]={137,80,78,71,13,10,26,10};
        int ok=ft_read(fd,data,n,p)==0&&(png?!memcmp(data,sig,8):(data[0]==255&&data[1]==216&&data[n-2]==255&&data[n-1]==217));
        if(ok){reply(client,200,"OK",png?"image/png":"image/jpeg",(const char*)data,n,until);free(data);goto done;}
        free(data);
    }
    plain(client,found?422:404,found?"Unprocessable Content":"Not Found",found?"No supported bounded front cover\n":"No front cover\n",until);
done:
    free(f.data);close(fd);
}
static void fc_save(int client,char *path,const unsigned char *png,size_t len,long long until){
    uint32_t w=0,h=0,depth=0;
    if(!ft_extension(path)){plain(client,415,"Unsupported Media Type","FLAC only\n",until);return;}
    if(len&&fc_png(png,len,&w,&h,&depth)<0){plain(client,400,"Bad Request","Invalid or oversized PNG\n",until);return;}
    const char *name;int dir=parent_for(path,&name),in=-1,out=-1,owns=0,committed=0;
    char temp[96];struct stat st,check;ft_info f={0};unsigned count=0;off_t last;
    if(dir<0){plain(client,404,"Not Found","File unavailable\n",until);goto done;}
    in=open_path(path,0);
    if(in<0||fstat(in,&st)<0||fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&st,&check)){
        plain(client,404,"Not Found","File unavailable\n",until);goto done;}
    if(ft_scan(in,st.st_size,&f)<0||fc_count(in,&f,&count,&last)<0){
        plain(client,422,"Unprocessable Content","Invalid FLAC metadata\n",until);goto done;}
    if(!len&&!count){plain(client,200,"OK","No front cover to remove\n",until);goto done;}
    if(len&&(f.audio+(off_t)len+45>FT_META_MAX||f.blocks-count>=1024)){plain(client,422,"Unprocessable Content","Metadata exceeds safe limit\n",until);goto done;}
    for(unsigned i=0;i<32;i++){
        snprintf(temp,sizeof temp,".diskos-tag-%ld-%u",(long)getpid(),++temp_sequence);
        out=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(out>=0||errno!=EEXIST)break;
    }
    if(out<0){mutation_error(client,errno,until);goto done;}
    owns=1;int ok=ft_copy_range(in,out,0,4,until)==0;
    for(off_t at=4;ok&&at<f.audio;){
        unsigned char b[4];if(ft_read(in,b,4,at)<0){ok=0;break;}
        unsigned type=b[0]&127u,z=((unsigned)b[1]<<16)|((unsigned)b[2]<<8)|b[3];
        if(at+4+z>f.audio){ok=0;break;}
        int front=fc_front(in,at,type,z);if(front<0){ok=0;break;}
        if(!front){
            b[0]=(unsigned char)(type|(!len&&at==last?128:0));
            ok=write_all_file(out,(char*)b,4)==0&&ft_copy_range(in,out,at+4,at+4+z,until)==0;
        }
        at+=4+z;
    }
    if(ok&&len){
        unsigned char b[45];uint32_t z=(uint32_t)len+41;
        b[0]=128|6;b[1]=(unsigned char)(z>>16);b[2]=(unsigned char)(z>>8);b[3]=(unsigned char)z;
        fc_put(b+4,3);fc_put(b+8,9);memcpy(b+12,"image/png",9);
        fc_put(b+21,0);fc_put(b+25,w);fc_put(b+29,h);fc_put(b+33,depth);fc_put(b+37,0);fc_put(b+41,(uint32_t)len);
        ok=write_all_file(out,(char*)b,sizeof b)==0&&write_all_file(out,(const char*)png,len)==0;
    }
    if(ok)ok=ft_copy_range(in,out,f.audio,st.st_size,until)==0;
    if(ok&&fchmod(out,st.st_mode&0777)<0)ok=0;
    if(ok&&fsync(out)<0)ok=0;
    if(close(out)<0)ok=0;
    out=-1;
    if(!ok||stop||now_ms()>=until){plain(client,503,"Unavailable","Cover edit not committed\n",until);goto done;}
    if(fstat(in,&check)<0||!ft_same(&st,&check)||fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&st,&check)){
        plain(client,409,"Conflict","Source changed; not replaced\n",until);goto done;}
    if(renameat(dir,temp,dir,name)<0){mutation_error(client,errno,until);goto done;}
    committed=1;synced_result(client,dir,-1,until);
done:
    if(out>=0)close(out);
    if(owns&&!committed&&unlinkat(dir,temp,0)<0)perror("remove incomplete cover edit");
    if(in>=0)close(in);
    if(dir>=0)close(dir);
    free(f.data);
}
static void fc_receive(int client,char *path,unsigned long long length,const char *initial,size_t have,long long until,void (*save)(int,char*,const unsigned char*,size_t,long long)){
    if(length>FC_MAX){plain(client,400,"Bad Request","Cover exceeds 2 MiB\n",until);return;}
    unsigned char *body=malloc(length?(size_t)length:1);
    if(!body){plain(client,503,"Unavailable","Memory unavailable\n",until);return;}
    memcpy(body,initial,have);size_t n=have;
    while(n<(size_t)length){
        if(!wait_fd(client,POLLIN,until)){free(body);return;}
        ssize_t k=recv(client,body+n,(size_t)length-n,MSG_DONTWAIT);
        if(k<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(k<=0){free(body);return;}n+=(size_t)k;
    }
    save(client,path,body,n,until);free(body);
}
