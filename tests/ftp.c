#include "ftp_import.h"
#include "fs_utils.h"
#include <assert.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
DIR *open_folder(const char *p){
    assert(!strcmp(p,"exchange"));
    return opendir(".");
}
int file_info(int fd,struct stat *st){return fstat(fd,st);}
uint64_t get_free_space(const char *p){errno=0;return getenv("LOW_SPACE")?1:UINT64_MAX;}
static bool progress(uint64_t done,uint64_t total){
    assert(done<=total);
    return !getenv("CANCEL") || !done;
}
int main(int argc,char **argv){
    char status[160];
    if(argc>1){
        ftp_listing.count=1;
        ftp_listing.details=getenv("DETAILS")!=NULL;
        strcpy(ftp_listing.rows[0],argv[1]);
        bool copied=ftp_copy(0,status,sizeof status,progress);
        printf("%d %s\n",copied,status);
        return 0;
    }
    bool ok=ftp_import_list(status,sizeof status);
    printf("%d %d %d %d %s\n",ok,ftp_listing.count,ftp_listing.partial,ftp_listing.details,status);
    for(int i=0;i<ftp_listing.count;i++)puts(ftp_listing.rows[i]);
}
