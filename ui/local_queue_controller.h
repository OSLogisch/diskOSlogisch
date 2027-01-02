/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_CONTROLLER_H
#define DISKOS_LOCAL_QUEUE_CONTROLLER_H
#include "local_queue_slot.h"
#define LQC_PLAY_FRAME "0100001000000005"
typedef struct {
    lqb_observation e; /* track=-1 only for confirmed ordinary file without IPC track metadata */
    char path[LQ_PATH];
    int mode;
    long duration_ms; /* confirmed track duration; required for natural handoff */
    unsigned soft_epoch; /* atomically observed with e.transport */
    int soft_valid;
    int post_start; /* loaded playing A2 after guarded type-5 send, then fresh A103 */
    int paused; /* independently reported raw A2 pause, not position inference */
} lqc_sample;
/* Owner callbacks run on one owner thread. The adapter must acquire exclusive reserved-slot
 * ownership, fence queue edits, exclude books/remote/output changes, and
 * verify that the slot is idle. send must revalidate the guard at the send
 * boundary, select sequential mode without changing the saved preference,
 * and return the transport epoch of the accepted play frame. No live adapter yet. */
/* Every dispatch is classified independently of its position. End dispatch
 * needs independent idle proof; a paused track is not an end. */
enum { LQC_INTENT_BOUNDARY=0,LQC_INTENT_NEXT=1,LQC_INTENT_END=2,LQC_INTENT_KEY_STOP=3 };
enum { LQC_WIRE_NONE=0,LQC_WIRE_ATTEMPTED=1,LQC_WIRE_ACCEPTED=2,LQC_WIRE_STARTED=3 };
typedef struct {
    int (*acquire)(void *);
    void (*release)(void *);
    int (*observe)(void *,lqc_sample *);
    int (*send)(void *,const lqc_sample *,const char *,unsigned *);
} lqc_ops;
enum { LQC_READY=0,LQC_PENDING=1,LQC_PLAYING=2,LQC_DRAINED=3,LQC_PREPARING=4,LQC_PREPARED=5,LQC_STAGING=6,LQC_STAGED=7,LQC_PREPARE_FAILED=8,LQC_VERIFYING=9,LQC_VERIFIED=10,LQC_SAVING=11,LQC_SAVED=12,LQC_PREVIEW_DONE=13,LQC_WINDOW_WAIT=14,LQC_CONTINUING=15,LQC_CONTINUED=16,LQC_NO_TARGET=17,LQC_TAIL_WAIT=18,LQC_TAIL_ENDED=19,LQC_REFUSED=-1,LQC_CANCELLED=-2,LQC_TIMEOUT=-3,LQC_SAVE_FAILED=-4 };
typedef struct {
    lqc_ops ops; void *ctx; lq *queue; const char *db;
    lq_view view; lqb_stock original; lqb_plan plan; lqb_ack ack;
    int status,held,head_only,error,original_mode;
    const char *failure, *ack_wait; /* controller lifetime, no track metadata */
    char projection[96];
    unsigned poll_at,last_seq,soft_epoch;
    int soft_valid,ack_suspended;
    uint64_t last_token;
    int follow,explicit_next,initial_end,initial_key_next;
    int isolated_end; /* owner armed stock Single, still requires retained STOP */
    int preview,owns_queue;
    const char *queue_path; int64_t expected_revision;
    lqc_sample before,previous; /* copied owner evidence for split handoff */
    int verified_row,verified_wrong;
    size_t index; /* next manual occurrence in the immutable materialized plan */
    size_t window_first,window_count; /* current materialized window in logical plan rows */
    int (*window_end)(void *,const lqc_sample *); /* independently qualified end AND idle-slot proof */
    int segmented; /* explicit opt-in, qualified test adapter only for now */
    int dynamic,replanned; /* one manual track per qualified window */
    int native_tail; /* return representable suffixes to stock after fallback */
    int prefer_copy; /* native batch first, strict windows on unsupported order */
    int copy_dirty,copy_replan,copy_advanced,copy_eof,copy_origin_status;
    size_t copy_back; /* acknowledged native history distance from the logical frontier */
    int copy_nav,copy_target_back;
    unsigned verification_keys; /* owner-captured keys while a read-only verifier was running */ /* observed stock gesture; -1 means a new occurrence */
    int (*copy_pause)(void *,const lqc_sample *);
    int editable_tail; /* retain a replan checkpoint at every original-tail song */
    int require_source_id,source_id; /* committed V2.57 one-row source identity */
    int continuation_key_stop;
    int (*window_key_stop)(void *,const lqc_sample *);
    int continuation_next,continuation_no_target; /* explicit Next at an empty suffix keeps the current window */
    /* Bounded session history; replay is never a durable manual occurrence.
     * The main plan/cursor remain intact during one-song history windows. */
    lq_item *history;
    size_t history_count,history_cursor,replay_target,history_capacity,history_head;
    size_t history_origin; /* order index of the oldest retained original-stock history row */
    int history_origin_valid,replay_active,replay_pending;
    int track_tail,verified_last_row,tail_row;
    int (*handback)(void *,const lqc_sample *,int intent);
    int (*stage_fence)(void *,const lqc_sample *); /* worker-safe revocation check */
    int handback_result; /* 0 not requested, 1 accepted, -1 refused */
    int (*window_next)(void *,const lqc_sample *); /* independent idle-slot proof while playing */
    int wire_state,wire_intent;
    unsigned wire_generation,wire_before,wire_after;
    uint64_t wire_token;
    /* Optional qualified adapter, set before start. Retire is a logical
     * notification, never independent proof of stock slot consumption. */
    int (*send_intent)(void *,const lqc_sample *,int,unsigned *);
    void (*retire)(void *,int,int,unsigned,unsigned,unsigned,uint64_t);
} lqc;
/* Initialize once; queue, db string and adapter must outlive the controller.
 * Original context and plan remain available after completion for continuation.
 * One session: destroy before reuse. Additional dispatch only for a distinct
 * independently qualified completed window. Never retry a play command. */
