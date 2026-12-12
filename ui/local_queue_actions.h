/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_ACTIONS_H
#define DISKOS_LOCAL_QUEUE_ACTIONS_H
#include "local_queue.h"
typedef struct { int id, track; char title[LQ_TEXT], artist[LQ_TEXT]; } lqa_selection;
/* Resolve the exact displayed SONG row against a fresh read-only DB.
 * The UI must additionally check the media/library epochs around this call. */
int lqa_resolve(const char *db,const lqa_selection *selected,lq_song *out);
#endif
