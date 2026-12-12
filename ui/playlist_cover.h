/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOSLOGISCH_PLAYLIST_COVER_H
#define DISKOSLOGISCH_PLAYLIST_COVER_H
#include <stdio.h>
#include <stddef.h>
#define PLAYLIST_COVER_EXTS 3
/* Monotone playlist-lifetime UID is rename-stable and not a recycled PID.
 * Numeric filenames cannot escape the dedicated folder. */
static inline int playlist_cover_path(char *out,size_t cap,long long id,int ext){
    static const char *const suffix[]={"jpg","png","jpeg"};
    if(!out || !cap) return 0;
    out[0]=0;
    if(id<=0 || ext<0 || ext>=PLAYLIST_COVER_EXTS) return 0;
    int n=snprintf(out,cap,"/tmp/sdcard/PlaylistCovers/%lld.%s",id,suffix[ext]);
    if(n<0 || (size_t)n>=cap){ out[0]=0; return 0; }
    return 1;
}
#endif
