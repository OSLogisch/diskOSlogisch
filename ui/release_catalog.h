/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_RELEASE_CATALOG_H
#define DISKOS_RELEASE_CATALOG_H
#include "musicdb.h"
#include <string.h>
#include "release_type.h"
typedef struct { mdb_album_key_t key; int count; enum release_kind kind,detected_kind; unsigned unreadable,untagged; } rc_release;
static inline int rc_same_title(const mdb_album_key_t *a,const mdb_album_key_t *b){
    return a->owner_null==b->owner_null && !strcmp(a->owner,b->owner) && !strcmp(a->album,b->album);
}
static inline int rc_key_equal(const mdb_album_key_t *a,const mdb_album_key_t *b){
    return rc_same_title(a,b) && !strcmp(a->folder,b->folder);
}
static inline int rc_matches(const rc_release *r,int kind){
    return (int)r->kind==kind || (kind==RELEASE_UNKNOWN && r->kind==RELEASE_CONFLICT);
}
/* Main-thread API: -2 building, -1 failed, otherwise number of rows.
 * Returned data is borrowed until the next get/poll. */
int release_catalog_get(const rc_release **rows);
int release_catalog_poll(void);
void release_catalog_retry(void);
/* Main-thread manual-scan hook: force one full pass, serviced on worker wakes. */
void release_catalog_request_refresh(void);
void release_catalog_service_refresh(void);
/* Read the current effective and detected category without starting I/O. */
int release_catalog_cached_info(const mdb_album_key_t *key,rc_release *out);
/* Persistent preference scoped to the exact release key. Automatic restores tag classification. */
enum { RC_RELEASE_AUTOMATIC=-1 };
int release_catalog_override(const mdb_album_key_t *key);
int release_catalog_set_override(const mdb_album_key_t *key,int kind);
#endif
