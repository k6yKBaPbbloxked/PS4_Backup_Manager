#include "update_pkg.h"
#include "update_version.h"
#include "fs_utils.h"
#include "integrity.h"
#include <orbis/AppInstUtil.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#define CID "IV0000-CUSA99001_00-CUSTOMBACKUP0000"
#ifndef APP_VERSION
#define APP_VERSION "00.00"
#endif

bool update_matches(const char *path,uint64_t size,const char *digest){
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return false;
    struct stat st;
    bool ok=!file_info(fd,&st) && S_ISREG(st.st_mode) && size && (uint64_t)st.st_size==size;
    Sha256 sha;sha_init(&sha);
    unsigned char buf[16384],hash[32];
    while(ok && sha.len<size){
        ssize_t n=read(fd,buf,sizeof buf);
        if(n<0 && errno==EINTR)continue;
        if(n<=0){ok=false;break;}
        sha_add(&sha,buf,(size_t)n);
    }
    close(fd);
    if(!ok || sha.len!=size)return false;
    sha_end(&sha,hash);
    char hex[65];
    for(int i=0;i<32;i++)snprintf(hex+i*2,3,"%02x",hash[i]);
    return !strcmp(hex,digest);
}

bool update_base_matches(const char *digest){
    struct stat st;
    return digest && strlen(digest)==64 && !readable_info(UPDATE_BASE,&st) &&
           S_ISREG(st.st_mode) && st.st_size>=65536 && st.st_size<=67108864 &&
           update_matches(UPDATE_BASE,st.st_size,digest);
}

static uint32_t be(const unsigned char *p){
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}
static uint32_t le(const unsigned char *p){
    return (uint32_t)p[3]<<24 | (uint32_t)p[2]<<16 | (uint32_t)p[1]<<8 | p[0];
}
static bool check_sfo(const unsigned char *p,size_t n,const UpdateOffer *o){
    if(n<20 || memcmp(p,"\0PSF",4))return false;
    size_t names=le(p+8),values=le(p+12),count=le(p+16);
    if(names<20 || names>values || values>n || count>(names-20)/16)return false;
    const char *keys[]={"TITLE_ID","CONTENT_ID","CATEGORY","APP_VER"};
    const char *expected[]={"CUSA99001",CID,o->patch?"gp":"gd",o->version};
    unsigned found=0;
    for(size_t i=0;i<count;i++){
        const unsigned char *e=p+20+i*16;
        size_t k=names+e[0]+256u*e[1],v=values+le(e+12),len=le(e+4);
        if(k>=values || !memchr(p+k,0,values-k) || v>=n || len>n-v)return false;
        for(int j=0;j<4;j++)if(!strcmp((const char*)p+k,keys[j])){
            if((found&(1u<<j)) || e[2]!=4 || e[3]!=2 ||
               len!=strlen(expected[j])+1 || memcmp(p+v,expected[j],len))return false;
            found|=1u<<j;
        }
    }
    return found==15;
}
bool update_identity(const char *path,const UpdateOffer *o){
    if(!o || !update_version_valid(o->version) || o->version[5] ||
       strcmp(o->version,APP_VERSION)<=0)return false;
    unsigned char head[128],row[32],sfo[8192];
    FILE *f=fopen(path,"rb");if(!f)return false;
    bool ok=false;
    if(fread(head,1,sizeof head,f)!=sizeof head || memcmp(head,"\177CNT",4) ||
       memcmp(head+64,CID,sizeof CID) || be(head+0x74)!=0x1a ||
       be(head+0x78)!=(o->patch?0x68000000u:0x0a000000u))goto done;
    uint32_t n=be(head+16),table=be(head+24),off=0,len=0;
    unsigned playgo=0;
    if(n>128 || table+32ULL*n>o->size || fseek(f,table,SEEK_SET))goto done;
    for(unsigned i=0;i<n;i++){
        if(fread(row,1,32,f)!=32)goto done;
        uint32_t id=be(row),at=be(row+16),sz=be(row+20);
        if((uint64_t)at+sz>o->size)goto done;
        if(id==0x1000){
            if(off || !at || !sz || sz>sizeof sfo)goto done;
            off=at;len=sz;
        }
        if(id>=0x1008 && id<=0x100a && sz)playgo|=1u<<(id-0x1008);
    }
    ok=off && (!o->patch || playgo==7) && !fseek(f,off,SEEK_SET) &&
       fread(sfo,1,len,f)==len && check_sfo(sfo,len,o);
done:
    fclose(f);
    return ok;
}
int update_pkg_install(const UpdateOffer *o){
    if(!o || !o->path[0] || !update_matches(o->path,o->size,o->digest) ||
       !update_identity(o->path,o))return -16;
    if(o->patch && !update_base_matches(o->base))return -21;
    int rc=sceAppInstUtilInitialize();if(rc)return rc;
    char id[16]={0};int is_app=0;
    rc=sceAppInstUtilGetTitleIdFromPkg(o->path,id,&is_app);
    if(!rc && memcmp(id,"CUSA99001",10))rc=-16;
    if(!rc)rc=sceAppInstUtilAppInstallPkg(o->path,NULL);
    sceAppInstUtilTerminate();
    return rc;
}