int lqc_init(lqc *c,lq *queue,const char *db,const lqc_ops *ops,void *ctx);
/* Deferred store open in the preparation worker. Production shadow uses
 * preview=1, a read-only handle and no stage/send. For eventual live use,
 * acquire must establish a qualified slot lease before any worker starts.
 * The owned handle is closed in preparation (preview) or a cleanup worker
 * after terminal state (live). Never destroy while a worker is pending. */
int lqc_init_deferred(lqc *c,const char *queue_path,const char *db,
                      const lqc_ops *ops,void *ctx,int preview,int64_t revision);
/* Qualified adapter can distinguish natural/explicit/end dispatch and
 * retain its writer ticket after logical release. retire receives terminal
 * status, latest wire state, generation, pre/post transport and pre-token.
 * It must NOT interpret an ACK, timeout, or failure as release proof.
 * Both callbacks run on the owner thread; release follows retire once. */
int lqc_set_transport(lqc *c,int (*send)(void *,const lqc_sample *,int,unsigned *),
                      void (*retire)(void *,int,int,unsigned,unsigned,unsigned,uint64_t));
void lqc_close_owned(lqc *c); /* worker-only for deferred handles */
/* Worker-only read-only qualification using the same planner as live start.
 * No lease, callback, staging or player command. Expected revision >= 0. */
typedef struct { size_t stock_count,remaining,planned; } lqc_preview;
int lqc_preview_plan(lq *queue,const char *db,const lqc_sample *previous,
                     const lqc_sample *current,int64_t revision,lqc_preview *out);
/* Opt in before a full-follow start. If full staging is unsupported, stage
 * an exact manual-only prefix and retain the original logical plan. After
 * the last manual start in that prefix is durably confirmed, WINDOW_WAIT
 * retains the lease and cursor; it is NOT a finished track/end-of-list
 * notification and it never triggers another command by itself. Further
 * dispatch needs independent stock lifetime and completion proof. */
int lqc_enable_segments(lqc *c);
/* Optional dynamic mode: stage one manual occurrence at a time, re-read
 * edits at independently qualified natural ends, retain the original tail.
 * More player copies than batch mode; only for a qualified adapter that
 * serializes edits during worker/stage/send and ACK/save, and allows edits
 * while WINDOW_WAIT. Requires segmentation and an end oracle first. */
int lqc_enable_dynamic(lqc *c);
/* Strict queue priority through the entire original suffix. Stage one
 * occurrence per window even when no manual entries remain. Requires
 * dynamic mode and tail-end tracking; trades native batch transitions for
 * editable checkpoints without abandoning the captured order/history. */
