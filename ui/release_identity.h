/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RELEASE_IDENTITY_H
#define RELEASE_IDENTITY_H
#include <stdint.h>
#include <string.h>
#include <unistd.h>

/* A bounded sample of the embedded picture, never audio or text tags.
 * This is evidence for a group, never a per-track partition. */
static inline uint64_t ri_hash(uint64_t h,const void *data,size_t n){
    const unsigned char *p=data;
    while(n--)h=(h^*p++)*UINT64_C(1099511628211);
    return h;
}
static inline uint64_t ri_cover(int fd){
    unsigned char b[512];
    if(pread(fd,b,10,0)!=10)return 0;
    int flac=!memcmp(b,"fLaC",4),v=b[3];
    if(!flac&&(memcmp(b,"ID3",3)||(v!=3&&v!=4)||(b[5]&0xc0)))return 0;
    off_t at=flac?4:10,limit=flac?33554432:10+(b[6]<<21)+(b[7]<<14)+(b[8]<<7)+b[9];
    int len=flac?4:10;
    for(int i=0;i<512&&at+len<=limit;i++){
        if(pread(fd,b,len,at)!=len)return 0;
        at+=len;
        int picture=flac?(b[0]&127)==6:!memcmp(b,"APIC",4);
        int last=flac?(b[0]&128):!b[0];
        unsigned size=0;
        for(int j=flac?1:4;j<(flac?4:8);j++)size=(size<<(!flac&&v==4?7:8))|b[j];
        if(size>33554432||at+size>limit)return 0;
        if(picture&&size){
            size_t n=size<sizeof b?size:sizeof b;
            if(pread(fd,b,n,at+(size-n)/2)!=(ssize_t)n)return 0;
            return ri_hash(size,b,n);
        }
        if(last)break;
        at+=size;
    }
    return 0;
}
#endif
