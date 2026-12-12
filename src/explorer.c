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
static bool excluded(const char *path) {
    return !strcasecmp(path,BACKUP_DIR) || !strcmp(path,"/dev") ||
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
void browse(const char *path) {
    char next[PATH_CAP];
    snprintf(next,sizeof next,"%s",path);
    bool root=!strcmp(next,"/");
    DIR *d=open_folder(next);
    int fixed=0;
    if(root){
        const char *roots[]={"/data","/user","/mnt","/mnt/usb0","/mnt/usb1","/mnt/usb2","/mnt/usb3",
                             "/mnt/usb4","/mnt/usb5","/mnt/usb6","/mnt/usb7"};
        E.open=true;E.mark=false;E.row=E.count=0;
        strcpy(E.cwd,"/");
        int user_error=0;
        for(unsigned i=0;i<sizeof roots/sizeof roots[0];i++){
            DIR *sub=open_folder(roots[i]);
            if(!sub){if(i==1)user_error=errno;continue;}
            closedir(sub);
            Item *item=&E.items[E.count++];
            strcpy(item->path,roots[i]);item->dir=true;
        }
        fixed=E.count;
        if(user_error) snprintf(E.message,sizeof E.message,"/user  %s (%d)   /   Показаны доступные папки",error_name(user_error),user_error);
        else message("Чтение каталога /user подтверждено");
        if(!d)return;
    }
    if(!d){
        int error=errno;
        snprintf(E.message,sizeof E.message,"Открытие: %s (%d) %s",error_name(error),error,next);
        log_msg("%s: %s",E.message,next);
        return;
    }
    strcpy(E.cwd,next);
    if (!root) E.count=E.row=0;
    E.mark=false;
    E.open=true;
    if (!root && under(E.cwd,BACKUP_DIR))message("Архив только для чтения. Вправо на файле для отправки MTP");
    else if (!root) message("Список доступен. L1 / F3  Проверить запись временным файлом");
    int skipped=0, reason=0;
    for(;;){
        errno=0;
        struct dirent *entry=readdir(d);
        if(!entry){ if(errno) message("Ошибка чтения списка"); break; }
        if(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,"..")) continue;
        char p[PATH_CAP];
        struct stat st;
        if(!child(p,next,entry->d_name)){ message("Слишком длинные пути пропущены"); continue; }
        if(excluded(p) && strcmp(p,BACKUP_DIR)) continue;
        if(root && (!strcmp(p,"/data") || !strcmp(p,"/user") || !strcmp(p,"/mnt"))) continue;
        // Directory listing is independent of permission to read file contents.
        bool is_dir = entry->d_type == DT_DIR;
        if(entry->d_type == DT_UNKNOWN){
            if(readable_info(p,&st)){ reason=errno; skipped++; continue; }
            if(!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) continue;
            is_dir=S_ISDIR(st.st_mode);
        } else if(!is_dir && entry->d_type!=DT_REG) continue;
        if(root){
            if(!is_dir)continue;
            DIR *sub=open_folder(p);
            if(!sub)continue;
            closedir(sub);
        }
        if(E.count==PICK_MAX){ message("Список неполный: показаны первые 2048"); break; }
        Item *item=&E.items[E.count++];
        strcpy(item->path,p);
        item->dir=is_dir;
    }
    closedir(d);
    if(skipped){
        snprintf(E.message,sizeof E.message,"Не удалось проверить: %d (код %d)",skipped,reason);
        log_msg("%s: %s",E.message,next);
    }

    qsort(E.items+fixed,E.count-fixed,sizeof(Item),compare);
}
bool marked(const char *path) {
    if(under(path,BACKUP_DIR))return false;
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
    if(under(path,BACKUP_DIR) || marked(path)) return;
    remove_tree(path);
    if(E.picked==PICK_MAX){ message("Достигнут лимит выбора"); return; }
    strcpy(E.paths[E.picked++],path);
}
void browse_key(uint32_t key){
    message("");
    if(key & ORBIS_PAD_BUTTON_L1){
        if(under(E.cwd,BACKUP_DIR)){message("Архив только для чтения");return;}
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
        if(under(E.cwd,BACKUP_DIR)){message("Архив нельзя добавить в копию");return;}
        if(marked(E.cwd)){ message("Сначала снимите отметку с родительской папки"); return; }
        bool all=true;
        for(int i=0;i<E.count;i++) if(!under(E.items[i].path,BACKUP_DIR) && !marked(E.items[i].path)){ all=false; break; }
        if(all) remove_tree(E.cwd);
        else for(int i=0;i<E.count;i++) add(E.items[i].path);
    } else if(key & ORBIS_PAD_BUTTON_CROSS){
        Item *it=&E.items[E.row];
        if(it->dir && !E.mark) browse(it->path);
        else if(under(it->path,BACKUP_DIR))message("Архив только для чтения. Вправо на файле для отправки MTP");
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
