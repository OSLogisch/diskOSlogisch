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
    case 8:return "TPOS";case 10:return "TXXX";case 14:return "TCOM";case 15:return "USLT";case 17:return "SYLT";default:return NULL;}
}
static int mp_key(const unsigned char *p,int ver){
    for(unsigned k=0;k<FT_KEYS;k++){const char *id=mp_frame(k,ver);if(id&&k!=10&&!memcmp(p,id,4))return (int)k;}return -1;
}
static int mp_header(int fd,off_t size,mp_info *m){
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
    return 0;
}
static int mp_scan_body(int fd,mp_info *m){
    size_t z=m->len;
    if(!m->audio)return 0;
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
/* For large tags the library only needs text. Read and validate all frame
 * headers and padding, but seek past irrelevant payloads (especially APIC).
 * Editing/full-tag reads still use the original complete reader. Small tags
 * take the single-read path, avoiding one syscall per frame on ordinary files. */
#define MP_SUMMARY_DIRECT (32u*1024u)
static int mp_scan_summary(int fd,off_t size,mp_info *m){
    if(mp_header(fd,size,m)<0)return -1;
    if(m->len<=MP_SUMMARY_DIRECT)return mp_scan_body(fd,m);
    size_t at=0,used=0,cap=0;unsigned count=0;unsigned char h[10],padding[4096];
    while(at<m->len){
        size_t remain=m->len-at,take=remain<sizeof h?remain:sizeof h;
        if(ft_read(fd,h,take,10+(off_t)at)<0)goto fail;
        if(!h[0]){
            while(at<m->len){
                size_t n=m->len-at;if(n>sizeof padding)n=sizeof padding;
                if(ft_read(fd,padding,n,10+(off_t)at)<0)goto fail;
                for(size_t i=0;i<n;i++)if(padding[i])goto fail;
                at+=n;
            }
            break;
        }
        uint32_t n;
        if(remain<10||++count>4096||!mp_id(h)||h[8]||h[9]||
           mp_size(h+4,m->version,&n)<0||!n||n>remain-10)goto fail;
        if(!memcmp(h,"TXXX",4)||ft_summary_key(mp_key(h,m->version))){
            size_t need=used+10+n;
            if(need>cap){
                size_t next=cap?cap:4096;
                while(next<need)next*=2;
                if(next>MP_MAX)next=MP_MAX;
                unsigned char *p=realloc(m->data,next);if(!p)goto fail;
                m->data=p;cap=next;
            }
            memcpy(m->data+used,h,10);
            if(ft_read(fd,m->data+used+10,n,20+(off_t)at)<0)goto fail;
            used=need;
        }
        at+=10+n;
    }
    m->frames=used;return 0;
fail:free(m->data);m->data=NULL;return -1;
}
static int mp_scan(int fd,off_t size,mp_info *m){
    return mp_header(fd,size,m)<0?-1:mp_scan_body(fd,m);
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
/* ID3 descriptor terminators are aligned to their own text field. */
static int mp_term(const unsigned char *p,size_t n,unsigned enc,size_t *used){
    size_t step=(enc==1||enc==2)?2:1;
    for(size_t i=0;i+step<=n;i+=step)if(!p[i]&&(step==1||!p[i+1])){*used=i+step;return 0;}
    return -1;
}
/* Decode a subfield using its own BOM, or the descriptor's byte order when
 * a UTF-16 writer omits the second BOM. No lossy text conversion. */
static int mp_part(unsigned enc,const unsigned char *p,size_t n,int ver,int order,unsigned char *out,size_t *used){
    if(n>32768)return -1;
    if(!n){*used=0;return 0;}
    unsigned char *tmp=malloc(n+3);if(!tmp)return -1;
    tmp[0]=(unsigned char)enc;size_t at=1;
    if(enc==1&&!(n>=2&&((p[0]==255&&p[1]==254)||(p[0]==254&&p[1]==255)))){
        if(order<0){free(tmp);return -1;}tmp[at++]=order?255:254;tmp[at++]=order?254:255;
    }
    memcpy(tmp+at,p,n);int ok=mp_text(tmp,at+n,ver,out,used);free(tmp);return ok;
}
static int mp_order(unsigned enc,const unsigned char *p,size_t n){
    if(enc!=1||n<2)return -1;
    return p[0]==255&&p[1]==254?1:p[0]==254&&p[1]==255?0:-1;
}
static int mp_descriptor(const unsigned char *p,size_t n,int ver,unsigned enc,size_t *end,int *order,unsigned char *out,size_t *used){
    if(enc>3||(ver==3&&enc>1)||mp_term(p,n,enc,end)<0)return -1;
    *order=mp_order(enc,p,*end);
    size_t term=(enc==1||enc==2)?2:1,body=*end-term;
    if(!body){*used=0;return 0;}
    return mp_part(enc,p,body,ver,*order,out,used);
}
static int mp_special_key(const unsigned char *p,uint32_t z,int ver,unsigned char *scratch){
    if(memcmp(p,"TXXX",4))return mp_key(p,ver);
    const unsigned char *b=p+10;size_t end,n;int order;
    if(z<2||mp_descriptor(b+1,z-1,ver,b[0],&end,&order,scratch,&n)<0)return -2;
    if(release_key((const char*)scratch,n))return 10;
    return -1;
}
static int mp_read_special(const unsigned char *p,uint32_t z,int ver,int k,unsigned char *out,size_t *used){
    const unsigned char *b=p+10;size_t off=0,desc=0,dn=0;int order=-1;
    unsigned char *scratch=malloc(16384);if(!scratch)return -1;
    int result=-1;
    if(k==10||k==15||k==17){
        size_t start=k==10?1:k==15?4:6;
        if(z<=start||mp_descriptor(b+start,z-start,ver,b[0],&desc,&order,scratch,&dn)<0)goto done;
        off=start+desc;
        if(k==10||k==15){result=mp_part(b[0],b+off,z-off,ver,order,out,used);goto done;}
        if(b[4]!=2||b[5]>1)goto done;
        *used=0;uint32_t prev=0;unsigned count=0;
        while(off<z){
            size_t term,n;unsigned enc=b[0];
            if(++count>4096||mp_term(b+off,z-off,enc,&term)<0||z-off-term<4)goto done;
            size_t sep=(enc==1||enc==2)?2:1;
            if(mp_part(enc,b+off,term-sep,ver,order,scratch,&n)<0||memchr(scratch,'\n',n)||memchr(scratch,'\r',n))goto done;
            off+=term;uint32_t ms=fc_be(b+off);off+=4;
            if((count>1&&ms<prev)||ms/60000u>9999)goto done;
            prev=ms;char head[24];int h=snprintf(head,sizeof head,"[%02u:%02u.%03u]",ms/60000u,(ms/1000u)%60u,ms%1000u);
            if(h<0||(size_t)h+n+1>16384-*used)goto done;
            memcpy(out+*used,head,(size_t)h);*used+=(size_t)h;memcpy(out+*used,scratch,n);*used+=n;out[(*used)++]='\n';
        }
        result=count?0:-1;
    }else result=mp_text(b,z,ver,out,used);
done:free(scratch);return result;
}
/* Strict line-level LRC: one timestamp per line, 2/3 fractional digits,
 * monotonic milliseconds. Other SYLT layouts stay untouched unless an
 * explicitly supported representation can be read. */
static int mp_lrc_stamp(const char *p,size_t n,size_t *text,uint32_t *ms){
    if(n<9||p[0]!='[')return -1;
    size_t i=1;unsigned min=0,sec=0,frac=0,digits=0;
    while(i<n&&p[i]>='0'&&p[i]<='9'&&digits<4){min=min*10+(unsigned)(p[i++]-'0');digits++;}
    if(!digits||i+4>=n||p[i++]!=':')return -1;
    for(unsigned j=0;j<2;j++){if(p[i]<'0'||p[i]>'9')return -1;sec=sec*10+(unsigned)(p[i++]-'0');}
    if(sec>=60||p[i++]!='.')return -1;
    digits=0;while(i<n&&p[i]>='0'&&p[i]<='9'&&digits<3){frac=frac*10+(unsigned)(p[i++]-'0');digits++;}
    if((digits!=2&&digits!=3)||i>=n||p[i++]!=']')return -1;
    if(digits==2)frac*=10;
    *text=i;*ms=min*60000u+sec*1000u+frac;return 0;
}
static int mp_encode_special(const ft_edit *e,int ver,unsigned char *out,size_t *used,const unsigned char lang[3]){
    unsigned k=e->key;size_t n=0;*used=0;
    if(k!=10&&k!=15&&k!=17)return mp_encode(e->value,e->n,ver,out,used);
    unsigned char *tmp=malloc(32771);if(!tmp)return -1;
    int ok=-1;
    if(k==10){
        const char name[]="RELEASETYPE";
        mp_encode(name,sizeof name-1,ver,out,&n);
        out[n++]=0;if(ver==3)out[n++]=0;
        size_t z=0;mp_encode(e->value,e->n,ver,tmp,&z);memcpy(out+n,tmp+1,z-1);n+=z-1;
    }else{
        out[n++]=(unsigned char)(ver==3?1:3);memcpy(out+n,lang,3);n+=3;
        if(k==17){out[n++]=2;out[n++]=1;}
        /* Empty descriptor, explicit BOM in each UTF-16 text payload. */
        out[n++]=0;if(ver==3)out[n++]=0;
        if(k==15){size_t z=0;mp_encode(e->value,e->n,ver,tmp,&z);memcpy(out+n,tmp+1,z-1);n+=z-1;}
        else{
            size_t at=0,readback=0;unsigned count=0;uint32_t previous=0;
            while(at<e->n){
                const char *p=e->value+at,*nl=memchr(p,'\n',e->n-at);
                size_t z=nl?(size_t)(nl-p):e->n-at,advance=z+(nl?1:0);
                if(z&&p[z-1]=='\r')z--;
                size_t text;uint32_t ms;
                if(++count>4096||mp_lrc_stamp(p,z,&text,&ms)<0||(count>1&&ms<previous))goto done;
                previous=ms;
                char head[24];int hn=snprintf(head,sizeof head,"[%02u:%02u.%03u]",ms/60000u,(ms/1000u)%60u,ms%1000u);
                if(hn<0||(size_t)hn+z-text+1>16384-readback)goto done;
                readback+=(size_t)hn+z-text+1;
                size_t encoded=0;mp_encode(p+text,z-text,ver,tmp,&encoded);
                size_t term=ver==3?2:1;
                if(encoded-1+term+4>131072-n)goto done;
                memcpy(out+n,tmp+1,encoded-1);n+=encoded-1;out[n++]=0;if(ver==3)out[n++]=0;
                fc_put(out+n,ms);n+=4;at+=advance;
            }
            if(!count)goto done;
        }
    }
    *used=n;ok=0;
done:free(tmp);return ok;
}

/* Read multi-value artist frames into a display-only summary. Editing
 * still uses the strict, lossless single-field reader. */
static int mp_summary_artist(const unsigned char *p,uint32_t z,int ver,unsigned char *out,size_t *used){
    if(z<1)return -1;
    const unsigned char *b=p+10;unsigned enc=b[0];
    if(enc>3||(ver==3&&enc>1))return -1;
    size_t len=z-1,off=0;const unsigned char *value=b+1;
    size_t sep=(enc==1||enc==2)?2:1;
    int order=mp_order(enc,value,len);
    unsigned char *tmp=malloc(16384);if(!tmp)return -1;
    *used=0;int rc=-1;
    while(off<len){
        size_t term=0,n=0;
        int separated=mp_term(value+off,len-off,enc,&term)==0;
        size_t bytes=separated?term-sep:len-off;
        if(bytes){
            if(mp_part(enc,value+off,bytes,ver,order,tmp,&n)<0)goto done;
            if(n){size_t extra=*used?2:0;if(n+extra>16384-*used)goto done;
                if(extra){out[(*used)++]=';';out[(*used)++]=' ';}
                memcpy(out+*used,tmp,n);*used+=n;
            }
        }
        off+=separated?term:bytes;
    }
    rc=0;
done:free(tmp);return rc;
}
static void mp_get_to(int client,char *path,long long until,int summary,tag_sink *sink){
    int fd=open_path(path,0);struct stat st;mp_info m;
    if(fd<0||fstat(fd,&st)<0){if(fd>=0)close(fd);tag_error(sink,client,404,"Not Found","File unavailable\n",until);return;}
    if((summary?mp_scan_summary(fd,st.st_size,&m):mp_scan(fd,st.st_size,&m))<0){close(fd);tag_error(sink,client,422,"Unprocessable Content","Unsupported ID3 layout\n",until);return;}
    uint64_t fingerprint=summary?ri_cover(fd):0;
    close(fd);
    size_t cap=summary?65536:MP_MAX;char *out=malloc(cap+1);unsigned char *value=malloc(16384);size_t used=0;
    if(!out||!value){tag_error(sink,client,503,"Unavailable","Memory unavailable\n",until);goto done;}
    static const char hex[]="0123456789ABCDEF";
    uint32_t seen=0;
    for(size_t at=0;at<m.frames;){
        const unsigned char *p=m.data+at;uint32_t z=0;(void)mp_size(p+4,m.version,&z);at+=10+z;
        int k=summary&&memcmp(p,"TXXX",4)?mp_key(p,m.version):mp_special_key(p,z,m.version,value);if(summary&&!ft_summary_key(k))continue;if(k==-2){tag_error(sink,client,422,"Unprocessable Content","Invalid ID3 descriptor\n",until);goto done;}if(k<0)continue;
        size_t n;
        if(((seen&(1u<<(unsigned)k))&&!(summary&&(k==1||k==2||k==10)))||(summary&&(k==1||k==2)?mp_summary_artist(p,z,m.version,value,&n):mp_read_special(p,z,m.version,k,value,&n))<0){tag_error(sink,client,422,"Unprocessable Content","Unsupported repeated or encoded ID3 text\n",until);goto done;}
        seen|=1u<<(unsigned)k;
        size_t kn=strlen(ft_keys[k]);if(used+kn+2+n*3>cap){tag_error(sink,client,422,"Unprocessable Content","Tag view too large\n",until);goto done;}
        memcpy(out+used,ft_keys[k],kn);used+=kn;out[used++]='\t';
        for(size_t j=0;j<n;j++){unsigned char b=value[j];if(unreserved(b))out[used++]=(char)b;else{out[used++]='%';out[used++]=hex[b>>4];out[used++]=hex[b&15];}}
        out[used++]='\n';
    }
    if(fingerprint&&cap-used>=32)
        used+=(size_t)snprintf(out+used,cap-used,"COVERHASH\t%016llx\n",(unsigned long long)fingerprint);
    tag_reply(sink,client,200,"OK","text/plain; charset=utf-8",out,used,until);
done:free(out);free(value);free(m.data);
}
static void mp_get(int client,char *path,long long until,int summary){mp_get_to(client,path,until,summary,NULL);}
static int mp_publish(int client,int dir,const char *name,int in,const struct stat *st,const mp_info *m,const unsigned char *data,size_t used,long long until){
    size_t at=0;unsigned count=0;
    while(at<used){uint32_t z=0;if(used-at<10||++count>4096||mp_size(data+at+4,m->version,&z)<0||!z||z>used-at-10){plain(client,422,"Unprocessable Content","Edited ID3 exceeds reader frame limits\n",until);return -1;}at+=10+z;}
    unsigned char h[10]={'I','D','3',(unsigned char)m->version,0,0,0,0,0,0};mp_putsync(h+6,(uint32_t)used);
    int out=-1;char temp[96];struct stat check;
    for(unsigned i=0;i<32;i++){
        snprintf(temp,sizeof temp,".diskos-tag-%ld-%u",(long)getpid(),++temp_sequence);
        out=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(out>=0||errno!=EEXIST)break;
    }
    if(out<0){mutation_error(client,errno,until);return -1;}
    int ok=write_all_file(out,(char*)h,10)==0&&write_all_file(out,(const char*)data,used)==0&&ft_copy_range(in,out,m->audio,st->st_size,until)==0;
    if(ok&&fchmod(out,st->st_mode&0777)<0)ok=0;
    if(ok&&fsync(out)<0)ok=0;
    if(close(out)<0)ok=0;
    if(!ok||!mutation_admitted()||now_ms()>=until)plain(client,503,"Unavailable","MP3 edit not committed\n",until);
    else if(fstat(in,&check)<0||!ft_same(st,&check)||fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(st,&check))plain(client,409,"Conflict","Source changed\n",until);
    else if(publish_metadata(client,dir,temp,name,st,until)==0)return 0;
    if(unlinkat(dir,temp,0)<0)perror("remove incomplete ID3 edit");
    return -1;
}

static void mp_save(int client,char *path,char *patch,long long until){
    ft_edit ed[FT_PATCH_COUNT];unsigned count;uint32_t mask,seen=0;
    if(ft_parse_patch(patch,ed,&count,&mask)<0){plain(client,400,"Bad Request","Invalid tag patch\n",until);return;}
    for(unsigned i=0;i<count;i++){
        uint32_t bit=1u<<ed[i].key;
        if(!mp_frame(ed[i].key,4)||(seen&bit)){plain(client,400,"Bad Request","MP3 supports one value per supported field\n",until);return;}seen|=bit;
    }
    const char *name;int dir=parent_for(path,&name),in=-1;struct stat st,check;
    mp_info m={0};unsigned char *data=NULL,*value=NULL;size_t used=0;
    if(dir<0){plain(client,404,"Not Found","Parent unavailable\n",until);goto done;}
    in=open_path(path,0);
    if(in<0||fstat(in,&st)<0||fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&st,&check)){plain(client,404,"Not Found","File unavailable\n",until);goto done;}
    if(mp_scan(in,st.st_size,&m)<0){plain(client,422,"Unprocessable Content","Unsupported ID3 layout\n",until);goto done;}
    /* A trailing ID3v1 tag could reintroduce cleared metadata; don't edit it. */
    unsigned char legacy[3];
    if(st.st_size>=128&&(ft_read(in,legacy,3,st.st_size-128)<0||!memcmp(legacy,"TAG",3))){plain(client,422,"Unprocessable Content","ID3v1 present or unreadable\n",until);goto done;}
    data=malloc(MP_MAX);value=malloc(131072);
    if(!data||!value){plain(client,503,"Unavailable","Memory unavailable\n",until);goto done;}
    unsigned char langs[2][3]={{'e','n','g'},{'e','n','g'}};
    seen=0;
    for(size_t at=0;at<m.frames;){
        const unsigned char *p=m.data+at;uint32_t z=0;(void)mp_size(p+4,m.version,&z);at+=10+z;
        int k=mp_special_key(p,z,m.version,value);
        if(k==-2&&(mask&(1u<<10))){plain(client,422,"Unprocessable Content","Invalid ID3 descriptor\n",until);goto done;}
        if(m.version==3&&(mask&(1u<<4))&&(!memcmp(p,"TDAT",4)||!memcmp(p,"TIME",4))){plain(client,422,"Unprocessable Content","Legacy date/time frames require a dedicated editor\n",until);goto done;}
        if(k>=0&&(mask&(1u<<(unsigned)k))){
            size_t n;if((seen&(1u<<(unsigned)k))||mp_read_special(p,z,m.version,k,value,&n)<0){plain(client,422,"Unprocessable Content","Cannot replace repeated or unsupported text\n",until);goto done;}
            if(k==15||k==17)memcpy(langs[k==17],p+11,3);
            seen|=1u<<(unsigned)k;continue;
        }
        memcpy(data+used,p,10+z);used+=10+z;
    }
    for(unsigned i=0;i<count;i++){
        if(!ed[i].value)continue;
        if(m.version==3&&ed[i].key==4&&(ed[i].n!=4||strspn(ed[i].value,"0123456789")!=4)){plain(client,400,"Bad Request","ID3v2.3 year must have four digits\n",until);goto done;}
        size_t z=0;if(mp_encode_special(&ed[i],m.version,value,&z,langs[ed[i].key==17])<0){plain(client,400,"Bad Request","Invalid lyrics timestamp format or tag value\n",until);goto done;}
        if(z+10>MP_MAX-used){plain(client,422,"Unprocessable Content","Tag exceeds limit\n",until);goto done;}
        memcpy(data+used,mp_frame(ed[i].key,m.version),4);mp_putsize(data+used+4,m.version,(uint32_t)z);data[used+8]=data[used+9]=0;
        memcpy(data+used+10,value,z);used+=10+z;
    }
    (void)mp_publish(client,dir,name,in,&st,&m,data,used,until);
done:
    if(in>=0)close(in);
    if(dir>=0)close(dir);
    free(data);free(value);free(m.data);
}

/* APIC picture type 3 is the front cover; all other types stay untouched. */
static int mp_apic(const unsigned char *p,size_t n,int ver,unsigned *type,const unsigned char **image,size_t *image_n,const char **mime){
    if(n<4||p[0]>3||(ver==3&&p[0]>1))return -1;
    const unsigned char *nul=memchr(p+1,0,n-1);
    if(!nul||nul+2>=p+n)return -1;
    size_t m=(size_t)(nul-p-1);*type=nul[1];
    *mime=m==9&&!memcmp(p+1,"image/png",9)?"image/png":m==10&&!memcmp(p+1,"image/jpeg",10)?"image/jpeg":NULL;
    size_t start=(size_t)(nul+2-p),term;
    if(mp_term(p+start,n-start,p[0],&term)<0||start+term>=n)return -1;
    *image=p+start+term;*image_n=n-start-term;return 0;
}
static void mp_art_get(int client,char *path,long long until,int preview){
    int fd=open_path(path,0);struct stat st;mp_info m;
    if(fd<0||fstat(fd,&st)<0){if(fd>=0)close(fd);plain(client,404,"Not Found","File unavailable\n",until);return;}
    if(mp_scan(fd,st.st_size,&m)<0){close(fd);plain(client,422,"Unprocessable Content","Unsupported ID3 layout\n",until);return;}close(fd);
    unsigned count=0;const unsigned char *chosen=NULL;size_t chosen_n=0;const char *chosen_mime=NULL;
    for(size_t at=0;at<m.frames;){
        const unsigned char *p=m.data+at;uint32_t z=0;(void)mp_size(p+4,m.version,&z);at+=10+z;
        if(memcmp(p,"APIC",4))continue;
        unsigned type;const unsigned char *image;size_t n;const char *mime;
        if(mp_apic(p+10,z,m.version,&type,&image,&n,&mime)<0){plain(client,422,"Unprocessable Content","Malformed APIC frame\n",until);goto done;}
        if(type!=3)continue;
        count++;
        static const unsigned char sig[]={137,80,78,71,13,10,26,10};
        if(!chosen&&mime&&n>=8&&n<=FC_MAX&&(!strcmp(mime,"image/png")?!memcmp(image,sig,8):(image[0]==255&&image[1]==216&&image[n-2]==255&&image[n-1]==217))){chosen=image;chosen_n=n;chosen_mime=mime;}
    }
    if(preview){
        if(chosen)reply(client,200,"OK",chosen_mime,(const char*)chosen,chosen_n,until);
        else plain(client,count?422:404,count?"Unprocessable Content":"Not Found",count?"Unsupported front cover\n":"No front cover\n",until);
    }else{char msg[32];snprintf(msg,sizeof msg,"%u\n",count);plain(client,200,"OK",msg,until);}
done:free(m.data);
}
static void mp_art_save(int client,char *path,const unsigned char *png,size_t len,long long until){
    uint32_t w=0,h=0,depth=0;
    if(len&&fc_png(png,len,&w,&h,&depth)<0){plain(client,400,"Bad Request","Invalid or oversized PNG\n",until);return;}
    const char *name;int dir=parent_for(path,&name),in=-1;struct stat st,check;mp_info m={0};unsigned char *data=NULL;size_t used=0;unsigned removed=0;
    if(dir<0){plain(client,404,"Not Found","Parent unavailable\n",until);goto done;}
    in=open_path(path,0);
    if(in<0||fstat(in,&st)<0||fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&st,&check)){plain(client,404,"Not Found","File unavailable\n",until);goto done;}
    if(mp_scan(in,st.st_size,&m)<0){plain(client,422,"Unprocessable Content","Unsupported ID3 layout\n",until);goto done;}
    data=malloc(MP_MAX);if(!data){plain(client,503,"Unavailable","Memory unavailable\n",until);goto done;}
    for(size_t at=0;at<m.frames;){
        const unsigned char *p=m.data+at;uint32_t z=0;(void)mp_size(p+4,m.version,&z);at+=10+z;
        if(!memcmp(p,"APIC",4)){
            unsigned type;const unsigned char *image;size_t n;const char *mime;
            if(mp_apic(p+10,z,m.version,&type,&image,&n,&mime)<0){plain(client,422,"Unprocessable Content","Malformed APIC frame\n",until);goto done;}
            if(type==3){removed++;continue;}
        }
        memcpy(data+used,p,10+z);used+=10+z;
    }
    if(!len&&!removed){plain(client,200,"OK","No front cover to remove\n",until);goto done;}
    if(len){
        static const unsigned char body[]={0,'i','m','a','g','e','/','p','n','g',0,3,0};
        size_t z=sizeof body+len;
        if(z+10>MP_MAX-used){plain(client,422,"Unprocessable Content","ID3 tag exceeds 2 MiB\n",until);goto done;}
        memcpy(data+used,"APIC",4);mp_putsize(data+used+4,m.version,(uint32_t)z);data[used+8]=data[used+9]=0;
        memcpy(data+used+10,body,sizeof body);memcpy(data+used+10+sizeof body,png,len);used+=10+z;
    }
    (void)mp_publish(client,dir,name,in,&st,&m,data,used,until);
done:
    if(in>=0)close(in);
    if(dir>=0)close(dir);
    free(data);free(m.data);
}
