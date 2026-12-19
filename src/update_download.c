#include "update_pkg.h"
#include "integrity.h"
#include "fs_utils.h"
#include "ui_fb.h"
#include "logger.h"
#include "update_version.h"
#include <orbis/Http.h>
#include <orbis/Ssl.h>
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <strings.h>
#include <ctype.h>
#include <sys/stat.h>
#include <unistd.h>

// OpenOrbis 0.5.4 declares this export without argument types.
void sceHttpSetAutoRedirect(int32_t id,int32_t enabled);

#ifndef APP_VERSION
#define APP_VERSION "00.00"
#endif

#define RELEASES "https://api.github.com/repos/k6yKBaPbbloxked/PS4_Backup_Manager/releases?per_page=1"
#define BASE "https://github.com/k6yKBaPbbloxked/PS4_Backup_Manager/releases/download/"
#define MAX_PKG (4ULL*1024*1024*1024)
#define CA_FILE "/app0/ca-bundle.pem"
#define MAX_CA 160
static SslPem ca_records[MAX_CA];
static SslPem *ca_refs[MAX_CA];
static int ca_count;

int update_trust_prepare(void){
    if(ca_count)return ca_count;
    FILE *f=fopen(CA_FILE,"rb");
    if(!f)return -19;
    if(fseek(f,0,SEEK_END)){fclose(f);return -19;}
    long length=ftell(f);
    if(length<0 || length>300000 || fseek(f,0,SEEK_SET)){fclose(f);return -19;}
    char *raw=malloc((size_t)length+1);
    if(!raw){fclose(f);return -19;}
    int ok=fread(raw,1,(size_t)length,f)==(size_t)length;
    fclose(f);
    if(!ok){free(raw);return -19;}
    raw[length]=0;
    const char *begin="-----BEGIN CERTIFICATE-----";
    const char *finish="-----END CERTIFICATE-----";
    char *cursor=raw;
    while(ca_count<MAX_CA){
        char *start=strstr(cursor,begin);
        if(!start)break;
        char *end=strstr(start,finish);
        if(!end)break;
        end+=strlen(finish);
        size_t source=(size_t)(end-start);
        if(source>8192)break;
        // PS4 SSL accepts complete PEM records with CRLF line endings.
        char *pem=malloc(source*2+4);
        if(!pem)break;
        size_t used=0;
        for(char *p=start;p<end;p++){
            if(*p=='\n' && (p==start || p[-1]!='\r'))pem[used++]='\r';
            pem[used++]=*p;
        }
        pem[used++]='\r';pem[used++]='\n';pem[used]=0;
        ca_records[ca_count].ptr=pem;
        ca_records[ca_count].size=used;
        ca_refs[ca_count]=&ca_records[ca_count];
        ca_count++;
        cursor=end;
    }
    free(raw);
    // Fail closed on a truncated or unexpectedly changed trust bundle.
    if(ca_count!=121){
        for(int i=0;i<ca_count;i++)free(ca_records[i].ptr);
        ca_count=0;return -19;
    }
    return ca_count;
}

