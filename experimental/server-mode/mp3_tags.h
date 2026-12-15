/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded ID3v2.3/v2.4 text editor. Refuse advanced tag/frame flags instead
 * of rewriting an ID3 feature we do not implement. All unedited frames and
 * bytes following the ID3v2 tag are copied unchanged. */
#define MP_MAX (2u*1024u*1024u)
typedef struct { unsigned char *data;size_t len,frames;off_t audio;int version; } mp_info;
static int mp_ext(const char *p){size_t n=strlen(p);return n>4&&!strcasecmp(p+n-4,".mp3");}
static int mp_sync(const unsigned char *p,uint32_t *v){
    if((p[0]|p[1]|p[2]|p[3])&128)return -1;
    *v=((uint32_t)p[0]<<21)|((uint32_t)p[1]<<14)|((uint32_t)p[2]<<7)|p[3];return 0;
}
static void mp_putsync(unsigned char *p,uint32_t n){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)((n>>(21-7*i))&127);}
static int mp_size(const unsigned char *p,int version,uint32_t *n){if(version==4)return mp_sync(p,n);*n=fc_be(p);return 0;}
static void mp_putsize(unsigned char *p,int version,uint32_t n){if(version==4)mp_putsync(p,n);else fc_put(p,n);}
static int mp_id(const unsigned char *p){
    for(unsigned i=0;i<4;i++)if(!((p[i]>='A'&&p[i]<='Z')||(p[i]>='0'&&p[i]<='9')))return 0;
    return 1;
}
static const char *mp_frame(unsigned k,int ver){
    switch(k){case 0:return "TIT2";case 1:return "TPE1";case 2:return "TPE2";case 3:return "TALB";
    case 4:return ver==3?"TYER":"TDRC";case 5:return "TCON";case 6:return "TRCK";
    case 8:return "TPOS";case 14:return "TCOM";default:return NULL;}
}
static int mp_key(const unsigned char *p,int ver){
    for(unsigned k=0;k<FT_KEYS;k++){const char *id=mp_frame(k,ver);if(id&&!memcmp(p,id,4))return (int)k;}return -1;
}
static int mp_scan(int fd,off_t size,mp_info *m){
    memset(m,0,sizeof *m);m->version=4;
    unsigned char h[10];if(size<10||ft_read(fd,h,10,0)<0)return -1;
    if(memcmp(h,"ID3",3)){
        /* No header: only accept a plausible MPEG audio sync. */
        if(h[0]!=255||(h[1]&0xe0)!=0xe0||(h[1]&0x18)==8||!(h[1]&6)||!(h[2]&0xf0)||(h[2]&0xf0)==0xf0||(h[2]&12)==12)return -1;
        return 0;
    }
    uint32_t z;
    if((h[3]!=3&&h[3]!=4)||h[4]||h[5]||mp_sync(h+6,&z)<0||z>MP_MAX||(off_t)z+10>=size)return -1;
    m->version=h[3];m->len=z;m->audio=(off_t)z+10;
    m->data=malloc(z?z:1);if(!m->data||ft_read(fd,m->data,z,10)<0)goto fail;
    size_t at=0;unsigned count=0;
    while(at<z){
        const unsigned char *p=m->data+at;
        if(!*p){for(size_t i=at;i<z;i++)if(m->data[i])goto fail;break;}
        uint32_t n;
        if(z-at<10||++count>4096||!mp_id(p)||p[8]||p[9]||mp_size(p+4,m->version,&n)<0||!n||n>z-at-10)goto fail;
        at+=10+n;
    }
    m->frames=at;return 0;
fail:free(m->data);m->data=NULL;return -1;
}
static int mp_utf8put(unsigned char *out,size_t cap,size_t *n,uint32_t cp){
    unsigned char b[4];size_t z;
    if(cp<128){b[0]=(unsigned char)cp;z=1;}
    else if(cp<2048){b[0]=(unsigned char)(192|(cp>>6));b[1]=(unsigned char)(128|(cp&63));z=2;}
    else if(cp<65536){b[0]=(unsigned char)(224|(cp>>12));b[1]=(unsigned char)(128|((cp>>6)&63));b[2]=(unsigned char)(128|(cp&63));z=3;}
    else{b[0]=(unsigned char)(240|(cp>>18));b[1]=(unsigned char)(128|((cp>>12)&63));b[2]=(unsigned char)(128|((cp>>6)&63));b[3]=(unsigned char)(128|(cp&63));z=4;}
    if(z>cap-*n)return -1;
    memcpy(out+*n,b,z);*n+=z;return 0;
}
static unsigned mp_u16(const unsigned char *p,int le){return le?((unsigned)p[1]<<8)|p[0]:((unsigned)p[0]<<8)|p[1];}
/* One value per frame; multi-value frames are deliberately refused if edited.
 * Decode Latin-1, UTF-8, UTF-16 BOM and UTF-16BE. */
