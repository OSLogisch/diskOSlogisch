/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_TIMING_H
#define DISKOS_LOCAL_QUEUE_TIMING_H
/* Disco uses 4s for near-end evidence. Allow more metadata latency, but
 * keep actual dispatch early and require enough time left in the new item. */
#define LQ_BOUNDARY_START_MS 2500L
#define LQ_BOUNDARY_END_MS 4000L
#define LQ_BOUNDARY_REMAIN_MS 2000L
#define LQ_BOUNDARY_AGE_MS 5000u
#endif
