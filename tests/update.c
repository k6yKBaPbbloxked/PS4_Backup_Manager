// Exercise the real metadata, SHA and install path. Only system calls are mocked.
#include "update_pkg.h"
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static int installs,submit,initializations,terminations;
static const char *title="CUSA99001";
int32_t sceAppInstUtilInitialize(void){initializations++;return 0;}
int32_t sceAppInstUtilTerminate(void){terminations++;return 0;}
int32_t sceAppInstUtilGetTitleIdFromPkg(const char*p,char*id,int32_t*app){
    strcpy(id,title);*app=strstr(p,"PATCH")==NULL;return 0;
}
int32_t sceAppInstUtilAppInstallPkg(const char*p,void*r){assert(p && !r);installs++;return submit;}
int readable_info(const char*p,struct stat*s){return lstat(p,s);}
int file_info(int fd,struct stat*s){return fstat(fd,s);}

int main(int argc,char **argv){
    assert(argc==7);
    UpdateOffer offer={0};
    strcpy(offer.base,argv[1]);strcpy(offer.version,argv[2]);
    for(int patch=0;patch<2;patch++){
        strcpy(offer.path,argv[3+patch*2]);strcpy(offer.digest,argv[4+patch*2]);
        struct stat st;assert(!stat(offer.path,&st));offer.size=st.st_size;
        offer.patch=patch;
        assert(update_identity(offer.path,&offer));
        submit=0;assert(!update_pkg_install(&offer));
        submit=(int32_t)0x80990050;
        assert(update_pkg_install(&offer)==submit);
        title="CUSA99999";assert(update_pkg_install(&offer)==-16);title="CUSA99001";
        offer.patch=!patch;assert(update_pkg_install(&offer)==-16);offer.patch=patch;
        offer.digest[0]='X';assert(update_pkg_install(&offer)==-16);
        strcpy(offer.digest,argv[4+patch*2]);
        strcpy(offer.version,"01.39");assert(update_pkg_install(&offer)==-16);
        strcpy(offer.version,argv[2]);
    }
    offer.base[0]='X';assert(update_pkg_install(&offer)==-21);
    assert(installs==4 && initializations==6 && terminations==6);
    puts("PASS: built full and patch accepted by updater, wrong title, base, hash, version, type and installer refusal");
}
