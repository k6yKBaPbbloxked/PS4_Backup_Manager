#pragma once
#include <string.h>

static inline int update_version_valid(const char *s){
    return s && s[0]>='0' && s[0]<='9' && s[1]>='0' && s[1]<='9' &&
           s[2]=='.' && s[3]>='0' && s[3]<='9' && s[4]>='0' && s[4]<='9';
}
static inline const char *release_version(const char *json){
    const char *p=strstr(json,"\"body\"");
    if(!p || !(p=strchr(p,':')))return NULL;
    p++;
    while(*p==' ' || *p=='\t')p++;
    if(*p++!='"' || !update_version_valid(p) || p[5]!=':')return NULL;
    return p;
}
static inline int update_release_is_current(const char *json,const char *installed){
    const char *body=release_version(json);
    return body && update_version_valid(installed) && !installed[5] && strncmp(installed,body,5)>=0;
}
