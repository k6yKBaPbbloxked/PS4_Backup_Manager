#pragma once
#include <string.h>

// Release notes start with the packaged APP_VER (DD.DD:). Unknown notes
// require a normal download; they never suppress an update.
static inline int update_release_is_current(const char *json,const char *installed){
    const char *body=strstr(json,"\"body\"");
    if(!body)return 0;
    body=strchr(body,':');if(!body)return 0;
    body++;
    while(*body==' ' || *body=='\t')body++;
    if(*body++!='"')return 0;
    for(int i=0;i<5;i++){
        if(i==2){if(body[i]!='.' || installed[i]!='.')return 0;}
        else if(body[i]<'0' || body[i]>'9' || installed[i]<'0' || installed[i]>'9')return 0;
    }
    if(body[5]!=':' || installed[5])return 0;
    return strncmp(installed,body,5)>=0;
}