static int redirect_url(int req,char *out,size_t cap){
    char *headers=NULL;size_t length=0;
    if(sceHttpGetAllResponseHeaders(req,&headers,&length)<0 || !headers || length>65536)return -6;
    const char *p=headers,*end=headers+length;
    while(p<end){
        const char *line=p;
        while(p<end && *p!='\n')p++;
        const char *last=p;
        if(p<end)p++;
        if(last>line && last[-1]=='\r')last--;
        if(last-line<9 || strncasecmp(line,"Location:",9))continue;
        line+=9;
        while(line<last && (*line==' ' || *line=='\t'))line++;
        size_t n=(size_t)(last-line);
        if(n<9 || n>=cap || strncasecmp(line,"https://",8))return -6;
        const char *slash=memchr(line+8,'/',n-8);
        const char *authority_end=slash?slash:line+n;
        if(authority_end==line+8 || memchr(line+8,'@',(size_t)(authority_end-line-8)))return -6;
        for(size_t i=0;i<n;i++)if((unsigned char)line[i]<0x20 || line[i]=='#')return -6;
        memcpy(out,line,n);out[n]=0;
        return 0;
    }
    return -6;
}
static int http_get(int ctx,const char *url,FILE *dst,char *json,size_t limit,
                    Sha256 *sha,uint64_t *total){
    int tpl=-1,conn=-1,req=-1,rc=-1,status=0,kind=0;
    size_t length=0;
    char current[8192],next[8192];
    if(strlen(url)>=sizeof current)return -6;
    strcpy(current,url);
    tpl=sceHttpCreateTemplate(ctx,"PS4Backup/" APP_VERSION,ORBIS_HTTP_VERSION_1_1,1);
    if(tpl<0)goto done;
    sceHttpSetResponseHeaderMaxSize(tpl,65536);
    sceHttpSetAutoRedirect(tpl,0);
    int enabled=1;
    if(sceHttpGetAutoRedirect(tpl,&enabled)<0 || enabled){rc=-6;goto done;}
    for(int hop=0;hop<=5;hop++){
        conn=sceHttpCreateConnectionWithURL(tpl,current,1);
        if(conn<0){rc=conn;goto done;}
        req=sceHttpCreateRequestWithURL(conn,ORBIS_METHOD_GET,current,0);
        if(req<0){rc=req;goto done;}
        sceHttpSetConnectTimeOut(req,15000000);
        sceHttpSetResolveTimeOut(req,15000000);
        rc=sceHttpSendRequest(req,NULL,0);if(rc<0)goto done;
        rc=sceHttpGetStatusCode(req,&status);if(rc<0)goto done;
        if(status==200)break;
        if(hop==5 || (status!=301 && status!=302 && status!=303 && status!=307 && status!=308) ||
           redirect_url(req,next,sizeof next)){rc=-2;goto done;}
        sceHttpDeleteRequest(req);req=-1;
        sceHttpDeleteConnection(conn);conn=-1;
        strcpy(current,next);
    }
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
    const char *asset=strstr(end,"\"name\":\"PS4BACKUP.pkg\"");
    if(!asset)asset=strstr(end,"\"name\": \"PS4BACKUP.pkg\"");
    if(!asset)return -11;
    strcpy(asset_name,"PS4BACKUP.pkg");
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
    ssl=sceSslInit(1024*1024);if(ssl<0)goto done;
    ctx=sceHttpInit(net,ssl,1024*1024);if(ctx<0)goto done;
    if(ca_count!=121 && update_trust_prepare()<0){rc=-19;goto done;}
    rc=sceHttpsLoadCert(ctx,ca_count,ca_refs,NULL,NULL);
    if(rc<0)goto done;
    json=malloc(128*1024+1);if(!json)goto done;
    uint64_t count=0,size=0;char tag[80],digest[65],asset_name[24];
    rc=http_get(ctx,RELEASES,NULL,json,128*1024,NULL,&count);if(rc<0)goto done;
    rc=metadata(json,tag,digest,&size,asset_name);if(rc<0)goto done;
    if(update_release_is_current(json,APP_VERSION)){
        log_msg("Обновление: установленная версия %s, релиз %s; загрузка не нужна",APP_VERSION,tag);
        rc=2;goto done;
    }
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
    for(int i=0;i<8;i++){
        snprintf(path,sizeof path,"/mnt/usb%d/%s",i,asset_name);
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
    for(int i=0;i<8 && !f;i++){
        snprintf(path,sizeof path,"/mnt/usb%d/%s",i,asset_name);
        snprintf(partial,sizeof partial,"/mnt/usb%d/%s.partial",i,asset_name);
        f=fopen(partial,"wb");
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
        if(!check || fread(head,1,sizeof head,check)!=sizeof head ||
           memcmp(head,"\177CNT",4) || memcmp(head+0x40,"IV0000-CUSA99001_00-CUSTOMBACKUP0000",36) ||
           ((unsigned)head[0x74]<<24 | (unsigned)head[0x75]<<16 |
            (unsigned)head[0x76]<<8 | head[0x77]) != 0x1a)rc=-16;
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