int lqc_enable_editable_tail(lqc *c);
/* V2.57 strict adapter: require the exact staged source ID and SONG_TYPE
 * in the stock copy, in addition to the normal playback acknowledgement. */
int lqc_require_source_id(lqc *c);
/* Configure editable capabilities first; fall back to them only on structural batch refusal. */
int lqc_prefer_copy(lqc *c);
int lqc_set_copy_pause(lqc *c,int (*pause)(void *,const lqc_sample *));
/* Publish durable edit only on the owner, with no controller worker. */
int lqc_copy_edited(lqc *c,const lq_view *saved);
int lqc_copy_replan_begin(lqc *c,int explicit_next);
/* Optional independently qualified adapter. A true window_end must prove
 * natural end-of-window (including an isolated row), retained confirmed row
 * identity, and safe consumption of the reserved slot. No time heuristic.
 * The adapter must fence transport, slot writers and edits across all worker
 * phases and revalidate the proof inside send. No production oracle yet.
 * Owner calls begin on a real end notification; no periodic worker polling. */
int lqc_set_window_end(lqc *c,int (*window_end)(void *,const lqc_sample *));
/* Optional final-tail completion for mode handback. Stay sequential while
 * the captured tail plays. Intermediate tail rows in the final copied
 * window need no DB worker. Final row must be verified and acknowledged,
 * then independently qualified end must still hold after worker return.
 * TAIL_ENDED is distinct from DRAINED (manual queue consumed). */
int lqc_enable_tail_end(lqc *c);
/* Optional owner-only mode handback after independently verified final EOF,
 * before releasing the lease. A failed restore is not a playback retry. */
int lqc_set_handback(lqc *c,int (*fn)(void *,const lqc_sample *,int intent));
/* Additional revocation checks INSIDE every live staging transaction,
 * including replay and smaller-window retries. No LVGL or UI callbacks
 * on this path; does not replace independent stock-reader ownership. */
int lqc_set_stage_fence(lqc *c,int (*fn)(void *,const lqc_sample *));
/* True only when the entire remaining original suffix is already copied.
 * The UI may return to the ordinary stock list or abandon follow for edits. */
int lqc_tail_handoff(const lqc *c);
/* Dynamic mode may accept explicit Next while its acknowledged one-song
 * window is still playing, ONLY with an independent idle-slot proof.
 * The adapter must not issue stock Next before admission/dispatch.
 * If no manual or original-tail row remains, LQC_NO_TARGET retires the
 * session without issuing a command. No automatic fallback. */
int lqc_set_window_next(lqc *c,int (*window_next)(void *,const lqc_sample *));
/* Edits are allowed only after the current manual occurrence was durably
 * consumed, before planning the next dynamic window. No worker may own c. */
int lqc_window_editable(const lqc *c);
/* Explicit Next in an acknowledged full stock copy: one native Next,
 * no slot rewrite; keep the exact next-occurrence ACK active. */
int lqc_copy_next(lqc *c,unsigned now,int (*send_next)(void *,const lqc_sample *,unsigned *));
/* A physical gesture belongs to stock. For a clean native copy, continue
 * following only the exact next occurrence; do not send another command. */
int lqc_copy_external_navigation(lqc *c,unsigned after);
/* One classified stock key, using a combined hard/soft epoch snapshot.
 * Returns 1 for native copy, 2 for an editable/replay physical window.
 * The latest sample may be a metadata gap or a new row: neither is ACKed here. */
int lqc_physical_navigation(lqc *c,const lqc_sample *observed);
int lqc_physical_navigation_count(lqc *c,const lqc_sample *s,unsigned known_keys);
int lqc_pending_copy_keys(lqc *c,const lqc_sample *s,unsigned known_keys,unsigned now);
int lqc_soft_checkpoint(lqc *c,const lqc_sample *observed);
int lqc_copy_at_edge(const lqc *c,int direction); /* actual copied cursor, including copy_back */
#define LQC_HISTORY_INITIAL 16u
#define LQC_HISTORY_LIMIT 128u
#define LQC_KEY_BURST_LIMIT 16u
const lq_item *lqc_history_at(const lqc *c,size_t at);
int lqc_enable_history(lqc *c);
int lqc_history_can_previous(const lqc *c); /* includes a lazily available earlier original-stock row */
int lqc_continue_previous_begin(lqc *c,const lqc_sample *requested);
int lqc_continue_next_begin(lqc *c,const lqc_sample *requested);
int lqc_continue_begin(lqc *c);
/* A known physical track gesture may have stopped the retained one-row
 * stock copy. The adapter must prove a fresh raw STOP after that gesture. */
