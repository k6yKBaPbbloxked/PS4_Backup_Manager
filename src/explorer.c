#define _GNU_SOURCE
#include "explorer.h"
#include "backup_engine.h"
#include "fs_utils.h"
#include "logger.h"
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <orbis/Pad.h>

Explorer explorer;
#define E explorer
static bool under(const char *path, const char *root) {
    size_t n = strlen(root);
    return !strncmp(path,root,n) && (!path[n] || path[n]=='/');
}
static bool archive_path(const char *path){
    if(under(path,BACKUP_DIR) || under(path,SECONDARY_ARCHIVE))return true;
    size_t n=strlen(USB_MOUNT_PREFIX);
    if(strncmp(path,USB_MOUNT_PREFIX,n) || path[n]<'0' || path[n]>'7')return false;
    const char *tail=path+n+1;
    const char *base="/PS4/EXPORT/BACKUP";
    size_t len=strlen(base);
    return !strncasecmp(tail,base,len) && (!tail[len] || tail[len]=='/');
}
static bool excluded(const char *path) {
    return archive_path(path) || !strcmp(path,"/dev") ||
           !strcmp(path,"/proc") || !strcmp(path,"/sys");
}
static bool child(char *out, const char *parent, const char *name) {
    int n = snprintf(out,PATH_CAP,"%s/%s",!strcmp(parent,"/")?"":parent,name);
    return n>0 && n<PATH_CAP;
}
static void message(const char *text) {
    snprintf(E.message,sizeof E.message,"%s",text);
}
static int compare(const void *a,const void *b) {
    const Item *x=a,*y=b;
    return x->dir!=y->dir ? (int)y->dir-(int)x->dir : strcasecmp(x->path,y->path);
}
static bool listed(const char *path,int n){
    for(int i=0;i<n;i++)if(!strcmp(E.items[i].path,path))return true;
    return false;
}
static void append_entry(const char *path,bool dir,int error,uint64_t size){
    Item *it=&E.items[E.count++];
    strcpy(it->path,path);
    it->dir=dir;it->error=error;it->size=size;
}
static int check_directory(const char *path){
    DIR *d=open_folder(path);
    if(!d)return errno?errno:EIO;
    errno=0;
    int e=readdir(d)?0:errno;
    closedir(d);
    return e;
}
static int shortcuts(void){
    // Probe each location independently, even when / cannot be listed.
    const char *roots[]={"/data","/user","/mnt","/mnt/usb0","/mnt/usb1","/mnt/usb2",
                         "/mnt/usb3","/mnt/usb4","/mnt/usb5","/mnt/usb6","/mnt/usb7"};
    int user_error=0;
    for(unsigned i=0;i<sizeof roots/sizeof roots[0];i++){
        int e=check_directory(roots[i]);
        if(i==1)user_error=e;
        if(!e)append_entry(roots[i],true,0,0);
    }
    if(!listed("/data",E.count)){
        const char *known[]={BACKUP_DIR,"/data/PS4IMPORT"};
        for(unsigned j=0;j<2;j++)if(!check_directory(known[j]))append_entry(known[j],true,0,0);
    }
    return user_error;
}
void browse(const char *path){
    char next[PATH_CAP];
    if(!path || path[0]!='/' || strlen(path)>=sizeof next){message("Некорректный путь");return;}
    strcpy(next,path);
    bool root=!strcmp(next,"/");
    DIR *d=open_folder(next);
    int open_error=d?0:errno;
    if(!d && !root){
        snprintf(E.message,sizeof E.message,"Открытие  %s (%d)  %.120s",error_name(open_error),open_error,next);
        log_msg("%s",E.message);return;
    }
    E.open=true;E.mark=false;E.row=E.count=0;E.incomplete=false;
    strcpy(E.cwd,next);message("");E.hint=NULL;
    int user_error=root?shortcuts():0;
    int fixed=E.count,read_error=0,blocked=0,skipped=0;
    while(d){
        errno=0;
        struct dirent *entry=readdir(d);
        if(!entry){read_error=errno;break;}
        const char *name=entry->d_name;
#ifdef PS4_NATIVE_FS
        if(!entry->d_namlen || entry->d_reclen<=offsetof(struct dirent,d_name)+entry->d_namlen ||
           name[entry->d_namlen] || strnlen(name,entry->d_namlen)!=entry->d_namlen){
            read_error=EIO;break;
        }
#endif
        if(!*name || !strcmp(name,".") || !strcmp(name,"..") || strchr(name,'/'))continue;
        if(entry->d_type!=DT_DIR && entry->d_type!=DT_REG && entry->d_type!=DT_UNKNOWN)continue;
        char p[PATH_CAP];
        if(!child(p,next,name)){skipped++;continue;}
        if((excluded(p) && !archive_path(p)) || listed(p,fixed))continue;
        if(E.count==PICK_MAX){E.incomplete=true;break;}
        struct stat st;
        if(readable_info(p,&st)){
            int err=errno?errno:EIO;
            if(err==ENOENT || err==ELOOP){skipped++;continue;}
            append_entry(p,entry->d_type==DT_DIR,err,0);blocked++;continue;
        }
        if(!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))continue;
        append_entry(p,S_ISDIR(st.st_mode),0,st.st_size>0?(uint64_t)st.st_size:0);
    }
    if(d && closedir(d) && !read_error)read_error=errno;
    qsort(E.items+fixed,E.count-fixed,sizeof(Item),compare);
    if(open_error || read_error || skipped || blocked)E.incomplete=true;
    if(open_error || read_error){
        int e=open_error?open_error:read_error;
        snprintf(E.message,sizeof E.message,"%s  %s (%d)  /  Найдено %d",
                 open_error?"Открытие корня":"Чтение списка",error_name(e),e,E.count);
    }else if(E.incomplete){
        snprintf(E.message,sizeof E.message,"Список неполный  /  Недоступно %d  /  Пропущено %d  /  Показано %d",blocked,skipped,E.count);
    }else if(root && user_error){
        snprintf(E.message,sizeof E.message,"/user  %s (%d)   /   Показаны доступные пути",error_name(user_error),user_error);
    }else if(archive_path(next))E.hint="Архив только для чтения. Вправо на файле для отправки MTP";
    else if(root)E.hint="Диск PS4   /   Каталог /user доступен";
    else E.hint="L1 / F3  Проверка записи   /   Влево + X  Отметить";
    log_msg("Список %s  записей %d  открытие %d  чтение %d  пропущено %d  недоступно %d",
            next,E.count,open_error,read_error,skipped,blocked);
    if(root)log_msg("Проверка /user  код %d",user_error);
}
bool marked(const char *path) {
    if(archive_path(path))return false;
    for(int i=0;i<E.picked;i++) if(under(path,E.paths[i])) return true;
    return false;
}
static void remove_tree(const char *path) {
    for(int i=0;i<E.picked;){
        if(!under(E.paths[i],path)){ ++i; continue; }
        --E.picked;
        if(i!=E.picked) strcpy(E.paths[i],E.paths[E.picked]);
    }
}
static void add(const char *path){
    if(archive_path(path) || marked(path)) return;
    remove_tree(path);
    if(E.picked==PICK_MAX){ message("Достигнут лимит выбора"); return; }
    strcpy(E.paths[E.picked++],path);
}
void browse_key(uint32_t key){
    message("");
    if(key & ORBIS_PAD_BUTTON_R1){
        char selected[PATH_CAP]="";
        if(E.count)strcpy(selected,E.items[E.row].path);
        browse(E.cwd);
        for(int i=0;i<E.count;i++)if(!strcmp(selected,E.items[i].path)){E.row=i;break;}
        return;
    }
    if(key & ORBIS_PAD_BUTTON_L1){
        if(archive_path(E.cwd)){message("Архив только для чтения");return;}
        if(!under(E.cwd,"/data") && !(under(E.cwd,"/mnt") && !strncmp(E.cwd,"/mnt/usb",8) &&
            E.cwd[8]>='0' && E.cwd[8]<='7' && (!E.cwd[9] || E.cwd[9]=='/'))){
            message("Тест записи доступен в /data и на USB");return;
        }
        int err=probe_write(E.cwd);
        if(err)snprintf(E.message,sizeof E.message,"Запись не подтверждена  %s (%d)",error_name(err),err);
        else message("Чтение списка и запись подтверждены. Тестовый файл удалён");
        return;
    }
    if(key & ORBIS_PAD_BUTTON_TRIANGLE){ E.open=false; return; }
    if(key & ORBIS_PAD_BUTTON_CIRCLE){
        if(!strcmp(E.cwd,"/")){ E.open=false; return; }
        char parent[PATH_CAP],old[PATH_CAP];
        strcpy(old,E.cwd); strcpy(parent,old);
        char *end=strrchr(parent,'/');
        if(end==parent) end++;
        *end=0;
        browse(parent);
        for(int i=0;i<E.count;i++) if(!strcmp(E.items[i].path,old)) E.row=i;
        return;
    }
    if(key & ORBIS_PAD_BUTTON_OPTIONS){
        message("Сначала отметьте файл или папку: влево и X");
        return;
    }
    if(!E.count) return;
    if(key & ORBIS_PAD_BUTTON_UP) E.row=(E.row+E.count-1)%E.count;
    if(key & ORBIS_PAD_BUTTON_DOWN) E.row=(E.row+1)%E.count;
    if(key & ORBIS_PAD_BUTTON_LEFT) E.mark=true;
    if(key & ORBIS_PAD_BUTTON_RIGHT){
        E.mark=false;
        if(E.items[E.row].dir) { browse(E.items[E.row].path); return; }
    }
    if(key & ORBIS_PAD_BUTTON_SQUARE){
        if(!strcmp(E.cwd,"/")){ message("Откройте папку для выбора всего содержимого"); return; }
        if(archive_path(E.cwd)){message("Архив нельзя добавить в копию");return;}
        if(E.incomplete){message("Неполный список. Выберите по одному или обновите R1");return;}
        if(marked(E.cwd)){ message("Сначала снимите отметку с родительской папки"); return; }
        bool all=true;
        for(int i=0;i<E.count;i++) if(!archive_path(E.items[i].path) && !marked(E.items[i].path)){ all=false; break; }
        if(all) remove_tree(E.cwd);
        else for(int i=0;i<E.count;i++) add(E.items[i].path);
    } else if(key & ORBIS_PAD_BUTTON_CROSS){
        Item *it=&E.items[E.row];
        if(it->error){snprintf(E.message,sizeof E.message,"Чтение  %s (%d)   /   R1  Обновить",error_name(it->error),it->error);return;}
        if(it->dir && !E.mark) browse(it->path);
        else if(archive_path(it->path))E.hint="Архив только для чтения. Вправо на файле для отправки MTP";
        else if(marked(it->path)){
            remove_tree(it->path);
            if(marked(it->path)) message("Уже входит в отмеченную папку");
        } else {
            struct stat st;
            if(readable_info(it->path,&st)) {
                int err=errno;
                snprintf(E.message,sizeof E.message,"Чтение: %s (%d) %s",error_name(err),err,it->path);
                log_msg("%s",E.message);
            } else add(it->path);
        }
    }
}

