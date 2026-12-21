#define _GNU_SOURCE
#include "restore.h"
#include "integrity.h"
#include "logger.h"
#include "fs_utils.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef RESTORE_PREFIX
#define RESTORE_PREFIX ""
#endif
#define DATA_ROOT RESTORE_PREFIX "/data"
#define USER_ROOT RESTORE_PREFIX "/user"
#define R restore
Restore restore;
static unsigned char chunk[512*1024];

static bool fail(const char *msg){
    snprintf(R.message,sizeof R.message,"%s",msg);
    R.failed=true;
    log_msg("%s",msg);
    return false;
}
static bool issue(const char *operation,const char *path){
    int e=errno?errno:EIO;
    snprintf(R.message,sizeof R.message,"%s   %s (%d)   %.110s",operation,error_name(e),e,path);
    R.failed=true;
    log_msg("%s",R.message);
    return false;
}

void restore_list(int source,const char *usb){
    char device[64];
    snprintf(device,sizeof device,"%s",usb);
    memset(&R,0,sizeof R);
    R.page=R_SLOTS;
    R.source=source;
    if(source>=2)strcpy(R.usb,device);
    errno=0;
    R.slots=source<2?scan_backups(local_archive(source==1),R.names,128):usb_slots(R.usb,R.names,128);
    if(errno)issue("Список",source<2?local_archive(source==1):R.usb);
    else if(!R.slots)strcpy(R.message,"Архивов с manifest.json нет. Выберите другой источник.");
}
static int compare_file(const void *x,const void *y){
    return strcmp(((const ViewFile*)x)->path,((const ViewFile*)y)->path);
}
static bool safe_path(const char *s){
    while(*s){
        size_t n=strcspn(s,"/");
        if(!n || n>255 || (n==1 && *s=='.') || (n==2 && !strncmp(s,"..",2)))return false;
        for(size_t i=0;i<n;i++)if((unsigned char)s[i]<32 || s[i]=='\\')return false;
        if(!s[n])return true;
        s+=n+1;
    }
    return false;
}
static int part_no(const char *s){
    size_t n=strlen(s);
    return n>8 && !strncmp(s+n-8,".part",5) && strspn(s+n-3,"0123456789")==3?atoi(s+n-3):-1;
}
// All components are checked without following symbolic links, including
// directories already present on a previous run. Never create mount roots.
static int parents(const char *path,bool create){
    char dir[1200];
    if(strlen(path)>=sizeof dir){errno=ENAMETOOLONG;return -1;}
    strcpy(dir,path);
    for(char *p=dir+1;*p;p++){
        if(*p!='/')continue;
        *p=0;
        struct stat st;
        if(readable_info(dir,&st)){
            if(errno!=ENOENT)return -1;
            if(!create)return 0;
            if(!strcmp(dir,USER_ROOT) || !strcmp(dir,DATA_ROOT))return -1;
            if(mkdir(dir,0700) && errno!=EEXIST)return -1;
            if(readable_info(dir,&st))return -1;
        }
        if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
        *p='/';
    }
    return 1;
}
static bool original(const char *rel,char *out,size_t cap){
    if(!strncmp(rel,"custom/",7))rel+=7;
    // Never redirect system snapshots, databases, executables or package
    // directories into the live system. Restore only an existing user's saves.
    const char *leaf=strrchr(rel,'/');
    if(!leaf || strcasestr(leaf,".db") || strcasestr(leaf,".sqlite"))return false;
    if(!strncmp(rel,"user/home/",10)){
        const char *uid=rel+10;
        size_t n=strspn(uid,"0123456789ABCDEFabcdef");
        if(!n || n>8 || uid[n]!='/' ||
           (strncmp(uid+n+1,"savedata/",9) && strncmp(uid+n+1,"savedata_meta/",14)))return false;
        char profile[256];
        snprintf(profile,sizeof profile,USER_ROOT "/home/%.*s",(int)n,uid);
        struct stat st;
        if(parents(profile,false)!=1 || readable_info(profile,&st) || !S_ISDIR(st.st_mode))return false;
    }else if(strncmp(rel,"user/av_contents/",17) && strncmp(rel,"data/PS4IMPORT/",15))return false;
    return snprintf(out,cap,RESTORE_PREFIX "/%s",rel)<(int)cap;
}
static bool allowed_target(RestoreFile *f,char path[1100]){
    const char *rel=view.rows[f->first].path;
    char logical[1024];
    strcpy(logical,rel);
    if(f->parts>1)logical[strlen(logical)-8]=0;
    if(!safe_path(logical))return false;
    if(R.target==R_ORIGINAL)return original(logical,path,1100);
    return snprintf(path,1100,"%s/%s",R.base,logical)<1100;
}
static bool can_continue(StockProgress cb,const char *label,uint64_t done,uint64_t total){
    if(!cb || cb(label,done,total))return true;
    errno=ECANCELED;
    return false;
}

