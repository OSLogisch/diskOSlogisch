/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_PREVIEW_LIMITS_H
#define DISKOS_SERVER_PREVIEW_LIMITS_H
/* Experimental bounded native staging, not a production SD authorization. */
#define SP_NATIVE_SLOTS 24
#define SP_NATIVE_TRACKS 1024
#define SP_NATIVE_CATALOG 4096
#define SP_NATIVE_DRAFT_BYTES (512*1024)
#define SP_NATIVE_CATALOG_BYTES (2*1024*1024)
/* Every managed page fits even when all existing playlists are full.
 * Keep room for two new playlist slots. Explicit legacy batches remain bounded
 * by the aggregate budget and the exact slot allowlist. */
#define SP_NATIVE_SNAPSHOT_BUDGET (8u*1024u*1024u)
#define SP_NATIVE_MANAGED_PAGE_EXISTING 14
#define SP_NATIVE_MANAGED 8
#endif
