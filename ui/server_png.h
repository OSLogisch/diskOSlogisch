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
#endif
