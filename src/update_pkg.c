#include "update_pkg.h"
#include "fs_utils.h"
#include <orbis/AppInstUtil.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>

#define TARGET_CONTENT_ID "IV0000-CUSA99001_00-CUSTOMBACKUP0000"
static const char *paths[]={UPDATE_DIR1 "/PS4BACKUP_PATCH.pkg",UPDATE_DIR2 "/PS4BACKUP_PATCH.pkg",
                           UPDATE_DIR1 "/PS4BACKUP.pkg",UPDATE_DIR2 "/PS4BACKUP.pkg"};
static int valid(const char *path){
    struct stat st; unsigned char head[0x80];
    if(readable_info(path,&st) || !S_ISREG(st.st_mode) || st.st_size<0x10000)return 0;
    FILE *f=fopen(path,"rb");if(!f)return 0;
    int ok=fread(head,1,sizeof head,f)==sizeof head;
    fclose(f);
    unsigned type=(unsigned)head[0x74]<<24 | (unsigned)head[0x75]<<16 |
                  (unsigned)head[0x76]<<8 | head[0x77];
    return ok && !memcmp(head,"\177CNT",4) && (type==0x1a || type==0x1e) &&
        !memcmp(head+0x40,TARGET_CONTENT_ID,strlen(TARGET_CONTENT_ID)) &&
        head[0x40+strlen(TARGET_CONTENT_ID)]==0;
}
int update_pkg_find(char *out,size_t cap){
    out[0]=0;
    for(unsigned i=0;i<sizeof paths/sizeof *paths;i++)if(valid(paths[i])){
        if(strlen(paths[i])+1>cap)return 0;
        strcpy(out,paths[i]);return 1;
    }
    for(int type=0;type<2;type++)for(int i=0;i<8;i++){
        char path[160];
        snprintf(path,sizeof path,"/mnt/usb%d/%s",i,type?"PS4BACKUP.pkg":"PS4BACKUP_PATCH.pkg");
        if(valid(path) && strlen(path)+1<=cap){strcpy(out,path);return 1;}
    }
    return 0;
}
int update_pkg_install(const char *path){
    if(!path || !valid(path))return -1;
    int rc=sceAppInstUtilInitialize();if(rc<0)return rc;
    char id[16]={0};int is_app=0;
    rc=sceAppInstUtilGetTitleIdFromPkg(path,id,&is_app);
    if(rc>=0 && strcmp(id,"CUSA99001"))rc=-1;
    if(rc>=0)rc=sceAppInstUtilAppInstallPkg(path,NULL);
    sceAppInstUtilTerminate();
    return rc;
}