// Stream the exact physical records authenticated by the V3 tree. A split
// file is written sequentially and read back with the same part boundaries.
static int stream(RestoreFile *f,int out,bool writing,uint64_t *done,StockProgress cb){
    int rc=0;
    for(int k=0;k<f->parts;k++){
        const ViewFile *v=&view.rows[f->first+k];
        int fd=out;
        if(writing){
            char from[1344];
            snprintf(from,sizeof from,"%s/%s",view.root,v->path);
            if(parents(from,false)!=1)return -1;
            fd=open(from,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
            if(fd<0)return -1;
            struct stat st;
            if(file_info(fd,&st) || !S_ISREG(st.st_mode) || (uint64_t)st.st_size!=v->bytes){
                close(fd);errno=EIO;return -1;
            }
        }
        Sha256 sha;sha_init(&sha);
        while(sha.len<v->bytes){
            uint64_t left=v->bytes-sha.len;
            ssize_t n=read(fd,chunk,left>sizeof chunk?sizeof chunk:(size_t)left);
            if(n<0 && errno==EINTR)continue;
            if(n<=0){if(!n)errno=EIO;rc=-1;break;}
            sha_add(&sha,chunk,(size_t)n);
            if(writing){
                for(ssize_t p=0;p<n;){
                    ssize_t w=write(out,chunk+p,(size_t)(n-p));
                    if(w<0 && errno==EINTR)continue;
                    if(w<=0){if(!w)errno=EIO;rc=-1;break;}
                    p+=w;
                }
                if(rc)break;
            }
            if(done)*done+=(uint64_t)n;
            if(!can_continue(cb,writing?"Запись":done?"Проверка записи":"Сравнение",
                done?*done:sha.len,done?R.bytes*2:v->bytes)){rc=-1;break;}
        }
        if(writing){
            int saved=errno;
            if(close(fd) && !rc)return -1;
            errno=saved;
        }
        if(rc)return rc;
        unsigned char h[32];sha_end(&sha,h);
        if(memcmp(h,v->hash,32)){errno=EIO;return 1;}
    }
    return 0;
}
static int classify(RestoreFile *f,StockProgress progress){
    int p=parents(f->target,false);
    if(p<0)return R_UNREADABLE;
    if(!p)return R_NEW;
    int fd=open(f->target,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return errno==ENOENT?R_NEW:R_UNREADABLE;
    struct stat st;
    int state=R_UNREADABLE;
    if(!file_info(fd,&st) && S_ISREG(st.st_mode)){
        if((uint64_t)st.st_size!=f->bytes)state=R_CONFLICT;
        else{
            int rc=stream(f,fd,false,NULL,progress);
            if(!rc)state=R_DUP;
            else if(rc>0)state=R_CONFLICT;
        }
    }
    int e=errno;
    close(fd);
    if(e==ECANCELED && state==R_UNREADABLE)return -1;
    return state;
}
static void recount(void){
    R.chosen=0;R.bytes=0;
    for(int i=0;i<R.count;i++)if(R.files[i].pick){
        R.chosen++;
        R.bytes+=R.files[i].bytes;
    }
}
static bool absent(const char *path){
    struct stat st;
    return parents(path,false)>=0 && readable_info(path,&st)!=0 && errno==ENOENT;
}
static int alternate(RestoreFile *f,StockProgress progress){
    size_t len=strlen(f->target);
    for(int n=1;n<1000;n++){
        int used=snprintf(f->target+len,sizeof f->target-len,".restored-%03d",n);
        if(used<0 || (size_t)used>=sizeof f->target-len)return R_UNREADABLE;
        errno=0;
        int state=classify(f,progress);
        if(state==R_NEW)return R_CONFLICT;
        if(state!=R_CONFLICT)return state;
    }
    return R_UNREADABLE;
}
bool restore_plan(StockProgress progress){
    R.count=R.chosen=R.cursor=R.duplicates=R.conflicts=R.blocked=R.written=0;
    R.failed=false;R.message[0]=0;
    if(R.slot<0 || R.slot>=R.slots)return fail("Выберите архив");
    const char *slot=R.names[R.slot];
    if(!restore_view(R.usb,slot,R.source==1,progress)){
        if(errno==ECANCELED)return fail("Проверка отменена");
        if(view.legacy)return fail("Архив V2 без контрольной суммы. Доступен только просмотр.");
        if(view.total>VIEW_LIMIT)return fail("Больше 4096 файлов. Восстановление не начато.");
        return fail("Ошибка чтения архива V3 или SHA-256. Проверьте источник.");
    }
    if(R.target==R_ORIGINAL)strcpy(R.base,"Исходные папки сохранений, медиа и PS4IMPORT");
    else snprintf(R.base,sizeof R.base,"%s/PS4RESTORE/%s",R.target==R_DATA?DATA_ROOT:USER_ROOT,slot);
    qsort(view.rows,view.count,sizeof view.rows[0],compare_file);
    for(int i=0;i<view.count;){
        RestoreFile *f=&R.files[R.count];
        memset(f,0,sizeof *f);
        f->first=i;f->parts=1;f->bytes=view.rows[i].bytes;
        const char *name=view.rows[i].path;
        if(!safe_path(name))return fail("Некорректное имя файла");
        int part=part_no(name);
        if(part>=0){
            if(part!=0)return fail("Нарушена нумерация частей");
            size_t prefix=strlen(name)-3;
            while(i+f->parts<view.count){
                ViewFile *v=&view.rows[i+f->parts];
                if(strncmp(name,v->path,prefix) || part_no(v->path)!=f->parts)break;
                f->bytes+=v->bytes;f->parts++;
            }
            if(f->parts<2 || f->bytes<=FAT32_SPLIT_CHUNK_SIZE)return fail("Неполный или неоднозначный набор .part");
            for(int j=0;j<f->parts;j++){
                uint64_t b=view.rows[i+j].bytes;
                if(!b || (j+1<f->parts && b+4194304ULL<=FAT32_SPLIT_CHUNK_SIZE))
                    return fail("Неверный размер части архива");
            }
        }
        i+=f->parts;
        if(!allowed_target(f,f->target)){f->status=R_LOCKED;R.blocked++;}
        else{
            errno=0;
            int state=classify(f,progress);
            if(state==R_CONFLICT)state=alternate(f,progress);
            if(state<0)return fail("Сравнение отменено");
            f->status=state;
            if(state==R_DUP)R.duplicates++;
            if(state==R_CONFLICT)R.conflicts++;
            if(state==R_UNREADABLE)R.blocked++;
            f->pick=state==R_NEW;
        }
        R.count++;
    }
    recount();
    return true;
}
void restore_select(int row){
    R.message[0]=0;R.failed=false;
    for(int i=0;i<R.count;i++){
        RestoreFile *f=&R.files[i];
        if(row==-1 && f->status==R_NEW)f->pick=true;
        if(row==-2)f->pick=false;
        if(row==i && (f->status==R_NEW || f->status==R_CONFLICT))f->pick=!f->pick;
    }
    recount();
}

static bool check_space(void){
    R.unknown=false;
    uint64_t need[2]={0};
    bool used[2]={false};
    for(int i=0;i<R.count;i++)if(R.files[i].pick){
        int root=!strncmp(R.files[i].target,USER_ROOT "/",strlen(USER_ROOT)+1);
        need[root]+=R.files[i].bytes;used[root]=true;
    }
    for(int i=0;i<2;i++)if(used[i]){
        uint64_t free_bytes=get_free_space(i?USER_ROOT:DATA_ROOT);
        if(errno)R.unknown=true;
        else if(free_bytes<need[i] || free_bytes-need[i]<64ULL*1024*1024)
            return fail("Недостаточно места с резервом 64 МиБ");
    }
    return true;
}
bool restore_review(void){
    R.failed=false;R.message[0]=0;
    if(!R.chosen)return fail("Нет выбранных файлов. Совпадающие копии пропускаются.");
    for(int i=0;i<R.count;i++){
        RestoreFile *f=&R.files[i];
        if(!f->pick)continue;
        if(!absent(f->target))return fail("Назначение изменилось. Повторите просмотр.");
        for(int j=0;j<i;j++)if(R.files[j].pick && !strcasecmp(f->target,R.files[j].target))
            return fail("Два файла с одним назначением. Снимите одну отметку.");
    }
    return check_space();
}

// Roll back only files created by this invocation. Existing files are never
// opened for writing, including when a conflict appears after confirmation.
static struct stat created[VIEW_LIMIT];
static bool owned[VIEW_LIMIT];
static bool rollback(void){
    bool ok=true;
    for(int i=R.count-1;i>=0;i--)if(owned[i]){
        struct stat st;
        const char *p=R.files[i].target;
        if(parents(p,false)!=1 || readable_info(p,&st) ||
           st.st_dev!=created[i].st_dev || st.st_ino!=created[i].st_ino || unlink(p)){
            log_msg("Не удалён новый файл %s",p);ok=false;
        }else owned[i]=false;
    }
    return ok;
}
bool restore_apply(StockProgress progress){
    bool accepted_unknown=R.unknown;
    if(R.page!=R_CONFIRM || !restore_review())return false;
    if(R.unknown && !accepted_unknown)return fail("Свободное место теперь неизвестно. Проверьте снова.");
    R.page=R_WRITE;
    memset(owned,0,sizeof owned);
    if(!restore_recheck(progress))
        return fail(errno==ECANCELED?"Проверка отменена":"Архив изменился или недоступен. Запись отменена.");
    uint64_t done=0;
    for(int i=0;i<R.count;i++){
        RestoreFile *f=&R.files[i];
        if(!f->pick)continue;
        if(!can_continue(progress,"Запись",done,R.bytes*2))goto error;
        if(R.target==R_ORIGINAL){
            char dst[1100];
            if(!allowed_target(f,dst)){errno=EPERM;goto error;}
        }
        if(parents(f->target,true)!=1)goto error;
        int fd=open(f->target,O_CREAT|O_EXCL|O_RDWR|O_NOFOLLOW,0600);
        if(fd<0)goto error;
        if(file_info(fd,&created[i])){
            close(fd);fail("Ошибка проверки нового файла. Проверьте журнал.");
            log_msg("Проверьте %s",f->target);
            goto undo;
        }
        owned[i]=true;
        int rc=stream(f,fd,true,&done,progress);
        if(!rc && (fsync(fd) || lseek(fd,0,SEEK_SET)!=0))rc=-1;
        if(!rc)rc=stream(f,fd,false,&done,progress);
        if(close(fd) && !rc)rc=-1;
        if(rc)goto error;
        struct stat check;
        if(readable_info(f->target,&check))goto error;
        if(check.st_dev!=created[i].st_dev || check.st_ino!=created[i].st_ino ||
           (uint64_t)check.st_size!=f->bytes){errno=EIO;goto error;}
        R.written++;
        continue;
error:
        if(errno==ECANCELED)fail("Восстановление отменено");
        else issue("Ошибка восстановления",f->target);
undo:
        if(!rollback())fail("Откат неполный. Проверьте журнал и папку назначения.");
        R.written=0;
        return false;
    }
    snprintf(R.message,sizeof R.message,"Восстановлено файлов %d. SHA-256 совпадает.",R.written);
    return true;
}
