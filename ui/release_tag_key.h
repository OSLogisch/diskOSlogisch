/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_RELEASE_TAG_KEY_H
#define DISKOS_RELEASE_TAG_KEY_H
#include <stddef.h>
#include <strings.h>
#include <string.h>
static inline int release_key_eq(const char *s,size_t n,const char *word){
    return strlen(word)==n&&!strncasecmp(s,word,n);
}
/* Explicit aliases used by Vorbis comments and ID3 TXXX writers (including Picard). */
static inline int release_key(const char *s,size_t n){
    return release_key_eq(s,n,"RELEASETYPE")||release_key_eq(s,n,"RELEASE TYPE")||release_key_eq(s,n,"RELEASE_TYPE")||
           release_key_eq(s,n,"MUSICBRAINZ_ALBUMTYPE")||release_key_eq(s,n,"MUSICBRAINZ ALBUM TYPE")||
           release_key_eq(s,n,"MUSICBRAINZ_ALBUM_TYPE")||release_key_eq(s,n,"ALBUMTYPE")||
           release_key_eq(s,n,"ALBUM TYPE")||release_key_eq(s,n,"ALBUM_TYPE");
}
#endif
