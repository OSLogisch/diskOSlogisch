/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_RELEASE_TYPE_H
#define DISKOS_RELEASE_TYPE_H
#include <stddef.h>
#include <stdio.h>
/* Primary release types only. Secondary MusicBrainz types (live,
 * compilation, remix, etc.) never override the primary type. */
enum release_kind { RELEASE_UNKNOWN, RELEASE_ALBUM, RELEASE_EP, RELEASE_SINGLE, RELEASE_CONFLICT };
enum release_kind release_tag(const char *tag,size_t n);
enum release_kind release_merge(enum release_kind a,enum release_kind b);
/* Read bounded native FLAC metadata, without decoding audio or allocating
 * a cover/comment block. The caller owns the stream and its SD lease. */
enum release_kind release_flac(FILE *fp);
#endif
