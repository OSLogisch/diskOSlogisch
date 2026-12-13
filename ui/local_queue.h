/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_H
#define DISKOS_LOCAL_QUEUE_H
#include <stdint.h>
#include <stddef.h>
#define LQ_LIMIT 400
#define LQ_PATH 1024
#define LQ_TEXT 160
#define LQ_DEFAULT_DB "/usr/data/diskos_queue.db"
typedef struct lq lq;
typedef struct {
    char path[LQ_PATH], title[LQ_TEXT], artist[LQ_TEXT];
    int track, flags, dur_ms; /* bit 0 CUE, bit 1 ISO; track identifies subtrack */
} lq_song;
typedef struct { int64_t occurrence; lq_song song; } lq_item;
typedef struct { int64_t revision; size_t n; lq_item *items; } lq_view;
enum { LQ_OK=0, LQ_ERROR=-1, LQ_STALE=-2, LQ_FULL=-3, LQ_INVALID=-4 };
/* Single owner thread; use a worker for file/SQLite operations. No player IPC.
 * Every mutation is atomic, version checked and durable before success.
 * The caller supplies the revision of its last snapshot, never an index
 * from an outdated UI. Occurrences are unique even for duplicate songs. */
int lq_open(lq **out,const char *path);
/* Existing store only: no creation, schema changes or write transaction. */
int lq_open_readonly(lq **out,const char *path);
void lq_close(lq *q);
int lq_snapshot(lq *q,lq_view *out);
/* Exact revision, occurrence and metadata comparison in one read
 * transaction, without allocating another full queue. */
int lq_matches(lq *q,const lq_view *expected);
/* Validate every stored occurrence in one read transaction, without allocating
 * an item array. The returned revision must still fence the later write. */
int lq_validate_revision(lq *q,int64_t *revision);
void lq_view_free(lq_view *v);
int lq_add(lq *q,int64_t revision,const lq_song *songs,size_t n,int next);
int lq_remove(lq *q,int64_t revision,int64_t occurrence);
int lq_move(lq *q,int64_t revision,int64_t occurrence,size_t to);
int lq_clear(lq *q,int64_t revision);
/* UI edits must match the entire published snapshot, including when a
 * restored database reuses a revision and occurrence IDs. No extra copy. */
enum { LQ_EDIT_MOVE,LQ_EDIT_REMOVE,LQ_EDIT_CLEAR };
int lq_edit(lq *q,const lq_view *expected,int op,int64_t occurrence,size_t to);
/* Only call after verifying the player actually started this occurrence.
 * Requires that it is still the head of the exact observed revision. */
int lq_confirm_head(lq *q,int64_t revision,int64_t occurrence);
/* Strong playback acknowledgement: exact head metadata must still match in
 * the same transaction as the revision check and durable deletion. */
int lq_confirm_item(lq *q,int64_t revision,const lq_item *item);
#endif
