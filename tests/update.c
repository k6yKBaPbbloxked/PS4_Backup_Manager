#include "update_pkg.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
static int installs;
static int installed_is_app=1;
int32_t sceAppInstUtilInitialize(void){return 0;}
int32_t sceAppInstUtilTerminate(void){return 0;}
int32_t sceAppInstUtilGetTitleIdFromPkg(const char*p,char*id,int32_t*app){(void)p;strcpy(id,"CUSA99001");*app=installed_is_app;return 0;}
int32_t sceAppInstUtilAppInstallPkg(const char*p,void*r){(void)p;(void)r;installs++;return 0;}
int readable_info(const char*p,struct stat*s){return stat(p,s);}
int main(void){
 char path[128];assert(!update_pkg_find(path,sizeof path));
 assert(!mkdir(UPDATE_DIR1,0700));
 unsigned char h[0x10000]={0};memcpy(h,"\177CNT",4);
 h[0x77]=0x1a;
 memcpy(h+0x40,"IV0000-CUSA99001_00-CUSTOMBACKUP0000",36);
 FILE*f=fopen(UPDATE_DIR1 "/PS4BACKUP.pkg","wb");assert(f);assert(fwrite(h,1,sizeof h,f)==sizeof h);fclose(f);
 assert(update_pkg_find(path,sizeof path));assert(!update_pkg_install(path) && installs==1);
 h[0x77]=0x1e;installed_is_app=0;
 f=fopen(UPDATE_DIR1 "/PS4BACKUP_PATCH.pkg","wb");assert(f);assert(fwrite(h,1,sizeof h,f)==sizeof h);fclose(f);
 assert(update_pkg_find(path,sizeof path) && !strstr(path,"PATCH.pkg"));
 assert(update_pkg_install(UPDATE_DIR1 "/PS4BACKUP_PATCH.pkg")<0 && installs==1);
 h[0x41]='X';f=fopen(path,"wb");assert(f);fwrite(h,1,sizeof h,f);fclose(f);
 assert(!update_pkg_find(path,sizeof path));
 assert(update_pkg_install(UPDATE_DIR1 "/PS4BACKUP_PATCH.pkg")<0 && installs==1);
 puts("PASS: full update identity, reject incompatible patch and corrupt package");
}
