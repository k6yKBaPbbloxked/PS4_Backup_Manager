#include "update_pkg.h"
#include "integrity.h"
#include "fs_utils.h"
#include "ui_fb.h"
#include "logger.h"
#include <orbis/Http.h>
#include <orbis/Ssl.h>
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>

#define RELEASES "https://api.github.com/repos/k6yKBaPbbloxked/PS4_Backup_Manager/releases?per_page=1"
#define BASE "https://github.com/k6yKBaPbbloxked/PS4_Backup_Manager/releases/download/"
#define MAX_PKG (4ULL*1024*1024*1024)
static int http_get(int ctx,const char *url,FILE *dst,char *json,size_t limit,
                    Sha256 *sha,uint64_t *total){
    int tpl=-1,conn=-1,req=-1,rc=-1,status=0,kind=0;
    size_t length=0;
    tpl=sceHttpCreateTemplate(ctx,"PS4Backup/01.28",ORBIS_HTTP_VERSION_1_1,1);
    if(tpl<0)goto done;
    conn=sceHttpCreateConnectionWithURL(tpl,url,0);
    if(conn<0)goto done;
    req=sceHttpCreateRequestWithURL(conn,ORBIS_METHOD_GET,url,0);
    if(req<0)goto done;
    sceHttpSetConnectTimeOut(req,15000000);
    sceHttpSetResolveTimeOut(req,15000000);
    rc=sceHttpSendRequest(req,NULL,0);if(rc<0)goto done;
    rc=sceHttpGetStatusCode(req,&status);if(rc<0 || status!=200){rc=-2;goto done;}
    if(dst && sceHttpGetResponseContentLength(req,&kind,&length)>=0 &&
       kind==ORBIS_HTTP_CONTENTLEN_EXIST && (length<65536 || length>MAX_PKG)){rc=-3;goto done;}
    unsigned char buf[16384];*total=0;
    for(;;){
        int n=sceHttpReadData(req,buf,sizeof buf);
        if(n<0){rc=n;goto done;}
        if(!n)break;
        if((uint64_t)n>limit-*total){rc=-3;goto done;}
        if(dst){if(fwrite(buf,1,n,dst)!=(size_t)n){rc=-4;goto done;}sha_add(sha,buf,n);}
        else memcpy(json+*total,buf,n);
        *total+=n;
        if(dst && (*total%(1024*1024)<sizeof buf))
            ui_set_progress("Обновление","Загрузка PKG",*total,
                            kind==ORBIS_HTTP_CONTENTLEN_EXIST ? length : limit);
    }
    if(dst && kind==ORBIS_HTTP_CONTENTLEN_EXIST && *total!=length){rc=-5;goto done;}
    if(json)json[*total]=0;
    rc=0;
done:
    if(req>=0)sceHttpDeleteRequest(req);
    if(conn>=0)sceHttpDeleteConnection(conn);
    if(tpl>=0)sceHttpDeleteTemplate(tpl);
    return rc;
}
// Only consume the first release and its named PKG asset. GitHub returns the
// newest release first, including prereleases used by this project's CI.
static int metadata(const char *json,char tag[80],char digest[65],uint64_t *size,char asset_name[24]){
    const char *release=strstr(json,"\"tag_name\"");
    if(!release)return -10;
    release=strchr(release,':');if(!release)return -10;
    release=strchr(release,'"');if(!release)return -10;
    const char *end=strchr(++release,'"');
    size_t n=end?(size_t)(end-release):0;
    if(n<1 || n>=80)return -10;
    for(size_t i=0;i<n;i++)if(!((release[i]>='a'&&release[i]<='z') ||
        (release[i]>='A'&&release[i]<='Z') || (release[i]>='0'&&release[i]<='9') ||
        release[i]=='-' || release[i]=='_' || release[i]=='.'))return -10;
    memcpy(tag,release,n);tag[n]=0;
    const char *asset=strstr(end,"\"name\":\"PS4BACKUP_PATCH.pkg\"");
    if(!asset)asset=strstr(end,"\"name\": \"PS4BACKUP_PATCH.pkg\"");
    const char *chosen=asset ? "PS4BACKUP_PATCH.pkg" : "PS4BACKUP.pkg";
    if(!asset)asset=strstr(end,"\"name\":\"PS4BACKUP.pkg\"");
    if(!asset)asset=strstr(end,"\"name\": \"PS4BACKUP.pkg\"");
    if(!asset)return -11;
    strcpy(asset_name,chosen);
    const char *next=strstr(asset+7,"\"name\"");
    const char *d=strstr(asset,"\"digest\"");
    if(!d || (next && d>next))return -12;
    d=strstr(d,"sha256:");if(!d || (next && d>next))return -12;
    d+=7;
    for(int i=0;i<64;i++)if(!((d[i]>='0'&&d[i]<='9')||(d[i]>='a'&&d[i]<='f')))return -12;
    if(d[64]!='"')return -12;
    memcpy(digest,d,64);digest[64]=0;
    const char *s=strstr(asset,"\"size\"");
    if(!s || (next && s>next))return -13;
    s=strchr(s,':');if(!s)return -13;
    *size=strtoull(s+1,NULL,10);
    return *size>=65536 && *size<=MAX_PKG ? 0 : -13;
}
static int matches(const char *path,uint64_t size,const char *digest){
    struct stat st;if(stat(path,&st) || (uint64_t)st.st_size!=size)return 0;
    FILE *f=fopen(path,"rb");if(!f)return 0;
    Sha256 sha;sha_init(&sha);unsigned char buf[16384],hash[32];size_t n;
    while((n=fread(buf,1,sizeof buf,f)))sha_add(&sha,buf,n);
    int ok=!ferror(f);fclose(f);if(!ok)return 0;
    sha_end(&sha,hash);char hex[65];
    for(int i=0;i<32;i++)snprintf(hex+2*i,3,"%02x",hash[i]);
    return !strcmp(hex,digest);
}
int update_pkg_download(char *out,size_t cap){
    if(!out || !cap)return -1;
    out[0]=0;
    int net=-1,ssl=-1,ctx=-1,rc=-1;
    char *json=NULL;
    if(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET)<0 ||
       sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL)<0 ||
       sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP)<0)goto done;
    sceNetInit();
    net=sceNetPoolCreate("backup-update",128*1024,0);if(net<0)goto done;
    ssl=sceSslInit(256*1024);if(ssl<0)goto done;
    ctx=sceHttpInit(net,ssl,256*1024);if(ctx<0)goto done;
    json=malloc(128*1024+1);if(!json)goto done;
    uint64_t count=0,size=0;char tag[80],digest[65],asset_name[24];
    rc=http_get(ctx,RELEASES,NULL,json,128*1024,NULL,&count);if(rc<0)goto done;
    rc=metadata(json,tag,digest,&size,asset_name);if(rc<0)goto done;
    char url[256];snprintf(url,sizeof url,BASE "%s/%s",tag,asset_name);
    const char *dirs[]={UPDATE_DIR1,UPDATE_DIR2};
    char path[160],partial[176];FILE *f=NULL;
    for(unsigned i=0;i<2;i++){
        snprintf(path,sizeof path,"%s/%s",dirs[i],asset_name);
        if(matches(path,size,digest)){
            if(strlen(path)+1>cap){rc=-18;goto done;}
            strcpy(out,path);rc=0;goto done;
        }
    }
    for(unsigned i=0;i<2;i++){
        mkdir(dirs[i],0755);
        snprintf(path,sizeof path,"%s/%s",dirs[i],asset_name);
        snprintf(partial,sizeof partial,"%s/%s.partial",dirs[i],asset_name);
        f=fopen(partial,"wb");if(f)break;
    }
    if(!f){rc=-14;goto done;}
    if(strlen(path)+1>cap){fclose(f);unlink(partial);rc=-18;goto done;}
    Sha256 sha;sha_init(&sha);
    ui_set_progress("Обновление","Загрузка PKG",0,size);
    notify_ps4("Загрузка обновления началась");
    rc=http_get(ctx,url,f,NULL,size,&sha,&count);
    if(fclose(f)!=0 && rc==0)rc=-4;
    if(rc==0 && count!=size)rc=-5;
    unsigned char hash[32];sha_end(&sha,hash);
    char hex[65];for(int i=0;i<32;i++)snprintf(hex+2*i,3,"%02x",hash[i]);
    if(rc==0 && strcmp(hex,digest))rc=-15;
    if(rc==0)ui_set_progress("Обновление","Проверка PKG",count,size);
    if(rc==0){
        // Header check before replacing a previously staged package.
        FILE *check=fopen(partial,"rb");unsigned char head[0x80];
        unsigned wanted=!strcmp(asset_name,"PS4BACKUP_PATCH.pkg") ? 0x1e : 0x1a;
        if(!check || fread(head,1,sizeof head,check)!=sizeof head ||
           memcmp(head,"\177CNT",4) || memcmp(head+0x40,"IV0000-CUSA99001_00-CUSTOMBACKUP0000",36) ||
           ((unsigned)head[0x74]<<24 | (unsigned)head[0x75]<<16 |
            (unsigned)head[0x76]<<8 | head[0x77]) != wanted)rc=-16;
        if(check)fclose(check);
    }
    if(rc==0){
        // Preserve the old staged package if replacement fails.
        char old[180];snprintf(old,sizeof old,"%s.previous",path);
        struct stat st;int had=stat(path,&st)==0;
        if(had && rename(path,old)!=0)rc=-17;
        else if(rename(partial,path)!=0){if(had)rename(old,path);rc=-17;}
        else {strcpy(out,path);rc=1;notify_ps4("Обновление загружено");}
    }
    if(rc!=1)unlink(partial);
done:
    free(json);
    if(ctx>=0)sceHttpTerm(ctx);
    if(ssl>=0)sceSslTerm();
    if(net>=0)sceNetPoolDestroy(net);
    return rc;
}
