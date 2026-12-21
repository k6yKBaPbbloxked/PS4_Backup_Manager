#include "toolset.h"
#include "fs_utils.h"
#include "integrity.h"
#include "sqlite3.h"
#include <errno.h>
#include <fcntl.h>
#include <orbis/Pad.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

TsState ts;
const char *const ts_names[]={"app.db","addcont.db","av_content_bg.db"};

// SQLite uses the built-in memdb VFS. The underlying OS has no file access.
static int no_open(sqlite3_vfs *v,const char *s,sqlite3_file *f,int flags,int *out){
    (void)v;(void)s;(void)flags;(void)out;
    f->pMethods=NULL;
    return SQLITE_CANTOPEN;
}
static int random_seed(sqlite3_vfs *v,int n,char *out){
    (void)v;memset(out,0,n);return 0;
}
static int no_clock(sqlite3_vfs *v,sqlite3_int64 *t){
    (void)v;*t=0;return SQLITE_ERROR;
}
int sqlite3_os_init(void){
    static sqlite3_vfs stub={.iVersion=2,.szOsFile=sizeof(sqlite3_file),.mxPathname=512,
        .zName="offline",.xOpen=no_open,.xRandomness=random_seed,.xCurrentTimeInt64=no_clock};
    return sqlite3_vfs_register(&stub,1);
}
int sqlite3_os_end(void){return SQLITE_OK;}

static bool date_ok(const char *s){
    if(strlen(s)!=8 || strspn(s,"0123456789")!=8)return false;
    int n=atoi(s),year=n/10000,month=n/100%100,day=n%100;
    static const int days[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    bool leap=year%4==0 && (year%100!=0 || year%400==0);
    return year && month>=1 && month<=12 && day>=1 && day<=days[month]+(month==2 && leap);
}
void ts_scan(const char *root){
    memset(&ts,0,sizeof ts);
    ts.page=TS_LIST;
    if(strlen(root)>=sizeof ts.root){ts.error=ENAMETOOLONG;return;}
    strcpy(ts.root,root);
    DIR *d=open_folder(root);
    if(!d){ts.error=errno;return;}
    for(;;){
        errno=0;
        struct dirent *e=readdir(d);
        if(!e){if(errno)ts.error=errno;break;}
        if(!date_ok(e->d_name))continue;
        char path[224];
        snprintf(path,sizeof path,"%s/%.8s",root,e->d_name);
        struct stat st;
        if(readable_info(path,&st)){
            if(errno!=ELOOP && !ts.error)ts.error=errno;
            continue;
        }
        if(!S_ISDIR(st.st_mode))continue;
        // Keep the most recent dates even when the directory is unsorted.
        int i=ts.count;
        if(i==TS_DATES){
            ts.limited=true;
            if(strcmp(e->d_name,ts.dates[--i])<=0)continue;
        }else ts.count++;
        while(i>0 && strcmp(e->d_name,ts.dates[i-1])>0){
            memcpy(ts.dates[i],ts.dates[i-1],9);i--;
        }
        memcpy(ts.dates[i],e->d_name,9);
    }
    closedir(d);
}

static const char *const queries[]={
    "SELECT max(CASE WHEN key='TITLE' THEN val END),titleId,"
    " max(CASE WHEN key='CONTENT_ID' AND typeof(val)='text' THEN val END),"
    " max(CASE WHEN key='_org_path' THEN val END)"
    " FROM tbl_appinfo WHERE key IN ('TITLE','CONTENT_ID','_org_path')"
    " GROUP BY titleId ORDER BY 1 COLLATE NOCASE,2",
    // The same title_id can refer to several themes. Keep every content_id.
    "SELECT coalesce(nullif(titles_RUSSIAN,''),title),title_id,content_id,dir_name"
    " FROM addcont ORDER BY 1 COLLATE NOCASE,3",
    "SELECT title,appli_title_id,generator_title_id,content_path"
    " FROM tbl_PhotoVideo_Bg ORDER BY bg_mrid DESC"
};
static void field(sqlite3_stmt *st,int col,char *out,size_t cap){
    const unsigned char *s=sqlite3_column_text(st,col);
    if(!s)return;
    size_t n=strnlen((const char *)s,cap);
    if(n==cap){
        --n;
        while(n && (s[n]&0xc0)==0x80)--n;
    }
    memcpy(out,s,n);out[n]=0;
}
static int stop_query(void *arg){
    int *remaining=arg;
    return --*remaining<=0;
}
static const char *read_catalog(sqlite3 *db,int kind,TsFile *file){
    int budget=5000;
    sqlite3_progress_handler(db,10000,stop_query,&budget);
    sqlite3_stmt *q=NULL;
    const char *err=NULL;
    int rc=sqlite3_prepare_v2(db,"PRAGMA integrity_check(1)",-1,&q,NULL);
    if(rc==SQLITE_OK)rc=sqlite3_step(q);
    const unsigned char *check=rc==SQLITE_ROW?sqlite3_column_text(q,0):NULL;
    if(!check || strcmp((const char*)check,"ok"))err="Ошибка проверки SQLite";
    sqlite3_finalize(q);
    if(!err){
        rc=sqlite3_prepare_v2(db,queries[kind],-1,&q,NULL);
        if(rc!=SQLITE_OK)err="Неизвестная структура базы";
        else {
            while((rc=sqlite3_step(q))==SQLITE_ROW){
                if(file->count==TS_ROWS){file->limited=true;break;}
                TsRow *r=&file->rows[file->count++];
                field(q,0,r->title,sizeof r->title);
                field(q,1,r->id,sizeof r->id);
                field(q,2,r->content,sizeof r->content);
                field(q,3,r->detail,sizeof r->detail);
            }
            if(rc!=SQLITE_DONE && !file->limited)err="Ошибка чтения данных";
        }
        sqlite3_finalize(q);
    }
    sqlite3_progress_handler(db,0,NULL,NULL);
    if(rc==SQLITE_INTERRUPT)return "Лимит времени проверки";
    if(rc==SQLITE_NOMEM)return "Недостаточно памяти";
    return err;
}

static void io_error(TsFile *f,int e){
    snprintf(f->error,sizeof f->error,"%s (%d)",error_name(e),e);
}
static void inspect(const char *dir,int kind,TsFile *f){
    char path[256];
    snprintf(path,sizeof path,"%s/%s",dir,ts_names[kind]);
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0){io_error(f,errno);return;}
    struct stat st;
    const char *err=NULL;
    unsigned char *data=NULL;
    sqlite3 *db=NULL;
    if(file_info(fd,&st)){io_error(f,errno);goto done;}
    if(!S_ISREG(st.st_mode)){err="Не обычный файл";goto done;}
    f->bytes=st.st_size;
    if(f->bytes<512){err="Пустой или короткий файл";goto done;}
    if(f->bytes>64u*1024*1024){err="Больше 64 МиБ";goto done;}
    data=malloc(f->bytes);
    if(!data){err="Недостаточно памяти";goto done;}
    size_t n=0;
    while(n<f->bytes){
        ssize_t got=read(fd,data+n,f->bytes-n);
        if(got<0 && errno==EINTR)continue;
        if(got<=0){io_error(f,got?errno:EIO);goto done;}
        n+=(size_t)got;
    }
    unsigned char extra;
    if(read(fd,&extra,1)!=0){err="Размер изменился";goto done;}
    if(memcmp(data,"SQLite format 3",16)){err="Неверный заголовок SQLite";goto done;}
    unsigned page=data[16]*256u+data[17];
    if(page==1)page=65536;
    if(page<512 || (page&(page-1)) || n%page){err="Неполная страница SQLite";goto done;}
    if(data[18]!=1 || data[19]!=1){err="Нужна автономная база без WAL";goto done;}
    Sha256 sha;
    unsigned char hash[32];
    sha_init(&sha);sha_add(&sha,data,n);sha_end(&sha,hash);
    for(int i=0;i<32;i++)snprintf(f->digest+2*i,3,"%02x",hash[i]);
    if(sqlite3_open(":memory:",&db)!=SQLITE_OK){err="Ошибка запуска SQLite";goto done;}
    sqlite3_limit(db,SQLITE_LIMIT_LENGTH,4*1024*1024);
    sqlite3_db_config(db,SQLITE_DBCONFIG_DEFENSIVE,1,NULL);
    if(sqlite3_deserialize(db,"main",data,n,n,SQLITE_DESERIALIZE_READONLY)!=SQLITE_OK ||
       sqlite3_exec(db,"PRAGMA query_only=ON",NULL,NULL,NULL)!=SQLITE_OK){
        err="Ошибка открытия SQLite";goto done;
    }
    err=read_catalog(db,kind,f);
done:
    if(db)sqlite3_close(db);
    free(data);
    close(fd);
    if(err){f->count=0;snprintf(f->error,sizeof f->error,"%s",err);}
}

