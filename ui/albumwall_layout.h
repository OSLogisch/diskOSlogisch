/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ALBUMWALL_LAYOUT_H
#define ALBUMWALL_LAYOUT_H
/* Fixed round-screen bands; header never shifts the cover flow down. */
enum { AW_TITLE_Y=64, AW_TITLE_W=224, AW_TITLE_H=24,
       AW_COVER_Y=90, AW_SIDE_Y=96, AW_REFLECTION=22,
       AW_NAME_Y=264, AW_NAME_W=236, AW_NAME_H=24,
       AW_ARTIST_Y=291, AW_ARTIST_W=196, AW_ARTIST_H=21,
       AW_COUNT_Y=316, AW_COUNT_W=120, AW_COUNT_H=18 };
#endif
