/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LYRICS_VIEW_STATE_H
#define DISKOS_LYRICS_VIEW_STATE_H
/* Local provisional metadata gaps are not a stop. Remote display state
 * owns its own have_track flag rather than the local IPC confirmation. */
/* IPC clears player_confirmed on stop, but its nonzero playback token
 * survives and changes at the boundary. Before the first identity the
 * existing database fallback remains available. */
static inline int ly_view_idle(int local,int have,int known_identity,int provisional,int unavailable){
    return !have && (!local || unavailable || (known_identity && !provisional));
}
/* A worker from a previous request must never change the idle screen or
 * advertise its online stage as the new track's fetch. */
static inline int ly_view_worker_current(int idle,unsigned request,unsigned worker){
    return !idle && request==worker;
}
#endif