int lqc_set_window_key_stop(lqc *c,int (*fn)(void *,const lqc_sample *));
int lqc_editable_external_navigation(lqc *c,unsigned after);
int lqc_continue_key_stop_begin(lqc *c,int direction,long prior_position);
int lqc_continue_worker(lqc *c);
int lqc_continue_dispatch(lqc *c,unsigned now);
int lqc_start(lqc *c,int include_current,unsigned now);
/* Full ordered plan only. Hold the lease across automatic manual-track
 * transitions, no head-only fallback and no additional transport sends.
 * LQC_DRAINED means all manual occurrences were acknowledged; stock owns
 * the captured original tail. No live caller until slot ownership is proven. */
int lqc_start_full(lqc *c,int include_current,unsigned now);
/* Automatic handoff only after a verified natural forward boundary. Retain
 * the stock song that just began in the continuation; never skip it. */
int lqc_start_after(lqc *c,const lqc_sample *previous,unsigned now);
/* Split natural handoff. Exclusive ownership of c AND its queue handle
 * transfers to the worker during each *_worker call, then back via a joined
 * thread or release/acquire completion. Never cancel/destroy/poll concurrently.
 * Owner must fence queue edits and competing slot/transport changes for the
 * whole operation; acquire must prove the stock slot idle. Worker calls never
 * invoke adapter callbacks. Failed worker steps retain the lease until owner
 * cancels/destroys or calls the next owner step (which releases on failure).
 * No UI caller until the real adapter satisfies these contracts. */
int lqc_begin_after(lqc *c,const lqc_sample *previous);
/* Observed physical Next, already handled by stock; exact forward
 * ordinal is still mandatory, but the previous song may be mid-track. */
int lqc_begin_after_key(lqc *c,const lqc_sample *previous);
/* Explicit user Next from a qualified local playing anchor. Do not issue
 * stock Next first: skip the current row and retain the rest of its order.
 * Same lease and asynchronous worker contracts as begin_after. No live
 * UI binding until stock slot/transport ownership is qualified. */
int lqc_begin_next(lqc *c,const lqc_sample *requested);
/* Start a saved queue after the LAST original row ends. Requires the
 * independent EOF/idle oracle, not merely a stopped/paused report. */
int lqc_begin_end(lqc *c,const lqc_sample *requested);
int lqc_prepare_worker(lqc *c); /* read-only capture and plan */
/* Explicit Next preview only, after preparation, on the same worker.
 * Caller holds the process-local writer ticket and SD lease. Every
 * stock materialization attempt rolls back; no player command. */
int lqc_probe_prepared(const lqc *c,lqs_probe_summary *out);
int lqc_authorize_stage(lqc *c); /* owner rechecks boundary */
int lqc_stage_worker(lqc *c); /* stage and revalidate queue under lease */
int lqc_dispatch_prepared(lqc *c,unsigned now); /* owner only, no SQLite */
/* Split ACK: owner begin, worker verify, owner finish, worker save, owner
 * finish. The same exclusive ownership rules as the split start apply.
 * No worker callbacks; no new sends. A successful durable save is final:
 * process its completion before cancellation/destruction. Do not call
 * lqc_poll while an async phase is outstanding. Each completion is one-shot.
 * The existing before sample is reused after dispatch to avoid extra RAM. */
int lqc_poll_begin(lqc *c,unsigned now);
int lqc_poll_worker(lqc *c);
int lqc_poll_finish(lqc *c,unsigned now);
int lqc_save_worker(lqc *c);
int lqc_save_finish(lqc *c);
int lqc_poll(lqc *c,unsigned now); /* synchronous compatibility wrapper */
void lqc_cancel(lqc *c);
void lqc_destroy(lqc *c);
/* Explicit retry of persistence only, never another playback send. */
int lqc_retry_save(lqc *c);
#endif
