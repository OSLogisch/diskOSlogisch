/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_ACTIONS_H
#define DISKOS_LOCAL_QUEUE_ACTIONS_H
#include "local_queue.h"
typedef struct { int64_t id; int track; char title[LQ_TEXT], artist[LQ_TEXT]; } lqa_selection;
/* Resolve the exact displayed SONG row against a fresh read-only DB.
 * The UI must additionally check the media/library epochs around this call. */
int lqa_resolve(const char *db,const lqa_selection *selected,lq_song *out);
/* pid=0: displayed SONG rows in caller order. pid>0: entire playlist in ID
 * order, with exact occurrence IDs and displayed metadata; track=-1 allowed
 * only for playlist display rows. Output is zeroed on failure. */
int lqa_resolve_many(const char *db,int64_t pid,const lqa_selection *selected,size_t n,lq_song *out);
/* One exact CUSTOM_PLAYLIST occurrence, independent of the other members. */
int lqa_resolve_playlist_track(const char *db,int64_t pid,const lqa_selection *selected,lq_song *out);
#endif
