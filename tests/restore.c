#include "restore.h"
#include "fs_utils.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#define R restore
#define SLOT "20261110_1234_00"
#define OUT RESTORE_PREFIX "/data/PS4RESTORE/" SLOT
#define MEDIA RESTORE_PREFIX "/user/av_contents/"
static int space;
int __real_statfs(const char*,struct statfs*);
int __wrap_statfs(const char *p,struct statfs *s){
    if(space==1){errno=EACCES;return -1;}
    if(space==2){s->f_bsize=4096;s->f_bavail=0;return 0;}
    return __real_statfs(p,s);
}
void log_msg(const char *fmt,...){(void)fmt;}
void ui_set_progress(const char *a,const char *b,uint64_t d,uint64_t t){
    (void)a;(void)b;(void)d;(void)t;
}
static void put(const char *p,const char *s){
    FILE *f=fopen(p,"wb");assert(f);fputs(s,f);assert(!fclose(f));
}
static int find(const char *s){
    for(int i=0;i<R.count;i++)if(strstr(R.files[i].target,s))return i;
    assert(0);
    return 0;
}
static bool abort_write(const char *msg,uint64_t done,uint64_t total){
    (void)total;
    return strcmp(msg,"Запись") || done<1048576;
}
static void confirm(void){
    assert(restore_review());
    R.page=R_CONFIRM;
}
int main(void){
    restore_list(1,"");
    assert(R.slots==1 && !restore_plan(NULL));
    restore_list(0,"");
    assert(R.slots==1 && restore_plan(NULL) && R.count==9 && R.chosen==9);
    assert(!restore_apply(NULL));
    assert(!path_exists(OUT));
    confirm();
    assert(!restore_apply(abort_write));
    assert(!path_exists(OUT "/custom/data/PS4IMPORT/empty"));
    assert(!path_exists(OUT "/system_data_ref/mms/app.db"));
    assert(!path_exists(OUT "/user/av_contents/m.mp4"));
    assert(restore_plan(NULL));
    space=2;assert(!restore_review());
    space=0;confirm();space=1;assert(!restore_apply(NULL));
    confirm();assert(R.unknown && restore_apply(NULL) && R.written==9);
    space=0;
    assert(restore_plan(NULL) && R.duplicates==9 && !R.chosen && !restore_review());
    assert(!unlink(OUT "/user/app/TITLE/app.pkg"));
    assert(restore_plan(NULL) && R.chosen==1);
    confirm();
    put(OUT "/user/app/TITLE/app.pkg","raced");
    assert(!restore_apply(NULL) && get_file_size(OUT "/user/app/TITLE/app.pkg")==5);
    restore_list(2,"usb");
    R.target=R_USER;
    assert(restore_plan(NULL));
    confirm();
    put("usb/PS4/EXPORT/BACKUP/" SLOT "/user/app/TITLE/app.pkg","changed");
    assert(!restore_apply(NULL));
    assert(!path_exists(RESTORE_PREFIX "/user/PS4RESTORE"));
    put("usb/PS4/EXPORT/BACKUP/" SLOT "/user/app/TITLE/app.pkg","package");
    R.target=R_ORIGINAL;
    assert(!mkdir(MEDIA,0700));
    put(MEDIA "shot.png","old");
    assert(restore_plan(NULL) && R.conflicts==1 && R.blocked==4 && R.chosen==4);
    int conflict=find("shot.png");
    assert(!R.files[conflict].pick && strstr(R.files[conflict].target,".restored-001"));
    restore_select(-2);assert(!R.chosen);
    restore_select(conflict);confirm();
    assert(restore_apply(NULL) && R.written==1);
    assert(restore_plan(NULL));
    assert(R.duplicates==1 && R.conflicts==0);
    put(MEDIA "shot.png.restored-001","alt");
    assert(restore_plan(NULL) && R.conflicts==1);
    assert(strstr(R.files[find("shot.png")].target,".restored-002"));
    put(MEDIA "shot.png.restored-001","new");
    assert(restore_plan(NULL) && R.duplicates==1);
    restore_select(-1);
    assert(!R.files[find("shot.png")].pick);
    confirm();assert(restore_apply(NULL) && R.written==4);
    assert(restore_plan(NULL) && R.duplicates==5 && !R.chosen);
    assert(!symlink(RESTORE_PREFIX "/user", RESTORE_PREFIX "/user/PS4RESTORE"));
    R.target=R_USER;
    assert(restore_plan(NULL) && R.blocked==R.count && !R.chosen);
    assert(!unlink(RESTORE_PREFIX "/user/PS4RESTORE"));
    assert(restore_plan(NULL));confirm();
    put("usb/PS4/EXPORT/BACKUP/" SLOT "/manifest.json","invalid");
    assert(!restore_apply(NULL) && !restore_plan(NULL));
    puts("PASS: restore V3 local/USB, selection, split join, protected roots, SHA, duplicate, conflict, symlink, cancellation, rollback, stale preview and disk space");
}
