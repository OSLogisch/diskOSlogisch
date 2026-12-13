/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_ARTIST_PAGE_H
#define DISKOS_ARTIST_PAGE_H
#include "lvgl/lvgl.h"
#include "musicdb.h"
void artist_page_build(lv_obj_t *list,const char *artist);
void artist_page_clear(void);
void artist_page_poll(int lit);
void library_artist_page_all(void);
void library_artist_page_release(const mdb_album_key_t *key);
#endif