// Validate every component again before sizing or copying a selected tree.
static bool regular_path(const char *path,struct stat *st){
    char p[PATH_CAP];
    strcpy(p,path);
    for(char *s=p+1;;s++){
        if(*s && *s!='/') continue;
        char c=*s; *s=0;
        if(excluded(p) || readable_info(p,st) || S_ISLNK(st->st_mode)) return false;
        if(!c) return S_ISREG(st->st_mode)||S_ISDIR(st->st_mode);
        *s=c;
    }
}
static unsigned file_count, entry_count;
unsigned custom_file_count(void){return file_count;}
unsigned custom_entry_count(void){return entry_count;}
static bool walk(const char *path,const char *slot,uint64_t *bytes,uint64_t total,int depth){
    struct stat st;
    if(depth>32){ errno=ELOOP; return false; }
    if(!regular_path(path,&st)) return false;
    ++entry_count;
    char dst[1024];
    if(slot){
        int n=snprintf(dst,sizeof dst,"%s/custom%s",slot,path);
        if(n<0 || n>=sizeof dst) return false;
    }
    if(S_ISREG(st.st_mode)){
        ++file_count;
        if(st.st_size<0) return false;
        if(!slot){
            if(UINT64_MAX-*bytes < (uint64_t)st.st_size) return false;
            view_add("custom",path,(uint64_t)st.st_size);
            *bytes+=st.st_size;
            return true;
        }
        if(*bytes>total || (uint64_t)st.st_size>total-*bytes){errno=EIO;return false;}
        if(path_exists(dst)){errno=EEXIST;return false;}
        if(errno!=ENOENT) return false;
        char *end=strrchr(dst,'/');
        *end=0;
        if(mkdir_p(dst,0700)) return false;
        *end='/';
        uint64_t before=*bytes;
        return !copy_file_split_aware(path,dst,false,bytes,total) && *bytes-before==(uint64_t)st.st_size;
    }
    DIR *dir=open_folder(path);
    if(!dir) return false;
    bool ok=!slot || !mkdir_p(dst,0700);
    while(ok){
        errno=0;
        struct dirent *entry=readdir(dir);
        if(!entry){ ok=!errno; break; }
        if(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,"..")) continue;
        char p[PATH_CAP];
        if(!child(p,path,entry->d_name)){ ok=false; break; }
        if(excluded(p)) continue;
        struct stat info;
        if(entry->d_type!=DT_DIR && entry->d_type!=DT_REG && entry->d_type!=DT_UNKNOWN) continue;
        if(readable_info(p,&info)){ if(errno==ELOOP) continue; ok=false; break; }
        if(!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) continue;
        ok=walk(p,slot,bytes,total,depth+1);
        if(!ok) {
            int failure=errno;
            log_msg("Ошибка (%d): %s",failure,p);
            errno=failure;
        }
    }
    int failure=errno;
    closedir(dir);
    if(!ok) errno=failure;
    return ok;
}
bool custom_walk(const char *slot,uint64_t *bytes,uint64_t total){
    file_count=entry_count=0;
    for(int i=0;i<E.picked;i++){
        if(!walk(E.paths[i],slot,bytes,total,0)){
            int err=errno;
            log_msg("Ошибка %s (%d): %s",error_name(err),err,E.paths[i]);
            return false;
        }
    }
    return true;
}
void custom_json(FILE *out){
    fputs("  \"custom\": [",out);
    for(int i=0;i<E.picked;i++){
        fputs(i?", \"":"\"",out);
        for(const unsigned char *p=(unsigned char *)E.paths[i];*p;++p){
            if(*p<32) fprintf(out,"\\u%04x",*p);
            else { if(*p=='"' || *p=='\\') fputc('\\',out); fputc(*p,out); }
        }
        fputc('"',out);
    }
    fputs("],\n",out);
}
