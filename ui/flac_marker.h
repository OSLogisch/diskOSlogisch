/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_FLAC_MARKER_H
#define DISKOS_FLAC_MARKER_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static inline int id3_synchsafe_size(const unsigned char *p,uint32_t *n){
    if((p[0]|p[1]|p[2]|p[3])&128)return 0;
    *n=(uint32_t)p[0]<<21|(uint32_t)p[1]<<14|(uint32_t)p[2]<<7|p[3];return 1;
}
/* Some taggers prepend ID3 to FLAC. Skip only a bounded, structurally
 * valid ID3 header; never interpret its frames as native FLAC release tags. */
static inline int flac_marker(FILE *fp){
    unsigned char h[10],footer[10],marker[4];
    if(!fp||fread(h,1,4,fp)!=4)return 0;
    if(!memcmp(h,"fLaC",4))return 1;
    if(memcmp(h,"ID3",3)||fread(h+4,1,6,fp)!=6)return 0;
    uint32_t size;
    unsigned v=h[3],flags=h[5];
    if((v!=3&&v!=4)||h[4]==255||
       (flags&(v==3?0x1fu:0x0fu))||!id3_synchsafe_size(h+6,&size)||
       size>16u*1024u*1024u)return 0;
    if(fseek(fp,(long)size,SEEK_CUR)!=0)return 0;
    if(v==4&&(flags&0x10)){
        if(fread(footer,1,10,fp)!=10||memcmp(footer,"3DI",3)||
           memcmp(footer+3,h+3,7))return 0;
    }
    return fread(marker,1,4,fp)==4&&!memcmp(marker,"fLaC",4);
}
#endif
