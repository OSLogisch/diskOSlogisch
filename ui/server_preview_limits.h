/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_PREVIEW_LIMITS_H
#define DISKOS_SERVER_PREVIEW_LIMITS_H
/* Experimental bounded native staging, not a production SD authorization. */
#define SP_NATIVE_SLOTS 24
#define SP_NATIVE_TRACKS 1024
#define SP_NATIVE_CATALOG 4096
#define SP_NATIVE_DRAFT_BYTES (512*1024)
#define SP_NATIVE_CATALOG_BYTES (2*1024*1024)
#define SP_NATIVE_MANAGED 8
#endif
