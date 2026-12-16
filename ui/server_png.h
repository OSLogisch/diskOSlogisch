#ifndef DISKOS_SERVER_PNG_H
#define DISKOS_SERVER_PNG_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define FC_MAX (2u*1024u*1024u)
static inline uint32_t fc_be(const unsigned char *p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
static inline void fc_put(unsigned char *p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(24-8*i));}
static inline uint32_t fc_crc(const unsigned char *p,size_t n){
    uint32_t crc=~0u;
    while(n--){crc^=*p++;for(unsigned i=0;i<8;i++)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1u)));}
    return ~crc;
}
/* Checks PNG structure/checksums, not compressed image pixels. */
static inline int fc_png(const unsigned char *p,size_t n,uint32_t *w,uint32_t *h,uint32_t *depth){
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

/* Bounded JPEG framing check (not an entropy decoder). Accept 8-bit
 * baseline/progressive grayscale or RGB, bounded dimensions and scans.
 * Reject arithmetic/lossless frames, malformed segments and trailing data. */
static inline int fc_jpeg(const unsigned char *p,size_t n){
    if(!p||n<16||n>FC_MAX||p[0]!=0xff||p[1]!=0xd8)return -1;
    size_t at=2;unsigned frame=0,scans=0,components=0,segments=0;
    int entropy=0;
    while(at<n&&segments<4096){
        if(entropy){
            while(at<n&&p[at]!=0xff)at++;
            if(at>=n)return -1;
            size_t mark=at++;
            while(at<n&&p[at]==0xff)at++;
            if(at>=n)return -1;
            unsigned b=p[at++];
            if(b==0|| (b>=0xd0&&b<=0xd7))continue;
            at=mark;entropy=0;
        }
        if(p[at++]!=0xff)return -1;
        while(at<n&&p[at]==0xff)at++;
        if(at>=n)return -1;
        unsigned m=p[at++];segments++;
        if(m==0xd9)return frame&&scans&&at==n?0:-1;
        if(m==0||m==0xd8||m==1||(m>=0xd0&&m<=0xd7)||n-at<2)return -1;
        size_t z=((size_t)p[at]<<8)|p[at+1];
        if(z<2||z>n-at)return -1;
        const unsigned char *v=p+at+2;size_t k=z-2;
        if(m==0xc0||m==0xc2){
            if(frame||k<6||v[0]!=8)return -1;
            unsigned h=((unsigned)v[1]<<8)|v[2],w=((unsigned)v[3]<<8)|v[4];components=v[5];
            if(!w||!h||w>1200||h>1200||(components!=1&&components!=3)||k!=6+3*components)return -1;
            frame=1;
        }else if(m==0xda){
            if(!frame||k<4||!v[0]||v[0]>components||k!=4+2u*v[0]||++scans>64)return -1;
            entropy=1;
        }else if(m!=0xc4&&m!=0xdb&&m!=0xdd&&m!=0xfe&&!(m>=0xe0&&m<=0xef))return -1;
        at+=z;
    }
    return -1;
}
static inline int fc_cover_valid(const unsigned char *p,size_t n,int jpeg){
    uint32_t w,h,d;return jpeg?fc_jpeg(p,n)==0:fc_png(p,n,&w,&h,&d)==0;
}
#endif
