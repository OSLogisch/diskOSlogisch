/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_RELEASE_TYPE_H
#define DISKOS_RELEASE_TYPE_H
#include <stddef.h>
#include <stdio.h>
/* Primary release types only. Secondary MusicBrainz types (live,
 * compilation, remix, etc.) never override the primary type. */
enum release_kind { RELEASE_UNKNOWN, RELEASE_ALBUM, RELEASE_EP, RELEASE_SINGLE, RELEASE_PODCAST, RELEASE_CONFLICT };
enum release_kind release_tag(const char *tag,size_t n);
enum release_kind release_merge(enum release_kind a,enum release_kind b);
/* Read bounded native FLAC metadata, without decoding audio or allocating
 * a cover/comment block. The caller owns the stream and its SD lease. */
/* 1 = complete metadata read (including untagged); 0 = malformed/read error. */
int release_flac_read(FILE *fp,enum release_kind *out);
enum release_kind release_flac(FILE *fp);
/* Bounded ID3v2.3/v2.4 TXXX release type reader, no audio decode. */
int release_mp3_read(FILE *fp,enum release_kind *out);
/* Embedded ID3 in standard RIFF WAVE and AIFF/AIFC containers. */
int release_chunked_id3_read(FILE *fp,enum release_kind *out);
/* APEv2 footer and text items, with optional trailing ID3v1. */
int release_ape_read(FILE *fp,enum release_kind *out);
int release_ogg_read(FILE *fp,enum release_kind *out);
int release_mp4_read(FILE *fp,enum release_kind *out);
int release_dsf_read(FILE *fp,enum release_kind *out);
int release_dff_read(FILE *fp,enum release_kind *out);
int release_asf_read(FILE *fp,enum release_kind *out);
typedef int (*release_reader)(FILE *,enum release_kind *);
release_reader release_reader_for_path(const char *path);
#endif
