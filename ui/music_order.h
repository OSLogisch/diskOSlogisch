/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef MUSIC_ORDER_H
#define MUSIC_ORDER_H
#include <string.h>
#include "musicdb.h"

/* Stable config tokens, independent of translations and internal view IDs. */
#define MUSIC_ORDER_KEY "music_order"
static const char music_default[] = "saeipurtglfdbh";
static const char *const music_names[] = {
    "Songs","Albums","EPs","Singles","Podcasts","Unclassified","All Releases",
    "Artists","Genres","Playlists","Favourites","Folders","Books","History"
};
enum { MUSIC_COUNT = sizeof music_default - 1 };
_Static_assert(sizeof music_names / sizeof *music_names == MUSIC_COUNT, "category count");

static inline int music_index(char token){
    return (int)(strchr(music_default,token)-music_default);
}
static inline int music_order(char out[MUSIC_COUNT+1],const char *saved){
    int n=0;
    out[0]=0;
    /* Ignore obsolete and duplicate tokens, append newly supported categories. */
    for(int pass=0;pass<2;pass++){
        for(const char *p=pass?music_default:saved;*p;p++){
            if(!strchr(music_default,*p) || strchr(out,*p) || (*p=='b' && !DISKOS_AUDIOBOOKS))continue;
            out[n++]=*p;
            out[n]=0;
        }
    }
    return n;
}
static inline void music_move(char *order,int from,int to){
    char token=order[from];
    if(from<to)memmove(order+from,order+from+1,to-from);
    else memmove(order+to+1,order+to,from-to);
    order[to]=token;
}
#endif
