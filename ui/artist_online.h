/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_ARTIST_ONLINE_H
#define DISKOS_ARTIST_ONLINE_H
#include <stddef.h>
#include <stdatomic.h>
#define AO_RESULTS 5
#define AO_JSON_CAP (64*1024)
#define AO_IMAGE_CAP (512*1024+1)
typedef struct {
    char title[200],author[256],license[80],license_url[192],source[384],url[384];
} ao_candidate;
/* Search is explicit; no guessed identity. Returns count, or -1 on malformed
 * response. An empty result is legitimate. No artist name leaves the device
 * until the user requests a search. */
int ao_parse(const char *json,size_t n,ao_candidate out[AO_RESULTS]);
int ao_search_cmd(const char *artist,char *cmd,size_t cap);
int ao_image_cmd(const ao_candidate *c,char *cmd,size_t cap);
int ao_name_valid(const char *name);
int ao_search(const char *artist,ao_candidate out[AO_RESULTS],atomic_uint *handle,const atomic_int *cancel);
int ao_download(const ao_candidate *c,unsigned char **data,size_t *n,atomic_uint *handle,const atomic_int *cancel);
/* Caller holds the SD write admission and verified media epoch. Does not
 * overwrite any existing portrait or attribution, and never writes music. */
int ao_store(const char *root,const char *artist,const ao_candidate *c,const unsigned char *data,size_t n);
/* Managed records commit image and attribution together. A zero-length
 * image hides a prior portrait, including a manually installed legacy file.
 * read returns 1 for a portrait, 0 for absent and -1 for hidden/invalid. */
int ao_managed_read(const char *root,const char *artist,unsigned char **data,size_t *n);
int ao_managed_store(const char *root,const char *artist,const ao_candidate *c,const unsigned char *data,size_t n);
#endif
