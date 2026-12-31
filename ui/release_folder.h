/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_RELEASE_FOLDER_H
#define DISKOS_RELEASE_FOLDER_H
#include "sqlite3.h"
#include <string.h>
#include <strings.h>

/* Match WebUI albumFolder on raw SONG paths. Only collapse a whole disc
 * component, never e.g. "CD1 bonus" or a bare number. */
static inline int release_disc(const char *p,const char *end){
    if(!strncasecmp(p,"cd",2))p+=2;
    else if(!strncasecmp(p,"disc",4)||!strncasecmp(p,"disk",4))p+=4;
    else return 0;
    while(p<end && strchr(" _.-",*p))p++;
    if(end-p<1 || end-p>3)return 0;
    while(p<end){if(*p<'0'||*p>'9')return 0;p++;}
    return 1;
}
static void release_folder_sql(sqlite3_context *ctx,int argc,sqlite3_value **v){
    (void)argc;
    const char *path=(const char*)sqlite3_value_text(v[0]);
    const char *album=(const char*)sqlite3_value_text(v[1]);
    const char *end=path?strrchr(path,'/'):NULL;
    if(!end){sqlite3_result_text(ctx,"",0,SQLITE_STATIC);return;}
    const char *base=end;
    while(base>path && base[-1]!='/')base--;
    if(base>path+1 && album && strcmp(album,"Unknown album") && release_disc(base,end))
        end=base-1;
    sqlite3_result_text(ctx,path,(int)(end-path),SQLITE_TRANSIENT);
}
static inline int register_release_folder(sqlite3 *db){
    return sqlite3_create_function(db,"release_folder",2,SQLITE_UTF8|SQLITE_DETERMINISTIC,
                                   NULL,release_folder_sql,NULL,NULL);
}
#endif