void ts_preview(void){
    if(ts.selected<0 || ts.selected>=ts.count)return;
    char dir[224];
    snprintf(dir,sizeof dir,"%s/%s",ts.root,ts.dates[ts.selected]);
    memset(ts.db,0,sizeof ts.db);
    ts.kind=ts.row=0;
    DIR *d=open_folder(dir);
    if(!d){
        int code=errno;
        for(int i=0;i<TS_FILES;i++)io_error(&ts.db[i],code);
    }else{
        for(int i=0;i<TS_FILES;i++)inspect(dir,i,&ts.db[i]);
        closedir(d);
    }
    ts.page=TS_SUMMARY;
}
void ts_key(uint32_t key){
    if(key&ORBIS_PAD_BUTTON_CIRCLE){
        if(ts.page==TS_CONTENT)ts.page=TS_SUMMARY;
        else if(ts.page==TS_SUMMARY)ts.page=TS_LIST;
        else ts.page=TS_CLOSED;
        return;
    }
    if(key&ORBIS_PAD_BUTTON_TRIANGLE){
        char root[sizeof ts.root];
        strcpy(root,ts.root);
        ts_scan(root);
        return;
    }
    int step=(key&ORBIS_PAD_BUTTON_UP)?-1:(key&ORBIS_PAD_BUTTON_DOWN)?1:0;
    if(ts.page==TS_LIST && ts.count){
        ts.selected=(ts.selected+step+ts.count)%ts.count;
        if(key&ORBIS_PAD_BUTTON_CROSS)ts.page=TS_LOADING;
    }else if(ts.page==TS_SUMMARY){
        ts.kind=(ts.kind+TS_FILES+step)%TS_FILES;
        if((key&ORBIS_PAD_BUTTON_CROSS) && ts.db[ts.kind].count){
            ts.page=TS_CONTENT;ts.row=0;
        }
    }else if(ts.page==TS_CONTENT){
        int n=ts.db[ts.kind].count;
        if(key&ORBIS_PAD_BUTTON_LEFT)step=-8;
        if(key&ORBIS_PAD_BUTTON_RIGHT)step=8;
        if(step==8 || step==-8){
            ts.row+=step;
            if(ts.row<0)ts.row=0;
            if(ts.row>=n)ts.row=n-1;
        }else ts.row=(ts.row+n+step)%n;
    }
}
