/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_STOCK_ORDER_H
#define DISKOS_LOCAL_QUEUE_STOCK_ORDER_H
#include <stddef.h>
/* V2.57 mq_player at 0x439410 builds INSERT ... SELECT from fragment
 * 0x006ba90c and ORDER BY fragment 0x006ad010, with collation suffixes.
 * Keep the entire SELECT projection and parameter shape. For the reserved
 * slot's generated BLOB sort codes, text collation cannot affect order.
 * For other rows this is only a BINARY-collation diagnostic candidate. */
#define LQSO_PROJECTION "SELECT ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,OFFSET,DURATION,ADD_TIME,?1,ALBUM_ARTIST,IS_M3U,M3U_PATH FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?2 "
#define LQSO_ORDER "ORDER BY CASE WHEN IS_CUE=0 AND IS_ISO=0 THEN 1 WHEN IS_CUE=1 OR IS_ISO=1 THEN 2 END," \
    "CASE WHEN IS_CUE=0 AND IS_ISO=0 THEN CASE WHEN TITLE IS NOT NULL THEN TITLE_CODE COLLATE BINARY ELSE NAME_CODE COLLATE BINARY END END," \
    "CASE WHEN IS_CUE=1 OR IS_ISO=1 THEN NAME_CODE COLLATE BINARY END," \
    "CASE WHEN IS_CUE=1 OR IS_ISO=1 THEN ID END,CASE WHEN IS_CUE=1 OR IS_ISO=1 THEN TRACK END"
#define LQSO_QUERY LQSO_PROJECTION LQSO_ORDER
/* Fixed width, big endian. A BLOB remains a BLOB under TEXT affinity and
 * all SQLite text collations compare only TEXT. Ranks don't replace song
 * names/titles and the stock copy projection does not copy these codes. */
static inline void lqso_rank(size_t index,unsigned char out[4]){
    out[0]=(unsigned char)(index>>24);out[1]=(unsigned char)(index>>16);
    out[2]=(unsigned char)(index>>8);out[3]=(unsigned char)index;
}
#endif