static int mp_text(const unsigned char *p,size_t n,int ver,unsigned char *out,size_t *used){
    *used=0;if(!n)return -1;
    unsigned enc=*p++;n--;
    if(enc>3||(ver==3&&enc>1))return -1;
    if(enc==0||enc==3){
        while(n&&p[n-1]==0)n--;
        if(enc==3){if(n>16384||!ft_utf8(p,n))return -1;memcpy(out,p,n);*used=n;return 0;}
        for(size_t i=0;i<n;i++)if(!p[i]||mp_utf8put(out,16384,used,p[i])<0)return -1;
    }else{
        int le=0;
        if(enc==1){if(n<2)return -1;if(p[0]==255&&p[1]==254)le=1;else if(p[0]!=254||p[1]!=255)return -1;p+=2;n-=2;}
        if(n&1)return -1;
        while(n>=2&&!mp_u16(p+n-2,le))n-=2;
        for(size_t i=0;i<n;i+=2){
            uint32_t cp=mp_u16(p+i,le);
            if(cp>=0xd800&&cp<=0xdbff){if(n-i<4)return -1;unsigned low=mp_u16(p+i+2,le);if(low<0xdc00||low>0xdfff)return -1;cp=0x10000+((cp-0xd800)<<10)+(low-0xdc00);i+=2;}
            else if(cp>=0xdc00&&cp<=0xdfff)return -1;
            if(!cp||mp_utf8put(out,16384,used,cp)<0)return -1;
        }
    }
    return ft_utf8(out,*used)?0:-1;
}
static int mp_encode(const char *v,size_t n,int ver,unsigned char *out,size_t *used){
    *used=0;
    if(ver==4){out[0]=3;memcpy(out+1,v,n);*used=n+1;return 0;}
    out[0]=1;out[1]=255;out[2]=254;size_t at=3;
    for(size_t i=0;i<n;){
        unsigned a=(unsigned char)v[i++],more=0;uint32_t cp=a;
        if(a>=0xf0){cp=a&7;more=3;}else if(a>=0xe0){cp=a&15;more=2;}else if(a>=0xc0){cp=a&31;more=1;}
        while(more--)cp=(cp<<6)|((unsigned char)v[i++]&63);
        if(cp>=0x10000){cp-=0x10000;unsigned hi=0xd800+(cp>>10);out[at++]=(unsigned char)hi;out[at++]=(unsigned char)(hi>>8);cp=0xdc00+(cp&1023);}
        out[at++]=(unsigned char)cp;out[at++]=(unsigned char)(cp>>8);
    }
    *used=at;return 0;
}
static void mp_get(int client,char *path,long long until){
    int fd=open_path(path,0);struct stat st;mp_info m;
    if(fd<0||fstat(fd,&st)<0){if(fd>=0)close(fd);plain(client,404,"Not Found","File unavailable\n",until);return;}
    if(mp_scan(fd,st.st_size,&m)<0){close(fd);plain(client,422,"Unprocessable Content","Unsupported ID3 layout\n",until);return;}close(fd);
    char *out=malloc(MP_MAX+1);unsigned char *value=malloc(16384);size_t used=0;
    if(!out||!value){plain(client,503,"Unavailable","Memory unavailable\n",until);goto done;}
    static const char hex[]="0123456789ABCDEF";
    uint32_t seen=0;
    for(size_t at=0;at<m.frames;){
        const unsigned char *p=m.data+at;uint32_t z=0;(void)mp_size(p+4,m.version,&z);at+=10+z;
        int k=mp_key(p,m.version);if(k<0)continue;
        size_t n;
        if((seen&(1u<<(unsigned)k))||mp_text(p+10,z,m.version,value,&n)<0){plain(client,422,"Unprocessable Content","Unsupported repeated or encoded ID3 text\n",until);goto done;}
        seen|=1u<<(unsigned)k;
        size_t kn=strlen(ft_keys[k]);if(used+kn+2+n*3>MP_MAX){plain(client,422,"Unprocessable Content","Tag view too large\n",until);goto done;}
        memcpy(out+used,ft_keys[k],kn);used+=kn;out[used++]='\t';
        for(size_t j=0;j<n;j++){unsigned char b=value[j];if(unreserved(b))out[used++]=(char)b;else{out[used++]='%';out[used++]=hex[b>>4];out[used++]=hex[b&15];}}
        out[used++]='\n';
    }
    reply(client,200,"OK","text/plain; charset=utf-8",out,used,until);
done:free(out);free(value);free(m.data);
}
static void mp_save(int client,char *path,char *patch,long long until){
    ft_edit ed[FT_PATCH_COUNT];unsigned count;uint32_t mask,seen=0;
    if(ft_parse_patch(patch,ed,&count,&mask)<0){plain(client,400,"Bad Request","Invalid tag patch\n",until);return;}
    for(unsigned i=0;i<count;i++){
        uint32_t bit=1u<<ed[i].key;
        if(!mp_frame(ed[i].key,4)||(seen&bit)){plain(client,400,"Bad Request","MP3 supports one value per supported field\n",until);return;}seen|=bit;
    }
    const char *name;int dir=parent_for(path,&name),in=-1,out=-1,owns=0,committed=0;char temp[96];struct stat st,check;
    mp_info m={0};unsigned char *data=NULL,*value=NULL;size_t used=0;
    if(dir<0){plain(client,404,"Not Found","Parent unavailable\n",until);goto done;}
    in=open_path(path,0);
    if(in<0||fstat(in,&st)<0||fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&st,&check)){plain(client,404,"Not Found","File unavailable\n",until);goto done;}
    if(mp_scan(in,st.st_size,&m)<0){plain(client,422,"Unprocessable Content","Unsupported ID3 layout\n",until);goto done;}
    /* A trailing ID3v1 tag could reintroduce cleared metadata; don't edit it. */
    unsigned char legacy[3];
    if(st.st_size>=128&&(ft_read(in,legacy,3,st.st_size-128)<0||!memcmp(legacy,"TAG",3))){plain(client,422,"Unprocessable Content","ID3v1 present or unreadable\n",until);goto done;}
    data=malloc(MP_MAX);value=malloc(32771);
    if(!data||!value){plain(client,503,"Unavailable","Memory unavailable\n",until);goto done;}
    seen=0;
    for(size_t at=0;at<m.frames;){
        const unsigned char *p=m.data+at;uint32_t z=0;(void)mp_size(p+4,m.version,&z);at+=10+z;
        int k=mp_key(p,m.version);
        if(m.version==3&&(mask&(1u<<4))&&(!memcmp(p,"TDAT",4)||!memcmp(p,"TIME",4))){plain(client,422,"Unprocessable Content","Legacy date/time frames require a dedicated editor\n",until);goto done;}
        if(k>=0&&(mask&(1u<<(unsigned)k))){
            size_t n;if((seen&(1u<<(unsigned)k))||mp_text(p+10,z,m.version,value,&n)<0){plain(client,422,"Unprocessable Content","Cannot replace repeated or unsupported text\n",until);goto done;}
            seen|=1u<<(unsigned)k;continue;
        }
        memcpy(data+used,p,10+z);used+=10+z;
    }
    for(unsigned i=0;i<count;i++){
        if(!ed[i].value)continue;
        if(m.version==3&&ed[i].key==4&&(ed[i].n!=4||strspn(ed[i].value,"0123456789")!=4)){plain(client,400,"Bad Request","ID3v2.3 year must have four digits\n",until);goto done;}
        size_t z=0;mp_encode(ed[i].value,ed[i].n,m.version,value,&z);
        if(z+10>MP_MAX-used){plain(client,422,"Unprocessable Content","Tag exceeds limit\n",until);goto done;}
        memcpy(data+used,mp_frame(ed[i].key,m.version),4);mp_putsize(data+used+4,m.version,(uint32_t)z);data[used+8]=data[used+9]=0;
        memcpy(data+used+10,value,z);used+=10+z;
    }
    unsigned char h[10]={'I','D','3',(unsigned char)m.version,0,0,0,0,0,0};mp_putsync(h+6,(uint32_t)used);
    for(unsigned i=0;i<32;i++){
        snprintf(temp,sizeof temp,".diskos-tag-%ld-%u",(long)getpid(),++temp_sequence);
        out=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(out>=0||errno!=EEXIST)break;
    }
    if(out<0){mutation_error(client,errno,until);goto done;}owns=1;
    int ok=write_all_file(out,(char*)h,10)==0&&write_all_file(out,(char*)data,used)==0&&ft_copy_range(in,out,m.audio,st.st_size,until)==0;
    if(ok&&fchmod(out,st.st_mode&0777)<0)ok=0;
    if(ok&&fsync(out)<0)ok=0;
    if(close(out)<0)ok=0;
    out=-1;
    if(!ok||stop||now_ms()>=until){plain(client,503,"Unavailable","MP3 edit not committed\n",until);goto done;}
    if(fstat(in,&check)<0||!ft_same(&st,&check)||fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&st,&check)){plain(client,409,"Conflict","Source changed\n",until);goto done;}
    if(renameat(dir,temp,dir,name)<0){mutation_error(client,errno,until);goto done;}
    committed=1;synced_result(client,dir,-1,until);
done:
    if(out>=0)close(out);
    if(owns&&!committed&&unlinkat(dir,temp,0)<0)perror("remove incomplete ID3 edit");
    if(in>=0)close(in);
    if(dir>=0)close(dir);
    free(data);free(value);free(m.data);
}
