// Exercise the real downloader and file operations, replacing only the console APIs.
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#define UPDATE_HTTP_TEST 1

#define ORBIS_HTTP_VERSION_1_1 1
#define ORBIS_METHOD_GET 0
#define ORBIS_HTTP_CONTENTLEN_EXIST 1
#define sceSysmoduleLoadModuleInternal(...) 0
#define sceNetInit() ((void)0)
#define sceNetPoolCreate(...) 1
#define sceSslInit(...) 1
#define sceHttpInit(...) 1
#define sceHttpsLoadCert(...) 0
#define sceHttpCreateTemplate(...) ((void)ctx,1)
#define sceHttpSetResponseHeaderMaxSize(...) ((void)0)
#define sceHttpGetAutoRedirect(t,e) (*(e)=0)
#define sceHttpCreateConnectionWithURL(...) 1
#define sceHttpCreateRequestWithURL(c,m,u,z) request(u)
#define sceHttpSetConnectTimeOut(...) ((void)0)
#define sceHttpSetResolveTimeOut(...) ((void)0)
#define sceHttpSendRequest(...) send_mock()
#define sceHttpGetStatusCode(r,s) (*(s)=200)
#define sceHttpGetAllResponseHeaders(...) ((void)req,-1)
#define sceHttpGetResponseContentLength(r,k,l) (*(k)=1,*(l)=sizeof pkg,0)
#define sceHttpReadData(r,b,l) read_mock(b,l)
#define sceHttpDeleteRequest(...) ((void)0)
#define sceHttpDeleteConnection(...) ((void)0)
#define sceHttpDeleteTemplate(...) ((void)0)
#define sceHttpTerm(...) ((void)0)
#define sceSslTerm(...) ((void)0)
#define sceNetPoolDestroy(...) ((void)0)
typedef struct {char *ptr;size_t size;} SslPem;
static unsigned char pkg[65536];
static int request(const char *url),send_mock(void),read_mock(unsigned char *buf,size_t len);
static int sceHttpAddRequestHeader(int,const char*,const char*,int);
#include "../src/update_download.c"
#define ID "abcdeabcdeabcdeabcdeabcdeabcdeabcdeabcde"
#define PATCH_ID "0123401234012340123401234012340123401234"
#define PATCH_PATH UPDATE_DIR1 "/PS4BACKUP_PATCH.pkg"
#define TLS_ERR ((int32_t)0x8095f00c)
#define PATH UPDATE_DIR1 "/PS4BACKUP.pkg"
enum {OK, CURRENT, TLS, CORRUPT, DROP, RETRY, LEGACY};
static int patch_requests;
static int scenario,raw,cdn,starts,ends,full,route;
static size_t pos;
static char notes[1024],last[256];
int file_info(int fd,struct stat *st){return fstat(fd,st);}
int readable_info(const char *p,struct stat *st){return stat(p,st);}
void sceHttpSetAutoRedirect(int32_t t,int32_t e){assert(t==1 && !e);}
static int request(const char *url){
    pos=0;
    if(!strcmp(url,RELEASES))route=0;
    else if(!strcmp(url,BLOBS ID))route=1;
    else if(!strcmp(url,BLOBS PATCH_ID)){route=1;patch_requests++;}
    else {assert(!strcmp(url,BASE "test/PS4BACKUP.pkg"));route=2;cdn++;}
    return 1;
}
static int sceHttpAddRequestHeader(int r,const char *h,const char *v,int mode){
    assert(route==1 && r==1 && !mode && !strcmp(h,"Accept") && !strcmp(v,"application/vnd.github.raw+json"));
    raw++;
    return 0;
}
static int send_mock(void){
    if(route && scenario==TLS)return TLS_ERR;
    if(route==1 && scenario==RETRY)return -2;
    return 0;
}
static int read_mock(unsigned char *buf,size_t len){
    if(scenario==DROP && pos && route)return -42;
    size_t left=(route?sizeof pkg:strlen(notes))-pos;
    if(len>left)len=left;
    memcpy(buf,route?pkg+pos:(unsigned char*)notes+pos,len);
    if(route && scenario==CORRUPT && !pos)buf[500]^=1;
    pos+=len;
    return (int)len;
}
void log_msg(const char *fmt,...){
    va_list ap;va_start(ap,fmt);vsnprintf(last,sizeof last,fmt,ap);va_end(ap);
}
void notify_ps4(const char *fmt,...){
    assert(route && pos);
    if(!strcmp(fmt,"Загрузка обновления началась"))starts++;
    else {assert(!strcmp(fmt,"Обновление загружено") && (!access(PATH,F_OK) || !access(PATCH_PATH,F_OK)));ends++;}
}
void ui_set_progress(const char *t,const char *item,uint64_t done,uint64_t total){
    assert(t && done<=total);
    if(!strcmp(item,"Загрузка PKG") && done==sizeof pkg)full++;
}
static void check(int mode,int result,int mirrors,int releases,int start,int finish){
    scenario=mode;raw=cdn=starts=ends=full=0;
    Sha256 sha;unsigned char hash[32];char hex[65];UpdateOffer offer;
    sha_init(&sha);sha_add(&sha,pkg,sizeof pkg);sha_end(&sha,hash);
    for(int i=0;i<32;i++)snprintf(hex+i*2,3,"%02x",hash[i]);
    snprintf(notes,sizeof notes,"[{\"tag_name\":\"test\",\"assets\":[{\"name\":\"PS4BACKUP.pkg\","
        "\"size\":65536,\"digest\":\"sha256:%s\"}],\"body\":\"%s: %s\"}]",hex,
        mode==CURRENT?"01.35":"01.36",mode==LEGACY?"":"PKG-BLOB=" ID);
    assert(update_pkg_download(&offer,false)==result);
    assert(raw==mirrors && cdn==releases && starts==start && ends==finish);
    assert(access(PATH ".partial",F_OK)!=0);
    if(result==1 || result==0){
        assert(!strcmp(offer.path,PATH) && update_matches(offer.path,sizeof pkg,hex));
        assert(full==result);
    }else assert(!offer.path[0]);
    if(result<0){
        FILE *old=fopen(PATH,"rb");assert(old && getc(old)=='X');fclose(old);
    }
}
static void make_pkg(int patch){
    memset(pkg,0,sizeof pkg);
    memcpy(pkg,"\177CNT",4);pkg[0x77]=0x1a;pkg[0x78]=patch?0x68:0x0a;
    memcpy(pkg+0x40,"IV0000-CUSA99001_00-CUSTOMBACKUP0000",36);
    pkg[19]=patch?4:1;pkg[26]=1;
    unsigned char *table=pkg+256;
    table[2]=16;table[18]=4;table[22]=2;
    for(int i=1;i<=3;i++){
        unsigned char *entry=table+i*32;
        entry[2]=16;entry[3]=7+i;entry[18]=8+i;entry[23]=1;
    }
    unsigned char *s=pkg+1024;
    memcpy(s,"\0PSF",4);s[8]=96;s[12]=160;s[16]=4;
    const char *names[]={"TITLE_ID","CONTENT_ID","CATEGORY","APP_VER"};
    const char *values[]={"CUSA99001","IV0000-CUSA99001_00-CUSTOMBACKUP0000",patch?"gp":"gd","01.36"};
    for(int i=0;i<4;i++){
        unsigned char *e=s+20+i*16;
        e[0]=i*16;e[2]=4;e[3]=2;e[4]=strlen(values[i])+1;e[8]=64;e[12]=i*64;
        strcpy((char*)s+96+i*16,names[i]);
        strcpy((char*)s+160+i*64,values[i]);
    }
}
static void digest(char hex[65]){
    Sha256 sha;unsigned char hash[32];
    sha_init(&sha);sha_add(&sha,pkg,sizeof pkg);sha_end(&sha,hash);
    for(int i=0;i<32;i++)snprintf(hex+i*2,3,"%02x",hash[i]);
}
static void check_patch(void){
    UpdateOffer offer;
    char base[65],patch[65];
    make_pkg(0);digest(base);
    FILE *f=fopen(UPDATE_BASE,"wb");assert(f && fwrite(pkg,1,sizeof pkg,f)==sizeof pkg);fclose(f);
    make_pkg(1);digest(patch);
    snprintf(notes,sizeof notes,"[{\"tag_name\":\"test\",\"assets\":[{\"name\":\"PS4BACKUP_PATCH.pkg\","
        "\"size\":65536,\"digest\":\"sha256:%s\"},{\"name\": \"PS4BACKUP.pkg\",\"size\":65536,"
        "\"digest\":\"sha256:%s\"}],\"body\":\"01.36: PKG-BLOB=" ID " PATCH-BLOB=" PATCH_ID " PATCH-BASE=%s\"}]",patch,base,base);
    assert(update_pkg_download(&offer,false)==1 && offer.patch && patch_requests==1);
    assert(!strcmp(offer.path,PATCH_PATH) && !strcmp(offer.digest,patch));
    assert(update_pkg_download(&offer,false)==0 && offer.patch && patch_requests==1);
    make_pkg(0);
    assert(update_pkg_download(&offer,true)==1 && !offer.patch);
    assert(!unlink(UPDATE_BASE));
    assert(update_pkg_download(&offer,false)==0 && !offer.patch && patch_requests==1);
    puts("PASS: verified base prefers patch, distinct mirror and cache, forced full and missing base");
}
int main(void){
    ca_count=121;
    make_pkg(0);
    char url[256];
    assert(!mirror_url("\"body\":\"PKG-BLOB=" ID "/bad\"",false,url));
    assert(!mkdir(UPDATE_DIR1,0700));
    FILE *old=fopen(PATH,"wb");assert(old);putc('X',old);fclose(old);
    check(CURRENT,2,0,0,0,0);
    check(TLS,TLS_ERR,1,1,0,0);assert(strstr(last,"github.com HTTP 0: 0x8095F00C"));
    check(CORRUPT,-15,1,0,1,0);
    check(DROP,-42,1,0,1,0);
    check(OK,1,1,0,1,1);
    check(OK,0,0,0,0,0);
    pkg[512]++;
    check(RETRY,1,1,1,1,1);
    pkg[512]++;
    check(LEGACY,1,0,1,1,1);
    old=fopen(PATH ".partial","wb");assert(old);putc('U',old);fclose(old);
    pkg[512]++;
    UpdateOffer output;
    scenario=OK;
    assert(!unlink(PATH));
    assert(update_pkg_download(&output,false)==-15);
    old=fopen(PATH ".partial","rb");assert(old && getc(old)=='U');fclose(old);
    assert(access(PATH ".1.partial",F_OK)!=0);
    check_patch();
    puts("PASS: raw GitHub API, TLS rejection, interrupted/corrupt PKG, cache, fallback and notifications");
}
