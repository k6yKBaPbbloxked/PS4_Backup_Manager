#include "integrity.h"
#define _GNU_SOURCE
#include "explorer.h"
#include "backup_engine.h"
#include "fs_utils.h"
#include "sfo_parser.h"
#include "logger.h"
#include "ui_fb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <errno.h>

bool detect_active_ps4_user(char *out_uid, size_t uid_len, char *out_name, size_t name_len) {
    DIR *dir = open_folder("/user/home");
    if (!dir) return false;

    struct dirent *entry;
    bool found = false;

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        char uname_path[512];
        snprintf(uname_path, sizeof(uname_path), "/user/home/%s/username.dat", entry->d_name);
        if (path_exists(uname_path)) {
            snprintf(out_uid, uid_len, "%s", entry->d_name);
            FILE *f = fopen(uname_path, "rb");
            if (f) {
                size_t r = fread(out_name, 1, name_len - 1, f);
                out_name[r] = '\0';
                fclose(f);
            } else {
                snprintf(out_name, name_len, "User_%s", entry->d_name);
            }
            found = true;
            break;
        }
    }

    closedir(dir);
    return found;
}

Preview view;
static char reviewed_hash[65];
static unsigned char reviewed_manifest[32];
static bool reviewed_secondary, reviewed_import;
static bool switched_folder, separate_copy;
static char extra_name[17];
const char *local_archive(bool secondary){return secondary ? SECONDARY_ARCHIVE : BACKUP_DIR;}
void view_begin(void){
    reviewed_hash[0]=0;
    view.offer=OFFER_NONE;
    switched_folder=separate_copy=false;
    extra_name[0]=0;
    view.duplicate=view.conflict=view.missing=view.unknown=0;
    view.count=0;view.total=0;view.bytes=0;view.active=true;view.root[0]=0;
}
void view_add(const char *prefix,const char *suffix,uint64_t size){
    if(!view.active) return;
    view.total++;
    view.bytes+=size;
    if(view.count==VIEW_LIMIT) return;
    ViewFile *f=&view.rows[view.count];
    if(snprintf(f->path,sizeof f->path,"%s%s",prefix,suffix)>=(int)sizeof f->path) return;
    f->bytes=size;
    ++view.count;
}

static bool slot_name_ok(const char *name) {
    if (strlen(name) != 16) return false;
    for (int i=0; i<16; i++) {
        if (i==8 || i==13) { if (name[i] != '_') return false; }
        else if (name[i] < '0' || name[i] > '9') return false;
    }
    return true;
}

int scan_backups(const char *store, char slots[][64], int max_slots) {
    const char *base = store;

    DIR *dir = open_folder(base);
    if (!dir) return 0;

    int count = 0;
    struct dirent *entry;
    char check_path[1024];
    struct stat st;

    int scan_error=0;
    while(max_slots>0){
        errno=0;
        entry=readdir(dir);
        if(!entry){scan_error=errno;break;}
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        if (!slot_name_ok(entry->d_name)) continue;
        snprintf(check_path, sizeof(check_path), "%s/%s", base, entry->d_name);
        if (readable_info(check_path, &st) || !S_ISDIR(st.st_mode)) continue;
        snprintf(check_path, sizeof(check_path), "%s/%s/manifest.json", base, entry->d_name);
        if (readable_info(check_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            int index=0;
            while(index<count && strcmp(slots[index],entry->d_name)>0) ++index;
            if(index>=max_slots) continue;
            if(count<max_slots) ++count;
            if(index+1<count) memmove(slots[index+1],slots[index],(count-index-1)*sizeof slots[0]);
            snprintf(slots[index],64,"%s",entry->d_name);
        }
    }

    closedir(dir);
    errno=scan_error;
    return count;
}

// Keys are relative to the category. Never use a translated title as identity.
#define ITEM_LIMIT 2048
typedef struct { char key[520], title[128]; bool marked, info_only; } BackupItem;
static BackupItem items[ITEM_LIMIT];
static char (*filters[EXTRA])[520];
static int counts[EXTRA], item_count, current;
static bool incomplete, scanning;
static char scan_report[4][320];
static int reports;
// A manually selected tree is an independent source. Never combine it with
// the console's live databases or silently switch back after disconnection.
static char manual_user[256];
static char parent_report[360];
const char *user_source(void){ return *manual_user?manual_user:"/user"; }
const char *source_report(void){return parent_report;}
static bool accessible_dir(const char *path){
    struct stat st;
    if(readable_info(path,&st) || !S_ISDIR(st.st_mode)) return false;
    DIR *d=open_folder(path);
    if(!d) return false;
    closedir(d);
    return true;
}
ImportList imports;

static const char *sections[]={"app","patch","appmeta","home","addcont","addcont_meta","av_contents"};
static bool is_section(const char *name){
    for(unsigned i=0;i<sizeof sections/sizeof *sections;i++)
        if(!strcmp(sections[i],name))return true;
    return false;
}
static bool import_section(const char *path){
    char child[320];
    for(unsigned i=0;i<sizeof sections/sizeof *sections;i++){
        snprintf(child,sizeof child,"%s/%s",path,sections[i]);
        if(accessible_dir(child))return true;
    }
    return false;
}
static int compare_paths(const void *a,const void *b){return strcmp(a,b);}

// Stop at a category boundary. Never enumerate individual games during discovery.
static void scan_imports(const char *root,unsigned depth,unsigned *budget){
    DIR *d=open_folder(root);
    if(!d){if(!depth)imports.error=errno;else imports.partial=true;return;}
    bool found=false;
    for(;;){
        errno=0;
        struct dirent *e=readdir(d);
        if(!e){if(errno)imports.partial=true;break;}
        if(e->d_name[0]=='.')continue;
        if(!*budget || imports.count>=IMPORT_LIMIT){imports.partial=true;break;}
        --*budget;
        if(e->d_type!=DT_DIR && e->d_type!=DT_UNKNOWN)continue;
        char path[256];
        if(snprintf(path,sizeof path,"%s/%s",root,e->d_name)>=sizeof path-6){imports.partial=true;continue;}
        struct stat st;
        if(readable_info(path,&st)){imports.partial=true;continue;}
        if(!S_ISDIR(st.st_mode))continue;
        if(is_section(e->d_name)){
            if(!found && accessible_dir(path)){
                strcpy(imports.paths[imports.count++],root);
                found=true;
            }
        }else if(depth<3)scan_imports(path,depth+1,budget);
    }
    closedir(d);
}
void discover_imports(void){
    memset(&imports,0,sizeof imports);
    unsigned budget=2048;
    scan_imports(IMPORT_ROOT,0,&budget);
    int local_error=imports.error==ENOENT?0:imports.error;
    for(int i=0;i<8 && budget && imports.count<IMPORT_LIMIT;i++){
        char root[256];
        snprintf(root,sizeof root,IMPORT_USB_PREFIX "%d/PS4IMPORT",i);
        if(accessible_dir(root)){imports.error=0;scan_imports(root,0,&budget);}
        snprintf(root,sizeof root,IMPORT_USB_PREFIX "%d/user",i);
        if(accessible_dir(root)){imports.error=0;scan_imports(root,0,&budget);}
    }
    imports.error=imports.count?0:local_error;
    qsort(imports.paths,imports.count,sizeof imports.paths[0],compare_paths);
    log_msg("Импорт: найдено %d, неполный поиск %d, код %d",imports.count,imports.partial,imports.error);
}
bool use_import(int row){
    if(row<0 || row>=imports.count)return false;
    const char *path=imports.paths[row];
    char checked[256];
    strcpy(checked,path);
    for(char *c=checked+1;;c++){
        if(*c && *c!='/')continue;
        char save=*c;*c=0;
        if(!accessible_dir(checked))return false;
        *c=save;if(!save)break;
    }
    if(!import_section(path))return false;
    strcpy(manual_user,path);
    clear_filters();
    log_msg("Источник импорта %s",path);
    return true;
}

bool choose_source(const char *path){
    if(!path || path[0]!='/') return false;
    if(!strcmp(path,"/") || !strcmp(path,"/user")){
        manual_user[0]=0;
        clear_filters();
        return true;
    }
    char candidate[256], child[320];
    size_t n=strlen(path);
    if(n>=sizeof candidate-6 || strstr(path,"/../") || (n>=3 && !strcmp(path+n-3,"/.."))) return false;
    if(!strncmp(path,SECONDARY_ARCHIVE,strlen(SECONDARY_ARCHIVE)) &&
       (!path[strlen(SECONDARY_ARCHIVE)] || path[strlen(SECONDARY_ARCHIVE)]=='/'))return false;
    if(!strncmp(path,BACKUP_DIR,strlen(BACKUP_DIR)) &&
       (!path[strlen(BACKUP_DIR)] || path[strlen(BACKUP_DIR)]=='/')) return false;
    strcpy(candidate,path);
    for(char *p=candidate+1;;p++){
        if(*p && *p!='/') continue;
        char c=*p;*p=0;
        if(!accessible_dir(candidate)) return false;
        *p=c;if(!c) break;
    }
    const char *names[]={"app","patch","appmeta","home","addcont","addcont_meta","av_contents"};
    snprintf(child,sizeof child,"%s/user",candidate);
    if(accessible_dir(child)) strcat(candidate,"/user");
    else {
        const char *last=strrchr(candidate,'/');
        for(unsigned i=0;i<sizeof names/sizeof *names;i++)
            if(last!=candidate && !strcmp(last+1,names[i])){candidate[last-candidate]=0;break;}
    }
    for(unsigned i=0;i<sizeof names/sizeof *names;i++){
        snprintf(child,sizeof child,"%s/%s",candidate,names[i]);
        if(accessible_dir(child)){
            strcpy(manual_user,candidate);
            clear_filters();
            return true;
        }
    }
    return false;
}
static bool missing;
bool source_missing(void){return missing;}
static void check_parent(int category){
    missing=false;
    const char *path=category==THEMES?THEME_MOUNT_ROOT:category==DATABASES?"/system_data":user_source();
    parent_report[0]=0;
    if(category==DATABASES && *manual_user){
        snprintf(parent_report,sizeof parent_report,"Для внешнего источника данные живой консоли отключены");
        return;
    }
    DIR *d=open_folder(path);
    if(!d){
        int err=errno;
        missing=category!=DATABASES;
        snprintf(parent_report,sizeof parent_report,"%s  /  %s (%d)  /  %s",path,error_name(err),err,
                 err==ENOENT?"путь не виден приложению":"папка недоступна");
        return;
    }
    closedir(d);
    snprintf(parent_report,sizeof parent_report,"%s  /  папка открывается",path);
}

static char profile_id[16];
void set_profile_id(unsigned id){
    if(id) snprintf(profile_id,sizeof profile_id,"%08x",id);
}
const char *scan_message(int i){return i>=0 && i<reports ? scan_report[i]:"";}
static void scan_problem(const char *path,int err){
    if(!scanning) return;
    incomplete=true;
    if(reports<4) snprintf(scan_report[reports++],sizeof scan_report[0],"%s  /  %s (%d)",path,error_name(err),err);
    log_msg("Список: %s (%d) %s",error_name(err),err,path);
}

int filter_count(int cat){ return cat>=0 && cat<EXTRA ? counts[cat]:0; }
void clear_filters(void){
    for(int i=0;i<EXTRA;i++){ free(filters[i]); filters[i]=NULL; counts[i]=0; }
}
static bool accepts(int cat,const char *key,bool parent){
    if(!counts[cat]) return true;
    size_t n=strlen(key);
    for(int i=0;i<counts[cat];i++){
        const char *s=filters[cat][i];
        if(!strcmp(s,key) || (parent && !strncmp(s,key,n) && s[n]=='/')) return true;
    }
    return false;
}
static void json_text(FILE *f,const char *s){
    fputc('"',f);
    for(;*s;s++){
        if(*s=='"' || *s=='\\') fputc('\\',f);
        if((unsigned char)*s<32) fprintf(f,"\\u%04x",(unsigned char)*s);
        else fputc(*s,f);
    }
    fputc('"',f);
}
static unsigned option_mask(const BackupOptions *o){
    return (o->include_apps?CATEGORY(GAMES):0) | (o->include_savedata?CATEGORY(SAVES):0) |
        (o->include_media?CATEGORY(CAPTURES):0) | (o->preferences?CATEGORY(PREFERENCES):0) |
        (o->include_dlc?CATEGORY(DLC):0) | (o->trophies?CATEGORY(TROPHIES):0) |
        (o->include_sys_dbs?CATEGORY(DATABASES):0) | (o->themes?CATEGORY(THEMES):0);
}
static void filter_json(FILE *f,const BackupOptions *opts){
    const char *names[]={"apps","savedata","media","profile_settings","dlc","trophies","databases","themes"};
    fputs("  \"selection\": {",f);
    bool comma=false;
    for(int i=0;i<EXTRA;i++) if(counts[i] && (option_mask(opts)&CATEGORY(i))){
        fprintf(f,"%s\"%s\":[",comma?",":"",names[i]);
        for(int j=0;j<counts[i];j++){ if(j) fputc(',',f); json_text(f,filters[i][j]); }
        fputc(']',f); comma=true;
    }
    fputs("},\n",f);
}

static unsigned skipped;
static char digest[65];
static bool verify_tree(const char *root,const char *expected);
static int write_detailed_manifest(const char *backup_root, const char *slot_name, const BackupOptions *opts) {
    char manifest_path[1024];
    snprintf(manifest_path, sizeof(manifest_path), "%s/.manifest.tmp", backup_root);

    FILE *f = fopen(manifest_path, "w");
    if (!f) return -1;

    fprintf(f, "{\n");
    fprintf(f, "  \"format\": \"PS4_NON_DESTRUCTIVE_BACKUP_V3\",\n");
    fprintf(f,"  \"tree_sha256\": \"%s\",\n",digest);
    fprintf(f, "  \"slot\": \"%s\",\n", slot_name);
    fprintf(f, "  \"options\": {\n");
    fprintf(f, "    \"apps\": %s,\n", opts->include_apps ? "true" : "false");
    fprintf(f, "    \"dlc\": %s,\n", opts->include_dlc ? "true" : "false");
    fprintf(f, "    \"savedata\": %s,\n", opts->include_savedata ? "true" : "false");
    fprintf(f, "    \"trophies\": %s,\n",opts->trophies?"true":"false");
    fprintf(f, "    \"profile_settings\": %s,\n",opts->preferences?"true":"false");
    fprintf(f, "    \"databases\": %s,\n",opts->include_sys_dbs?"true":"false");
    fprintf(f, "    \"media\": %s,\n", opts->include_media ? "true" : "false");
    fprintf(f, "    \"themes\": %s\n",opts->themes?"true":"false");
    fprintf(f, "  },\n");
    fprintf(f, "  \"skipped_sources\": %u,\n",skipped);
    fputs("  \"user_source\": ",f); json_text(f,user_source()); fputs(",\n",f);
    filter_json(f,opts);
    if(!opts->omit_custom) custom_json(f);
    else fputs("  \"custom\": [],\n",f);
    fprintf(f, "  \"titles\": [\n");

    char meta[320];
    snprintf(meta,sizeof meta,"%s/appmeta",user_source());
    DIR *dir = opts->include_apps ? open_folder(meta) : NULL;
    bool first = true;
    if (dir) {
        struct dirent *entry;
        char sfo_path[1024], title[256];
        while ((entry = readdir(dir)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                continue;
            if(!accepts(GAMES,entry->d_name,false)) continue;
            snprintf(sfo_path, sizeof(sfo_path), "%s/%s/param.sfo",meta,entry->d_name);
            if (sfo_read_string(sfo_path, "TITLE", title, sizeof(title))) {
                fprintf(f,"%s    { \"title_id\": ",first?"":",\n");
                json_text(f,entry->d_name);
                fputs(", \"title\": ",f);
                json_text(f,title);
                fputs(" }",f);
                first = false;
            }
        }
        closedir(dir);
    }

    fprintf(f, "\n  ]\n");
    fprintf(f, "}\n");
    int write_failed = ferror(f);
    int close_failed = fclose(f);
    if (write_failed || close_failed) return -1;
    char final[1024];
    snprintf(final, sizeof(final), "%s/manifest.json", backup_root);
    return rename(manifest_path,final);
}

// Build a single list for both size estimation and export.
typedef struct { char src[896], relative[400]; } BackupSource;
static BackupSource sources[512];
static unsigned source_count;
static uint64_t estimate;
static unsigned preset_files;

static void add_source(const char *src, const char *relative) {
    DIR *d=open_folder(src);
    if(!d) {
        int saved=errno;scan_problem(src,saved);errno=saved;
        if(errno!=ENOENT) {
            log_msg("Пропуск (%d): %s",errno,src);
            ++skipped;
        }
        return;
    }
    closedir(d);
    if(source_count>=sizeof sources/sizeof *sources) {
        log_msg("Лимит папок: %s",src);
        ++skipped;
        return;
    }
    BackupSource *entry=&sources[source_count++];
    snprintf(entry->src,sizeof entry->src,"%s",src);
    snprintf(entry->relative,sizeof entry->relative,"%s",relative);

}

static void add_user_source(const char *suffix){
    char path[896],relative[400];
    if(snprintf(path,sizeof path,"%s/%s",user_source(),suffix)>=(int)sizeof path ||
       snprintf(relative,sizeof relative,"user/%s",suffix)>=(int)sizeof relative){++skipped;return;}
    add_source(path,relative);
}
static void profile_sources(const BackupOptions *opts,const char *uid){
    const char *groups[]={"savedata","savedata_meta","trophy","settings"};
    bool enabled[]={opts->include_savedata,opts->include_savedata,opts->trophies,opts->preferences};
    char path[400],rel[400];
    for(int i=0;i<4;i++){
        if(!enabled[i]) continue;
        snprintf(path,sizeof path,"home/%s/%s",uid,groups[i]);
        add_user_source(path);
    }
    if(*manual_user || !opts->include_savedata || counts[SAVES]) return;
    snprintf(path,sizeof path,"/system_data/savedata/%s/db/user",uid);
    snprintf(rel,sizeof rel,"system_data_ref/savedata/%s/db/user",uid);
    add_source(path,rel);
}

// LibOrbisPkg PKG/PkgReader.cs: big-endian content_type at 0x74,
// iro_tag at 0x98. IROTag.SS_THEME is 2; SHAREfactory themes are distinct.
static bool theme_package(const char *dir){
    char path[1024]; unsigned char h[0x9c];
    if(snprintf(path,sizeof path,"%s/ac.pkg",dir)>=sizeof path)return false;
    struct stat st;
    if(readable_info(path,&st) || !S_ISREG(st.st_mode) || st.st_size<sizeof h)return false;
    FILE *f=fopen(path,"rb"); if(!f)return false;
    bool ok=fread(h,1,sizeof h,f)==sizeof h; fclose(f);
    return ok && !memcmp(h,"\177CNT",4) &&
        !memcmp(h+0x74,"\0\0\0\33",4) && !memcmp(h+0x98,"\0\0\0\2",4);
}
static void installed_themes(void){
    char root[896]; snprintf(root,sizeof root,"%s/addcont",user_source());
    DIR *d=open_folder(root);
    if(!d){scan_problem(root,errno);return;}
    for(;;){
        errno=0; struct dirent *e=readdir(d);
        if(!e){if(errno)++skipped;break;}
        if(e->d_name[0]=='.')continue;
        char title[896];
        if(snprintf(title,sizeof title,"%s/%s",root,e->d_name)>=sizeof title)continue;
        DIR *sub=open_folder(title); if(!sub)continue;
        for(;;){
            errno=0; struct dirent *c=readdir(sub);
            if(!c){if(errno)++skipped;break;}
            if(c->d_name[0]=='.')continue;
            char path[896],rel[400];
            if(snprintf(path,sizeof path,"%s/%s",title,c->d_name)>=sizeof path ||
               snprintf(rel,sizeof rel,"user/addcont/%s/%s",e->d_name,c->d_name)>=sizeof rel)continue;
            if(theme_package(path))add_source(path,rel);
        }
        closedir(sub);
    }
    closedir(d);
}

// Only mounted content with a real theme.xml is a theme; ordinary DLC mounts
// must never enter this category. This is a file snapshot, not an installable PKG.
static void theme_sources(void){
    if(*manual_user) return;
    DIR *d=open_folder(THEME_MOUNT_ROOT);
    if(!d){scan_problem(THEME_MOUNT_ROOT,errno);return;}
    for(;;){
        errno=0; struct dirent *e=readdir(d);
        if(!e){if(errno)++skipped;break;}
        size_t n=strlen(e->d_name);
        if(n<4 || strcmp(e->d_name+n-3,"-ac"))continue;
        char path[896],xml[1024],rel[400]; struct stat st;
        if(snprintf(path,sizeof path,"%s/%s",THEME_MOUNT_ROOT,e->d_name)>=sizeof path ||
           snprintf(xml,sizeof xml,"%s/theme.xml",path)>=sizeof xml ||
           snprintf(rel,sizeof rel,"themes/%s",e->d_name)>=sizeof rel)continue;
        if(!readable_info(xml,&st) && S_ISREG(st.st_mode) && st.st_size>0)add_source(path,rel);
    }
    closedir(d);
}

static void collect_sources(const BackupOptions *opts) {
    preset_files=source_count=skipped=0;
    estimate=0;
    if(opts->include_apps) {
        add_user_source("app");
        add_user_source("patch");
        add_user_source("appmeta");
    }
    if(opts->include_dlc) {
        add_user_source("addcont");
        add_user_source("addcont_meta");

    }
    if(opts->include_savedata || opts->trophies || opts->preferences) {
        bool found_profile=false;
        char home_path[320];
        snprintf(home_path,sizeof home_path,"%s/home",user_source());
        DIR *home=open_folder(home_path);
        if(!home){int err=errno;scan_problem(home_path,err);errno=err;}
        if(!home && errno!=ENOENT){ ++skipped; log_msg("Пропуск %s (%d)",home_path,errno); }
        if(home){
            for(;;){
                errno=0;
                struct dirent *e=readdir(home);
                if(!e){ if(errno) { ++skipped; log_msg("Ошибка списка /user/home"); } break; }
                if(!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
                char profile[640];
                snprintf(profile,sizeof profile,"%s/%s",home_path,e->d_name);
                if(!accessible_dir(profile))continue;
                if(!strcmp(profile_id,e->d_name)) found_profile=true;
                profile_sources(opts,e->d_name);
            }
            closedir(home);
        }
        if(!*manual_user && !found_profile && profile_id[0]) profile_sources(opts,profile_id);
    }
    if(opts->themes){installed_themes();theme_sources();}
    if(opts->preferences){
        add_user_source("settings");
        if(!*manual_user) add_source("/system_data/settings","system_data_ref/settings");
    }
    if(opts->include_media) add_user_source("av_contents");
    if(!*manual_user && opts->include_sys_dbs) add_source("/system_data/priv/mms","system_data_ref/mms");
}

// A game and its appmeta share a key. Patches are independently selectable.
// Profile data always includes the user ID, even for equal title IDs.
static int group_of(const char *rel){
    if(!strncmp(rel,"themes/",7) || !strncmp(rel,"user/addcont/",13)) return THEMES;
    if(!strcmp(rel,"user/settings") || !strcmp(rel,"system_data_ref/settings"))return PREFERENCES;
    if(!strncmp(rel,"user/home/",10)){
        const char *part=strchr(rel+10,'/');
        if(!part) return -1;
        if(!strncmp(part,"/savedata",9)) return SAVES;
        return !strcmp(part,"/trophy") ? TROPHIES:PREFERENCES;
    }
    if(!strncmp(rel,"user/addcont",12)) return DLC;
    if(!strcmp(rel,"user/av_contents")) return CAPTURES;
    if(!strcmp(rel,"system_data_ref/mms")) return DATABASES;
    if(!strncmp(rel,"system_data_ref/savedata/",25)) return -1;
    return GAMES;
}
static bool make_key(char out[520],int cat,const char *rel,const char *name){
    int n;
    if(cat==THEMES) n=snprintf(out,520,"%s",rel);
    else if(cat==PREFERENCES && strncmp(rel,"user/home/",10)) n=snprintf(out,520,"%s",rel);
    else if(cat==SAVES || cat==PREFERENCES || cat==TROPHIES){
        const char *part=strchr(rel+10,'/');
        n=snprintf(out,520,"%.*s/%s",(int)(part-rel-10),rel+10,cat==PREFERENCES?part+1:name);
    } else if(cat==GAMES && !strcmp(rel,"user/patch")) n=snprintf(out,520,"patch/%s",name);
    else n=snprintf(out,520,"%s",name);
    return n>=0 && n<520;
}
static bool accept_path(const char *root,const char *name,unsigned depth){
    int cat=group_of(root);
    if(cat==DLC && depth==1 && !strcmp(root,"user/addcont")){
        char path[1024];
        if(snprintf(path,sizeof path,"%s/addcont/%s",user_source(),name)<sizeof path && theme_package(path))return false;
    }
    if(cat<0 || !counts[cat]) return true;
    char key[520];
    if(!depth) return make_key(key,cat,root,name) && accepts(cat,key,cat==DLC);
    if(cat!=DLC || depth!=1) return true;
    return accepts(DLC,name,false);
}
static int compare_items(const void *a,const void *b){
    const BackupItem *x=a,*y=b;
    int by_title=strcmp(x->title,y->title);
    return by_title?by_title:strcmp(x->key,y->key);
}
static void add_item(const char *rel,const char *name){
    char key[520];
    if(!make_key(key,current,rel,name)){ incomplete=true;return; }
    for(int i=0;i<item_count;i++) if(!strcmp(items[i].key,key)) return;
    if(item_count==ITEM_LIMIT){ incomplete=true;return; }
    BackupItem *it=&items[item_count++];
    strcpy(it->key,key);
    it->info_only=(current==GAMES && !strcmp(rel,"user/appmeta")) ||
                  (current==DLC && !strcmp(rel,"user/addcont_meta")) ||
                  (current==SAVES && strstr(rel,"/savedata_meta")!=NULL);
    it->marked=!it->info_only && accepts(current,key,false);
    it->title[0]=0;
    if(current==GAMES || current==SAVES || current==DLC){
        const char *id=current==SAVES || (current==GAMES && !strncmp(key,"patch/",6)) ? strchr(key,'/')+1:key;
        char path[640];
        snprintf(path,sizeof path,"%s/appmeta/%.*s/param.sfo",user_source(),(int)strcspn(id,"/"),id);
        if(!sfo_read_string(path,"TITLE",it->title,sizeof it->title)) it->title[0]=0;
    }
}
static void list_children(const BackupSource *r,const char *prefix){
    char path[1024];
    if(snprintf(path,sizeof path,"%s%s%s",r->src,prefix?"/":"",prefix?prefix:"")>=(int)sizeof path){incomplete=true;return;}
    DIR *d=open_folder(path);
    if(!d){scan_problem(path,errno);return;}
    for(;;){
        errno=0;
        struct dirent *e=readdir(d);
        if(!e){ if(errno) scan_problem(path,errno); break; }
        if(!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
        char child[1024],name[520];
        // A visible directory entry does not imply read access to its contents.
        bool dir=e->d_type==DT_DIR;
        if(e->d_type==DT_UNKNOWN){
            struct stat st;
            if(snprintf(child,sizeof child,"%s/%s",path,e->d_name)>=(int)sizeof child){incomplete=true;continue;}
            if(readable_info(child,&st)){
                scan_problem(child,errno);
                // Keep visible names. Do not descend into unknown entries.
                if(current==DLC && !prefix) continue;
            }else{
                dir=S_ISDIR(st.st_mode);
                if(!dir && !S_ISREG(st.st_mode)) continue;
            }
        }else if(!dir && e->d_type!=DT_REG) continue;
        if(current==DLC && !prefix && dir){
            list_children(r,e->d_name);
            continue;
        }
        if(snprintf(name,sizeof name,"%s%s%s",prefix?prefix:"",prefix?"/":"",e->d_name)>=(int)sizeof name){ incomplete=true;continue; }
        if(current==DLC && prefix && !strcmp(r->relative,"user/addcont")){
            char candidate[1024];
            if(snprintf(candidate,sizeof candidate,"%s/%s",r->src,name)<sizeof candidate && theme_package(candidate))continue;
        }
        add_item(r->relative,name);
    }
    closedir(d);
}
int list_items(int cat){
    if(cat<0 || cat>=EXTRA) return 0;
    check_parent(cat);
    scanning=true;reports=0;incomplete=false;
    current=cat;
    item_count=0;
    BackupOptions opt=backup_options(CATEGORY(cat));
    collect_sources(&opt);
    incomplete=incomplete || skipped!=0;
    for(unsigned i=0;i<source_count;i++){
        BackupSource *r=&sources[i];
        if(group_of(r->relative)!=cat) continue;

        if(cat==PREFERENCES || cat==THEMES) add_item(r->relative,"");
        else list_children(r,NULL);
    }
    scanning=false;
    qsort(items,item_count,sizeof *items,compare_items);
    log_msg("Категория %d / папок %u / записей %d",cat+1,source_count,item_count);
    return item_count;
}
bool item_partial(void){return incomplete;}
const char *item_key(int i){return items[i].key;}
const char *item_title(int i){return items[i].title;}
bool item_info_only(int i){return items[i].info_only;}
bool item_marked(int i){return items[i].marked;}
int item_total(void){
    int n=0;
    for(int i=0;i<item_count;i++) n+=items[i].marked;
    return n;
}
void mark_item(int i){
    if(i>=0 && i<item_count && !items[i].info_only) items[i].marked=!items[i].marked;
    if(i==-1){
        bool on=false;
        for(int j=0;j<item_count;j++) if(!items[j].info_only && !items[j].marked) on=true;
        for(int j=0;j<item_count;j++) items[j].marked=on && !items[j].info_only;
    }
}
int apply_items(void){
    int n=item_total();
    char (*next)[520]=n?calloc(n,sizeof *next):NULL;
    if(n && !next) return -1;
    for(int i=0,j=0;i<item_count;i++) if(items[i].marked) strcpy(next[j++],items[i].key);
    free(filters[current]);filters[current]=next;counts[current]=n;
    return n;
}

static unsigned payload_mask,objects,packages;
static bool seen[EXTRA][ITEM_LIMIT];
static bool metadata(const char *r){
    return !strcmp(r,"user/appmeta") || !strcmp(r,"user/addcont_meta") ||
           strstr(r,"/savedata_meta")!=NULL || group_of(r)<0;
}
static void reset_payload(void){
    payload_mask=objects=packages=0;
    memset(seen,0,sizeof seen);
}
static void payload(const BackupSource *r,const char *path,uint64_t size){
    if(!size || metadata(r->relative))return;
    int cat=group_of(r->relative);
    const char *part=path+strlen(r->src)+1;
    size_t n=strcspn(part,"/");
    if(cat==GAMES){
        if(!part[n] || (strcmp(part+n+1,"app.pkg") &&
           (strcmp(r->relative,"user/patch") || strcmp(part+n+1,"patch.pkg"))))return;
        packages++;
    }
    if(cat==DLC && part[n]) n+=1+strcspn(part+n+1,"/");
    payload_mask|=CATEGORY(cat);
    if(!counts[cat] || n>=520)return;
    char name[520],key[520];
    memcpy(name,part,n);name[n]=0;
    if(!make_key(key,cat,r->relative,name))return;
    for(int j=0;j<counts[cat];j++)if(!strcmp(filters[cat][j],key))seen[cat][j]=true;
}
static bool complete_selection(const BackupOptions *opt){
    unsigned required=option_mask(opt);
    if((required & payload_mask)!=required){
        log_msg("Нет основных данных выбранной категории. Проверьте источник");
        return false;
    }
    for(int i=0;i<EXTRA;i++)if(required&CATEGORY(i))
        for(int j=0;j<counts[i];j++)if(!seen[i][j]){
            log_msg("Нет данных: %s",filters[i][j]);return false;
        }
    return true;
}

// Use the same traversal rules for estimation and copying. Only preset paths
// may be skipped on a read permission error. Never ignore a destination error.
static int preset_error(const char *path, int err, bool copying) {
    if (err==EACCES || err==EPERM) {
        if(copying) {
            ++skipped;
            log_msg("Пропуск %s (%d): %s",error_name(err),err,path);
        }else ++skipped;
        return 0;
    }
    log_msg("Чтение %s (%d): %s",error_name(err),err,path);
    return -1;
}

static int preset_walk(const BackupSource *root,const char *src, const char *dst, unsigned depth,
                       uint64_t *bytes, uint64_t limit) {
    unsigned before=packages;
    if(depth>32) { log_msg("Превышена глубина папок: %s",src); return -1; }
    DIR *dir=open_folder(src);
    if (!dir) return preset_error(src,errno,dst!=NULL);
    int rc=0;
    if(dst && depth && mkdir_p(dst,0700)) {
        log_msg("Создание папки (%d): %s",errno,dst);
        closedir(dir);
        return -1;
    }
    for(;;) {
        errno=0;
        struct dirent *entry=readdir(dir);
        if(!entry) {
            if(errno) { log_msg("Список файлов (%d): %s",errno,src); rc=-1; }
            break;
        }
        const char *name=entry->d_name;
        if(!strcmp(name,".") || !strcmp(name,"..")) continue;
        if(depth<=1){
            const char *key=name;
            char child[520];
            if(depth==1 && group_of(root->relative)==DLC){
                if(snprintf(child,sizeof child,"%s/%s",strrchr(src,'/')+1,name)>=(int)sizeof child){rc=-1;break;}
                key=child;
            }
            if(!accept_path(root->relative,key,depth)) continue;
        }
        char from[1024], to[1024];
        if(snprintf(from,sizeof from,"%s/%s",src,name)>=(int)sizeof from ||
           (dst && snprintf(to,sizeof to,"%s/%s",dst,name)>=(int)sizeof to)) {
            log_msg("Слишком длинный путь: %s",name); rc=-1; break;
        }
        struct stat st;
        if(readable_info(from,&st)) {
            if(errno==ELOOP) continue;
            rc=preset_error(from,errno,dst!=NULL);
        } else if(S_ISDIR(st.st_mode)) {
            ++objects;
            rc=preset_walk(root,from,dst?to:NULL,depth+1,bytes,limit);
        } else if(S_ISREG(st.st_mode)) {
            if(st.st_size<0 || *bytes>limit || (uint64_t)st.st_size>limit-*bytes) {
                log_msg("Размер источника изменился: %s",from); rc=-1; break;
            }
            ++objects;
            payload(root,from,st.st_size);
            if(!dst) {
                view_add(root->relative,from+strlen(root->src),(uint64_t)st.st_size);
                *bytes+=(uint64_t)st.st_size; ++preset_files;
            }
            else if(!depth && mkdir_p(dst,0700)){ log_msg("Создание папки (%d): %s",errno,dst);rc=-1; }
            else {
                rc=copy_file_split_aware(from,to,false,bytes,limit);
                if(rc) log_msg("Копирование %s (%d): %s",error_name(errno),errno,from);
            }
        }
        if(rc) break;
    }
    closedir(dir);
    if(!rc && depth==1 && group_of(root->relative)==GAMES && !metadata(root->relative) && before==packages){
        log_msg("Нет пакета игры: %s",src);
        return -1;
    }
    return rc;
}

BackupOptions backup_options(unsigned mask) {
    return (BackupOptions){
        .include_apps=(mask & CATEGORY(GAMES))!=0,
        .include_savedata=(mask & CATEGORY(SAVES))!=0,
        .include_media=(mask & CATEGORY(CAPTURES))!=0,
        .preferences=(mask & CATEGORY(PREFERENCES))!=0,
        .include_dlc=(mask & CATEGORY(DLC))!=0,
        .themes=(mask & CATEGORY(THEMES))!=0,
        .trophies=(mask & CATEGORY(TROPHIES))!=0,
        .include_sys_dbs=(mask & CATEGORY(DATABASES))!=0,
        .omit_custom=!(mask & CATEGORY(EXTRA))
    };
}

int category_size(int category,uint64_t *size,unsigned *files){
    *size=0; *files=0;
    if(category==EXTRA){
        if(!custom_walk(NULL,size,0)) return -1;
        *files=custom_file_count();
        return 0;
    }
    BackupOptions opt=backup_options(CATEGORY(category));
    reset_payload();
    collect_sources(&opt);
    for(unsigned i=0;i<source_count;++i)
        if(preset_walk(&sources[i],sources[i].src,NULL,0,size,UINT64_MAX)) return -1;
    if(!complete_selection(&opt)){*size=0;return -1;}
    *files=preset_files;
    return skipped ? 1:0;
}

static int create_checked(const char *store, const BackupOptions *opts) {
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    char slot_name[64];
    snprintf(slot_name, sizeof(slot_name), "%04d%02d%02d_%02d%02d_00",
             t ? (t->tm_year + 1900) : 2026,
             t ? (t->tm_mon + 1) : 11,
             t ? t->tm_mday : 29,
             t ? t->tm_hour : 12,
             t ? t->tm_min : 0);

    char backup_root[1024];


    if(!path_exists(store) && mkdir_p(store,0700)){ log_msg("Не удалось создать каталог копий (%d)",errno); return -1; }
    reset_payload();
    collect_sources(opts);
    for(unsigned i=0;i<source_count;++i) {
        ui_set_progress(NULL,sources[i].src,0,0);
        if(preset_walk(&sources[i],sources[i].src,NULL,0,&estimate,UINT64_MAX)){log_msg("Не удалось оценить %s",sources[i].src);return -1;}
    }
    if(!complete_selection(opts))return BACKUP_NO_INPUT;
    uint64_t total_bytes=estimate;
    uint64_t custom_size = 0;
    if (!opts->omit_custom && !custom_walk(NULL, &custom_size, 0)) return -1;
    if (UINT64_MAX-total_bytes < custom_size) { log_msg("Слишком большой объём данных"); return -1; }
    total_bytes += custom_size;
    uint64_t disk_free = get_free_space(store);
    int space_error=errno;

    unsigned custom_files=opts->omit_custom ? 0 : custom_file_count();
    log_msg("Папок по умолчанию: %u, отмечено путей: %d",source_count,opts->omit_custom ? 0 : explorer.picked);
    log_msg("Файлов: %u, размер: %llu байт",preset_files+custom_files,(unsigned long long)total_bytes);
    if(space_error) log_msg("statfs: %s (%d), объём неизвестен",error_name(space_error),space_error);
    else log_msg("Свободно: %llu байт",(unsigned long long)disk_free);
    if(!preset_files && !custom_files) {
        log_msg("Нет доступных файлов. Выберите файл в проводнике");
        return BACKUP_NO_INPUT;
    }
    const uint64_t reserve=1024ULL*1024*1024;
    if(space_error) {
        if(!opts->confirm_small){
            log_msg("Объём %llu байт; свободное место неизвестно. OPTIONS для явного подтверждения",
                    (unsigned long long)total_bytes);
            return BACKUP_CONFIRM_SPACE;
        }
        log_msg("Подтверждена копия при неизвестном свободном месте: %llu байт",
                (unsigned long long)total_bytes);
    } else if (disk_free <= reserve || total_bytes > disk_free - reserve) {
        log_msg("Нужно %.2f ГБ с резервом, доступно %.2f ГБ",1.0+total_bytes/1073741824.0,disk_free/1073741824.0);
        return -1;
    }

    for (int n = 0; ; ++n) {
        snprintf(slot_name + 14, sizeof(slot_name)-14, "%02d", n);
        int len = snprintf(backup_root, sizeof(backup_root), "%s/%s", store, slot_name);
        if (len < 0 || (size_t)len >= sizeof(backup_root)) return -1;
        if (!mkdir(backup_root, 0700)) break;
        if (errno != EEXIST || n >= 99) {
            log_msg("mkdir (%d): %s", errno, backup_root);
            return -1;
        }
    }

    reset_payload();
    tree_start(backup_root);
    uint64_t done_bytes = 0;
    ui_set_progress("BACKUP IN PROGRESS", "Подготовка...", 0, total_bytes);

    for(unsigned i=0;i<source_count;i++){
        char dst[1024];
        snprintf(dst,sizeof dst,"%s/%s",backup_root,sources[i].relative);
        log_msg("Копирование %s",sources[i].src);
        ui_set_progress(NULL,sources[i].src,done_bytes,total_bytes);
        if(preset_walk(&sources[i],sources[i].src,dst,0,&done_bytes,estimate)) return -1;
    }
    if(done_bytes!=estimate || !complete_selection(opts)){
        log_msg("Состав или размер файлов изменился. Повторите копирование");
        return -1;
    }
    uint64_t extra = 0;
    if (!opts->omit_custom && !custom_walk(backup_root, &extra, custom_size)) return -1;
    if ((!opts->omit_custom && custom_file_count()!=custom_files) || extra != custom_size) { log_msg("Размер файлов изменился за время копирования"); return -1; }
    done_bytes += extra;
    if (!done_bytes && !preset_files && !custom_files) {
        log_msg("Нет доступных файлов для копирования");
        return -1;
    }
    ui_set_progress(NULL,"Проверка SHA-256",0,total_bytes);
    if(!tree_end(digest) || !verify_tree(backup_root,digest)){
        log_msg("Ошибка проверки SHA-256. Архив не завершён");return -1;
    }
    if (write_detailed_manifest(backup_root, slot_name, opts) != 0) {
        log_msg("Запись manifest.json (%d): %s",errno,slot_name);
        return -1;
    }
    ui_set_progress("BACKUP COMPLETED SUCCESSFULLY", slot_name, total_bytes, total_bytes);
    if(skipped){
        log_msg("Копия %s / пропущено: %u",slot_name,skipped);
        notify_ps4("PS4 Backup: partial copy (%s)",slot_name);
        return 1;
    }
    log_msg("%s",backup_root);
    notify_ps4("PKG_BACKUP: Backup completed (%s)", slot_name);
    return 0;
}

int backup_create(const char *store,const BackupOptions *opts){
    int rc=create_checked(store,opts);
    tree_reset();
    return rc;
}

// Never create the mount point itself. Check each component without following links.
static bool directory(const char *path) {
    struct stat s;
    if(readable_info(path,&s))return false;
    if(S_ISDIR(s.st_mode))return true;
    errno=ENOTDIR;
    return false;
}

static bool usb_base(const char *usb, char path[128], bool create) {
    if (!usb[0] || strlen(usb) >= 64 || !directory(usb)) return false;
    strcpy(path, usb);
    const char *parts[] = {"/PS4", "/EXPORT", "/BACKUP"};
    for (int i=0; i<3; ++i) {
        strcat(path, parts[i]);
        if(directory(path))continue;
        if(!create || errno!=ENOENT || (mkdir(path,0700) && errno!=EEXIST) || !directory(path))return false;
    }
    return true;
}

int usb_slots(const char *usb, char slots[][64], int limit) {
    char base[128];
    return usb_base(usb, base, false) ? scan_backups(base, slots, limit) : 0;
}
int stock_backup_count(const char *usb) {
    char base[128];
    if(!usb_base(usb,base,false))return 0;
    DIR *dir=open_folder(base);
    if(!dir)return 0;
    int count=0;
    struct dirent *entry;
    while(count<128 && (entry=readdir(dir))){
        if(entry->d_name[0]=='.' || strlen(entry->d_name)>63)continue;
        char path[256];struct stat st;
        if(snprintf(path,sizeof path,"%s/%s/archive.dat",base,entry->d_name)>=(int)sizeof path)continue;
        if(!readable_info(path,&st) && S_ISREG(st.st_mode))count++;
    }
    closedir(dir);
    return count;
}
static int stock_part_name(const char *name) {
    if(!strcmp(name,"archive.dat"))return 0;
    if(strlen(name)!=15 || strncmp(name,"archive",7) || strcmp(name+11,".dat"))return -1;
    int number=0;
    for(int i=7;i<11;i++){
        if(name[i]<'0' || name[i]>'9')return -1;
        number=number*10+name[i]-'0';
    }
    return number>0?number:-1;
}
bool stock_inspect(const char *path,StockSummary *summary) {
    if(!path || !summary || strlen(path)>=sizeof summary->folder){errno=ENAMETOOLONG;return false;}
    char folder[sizeof summary->folder];
    snprintf(folder,sizeof folder,"%s",path);
    struct stat st;
    if(readable_info(path,&st)){return false;}
    if(S_ISREG(st.st_mode)){
        char *name=strrchr(folder,'/');
        if(stock_part_name(name?name+1:folder)<0 || !name){errno=EINVAL;return false;}
        if(name==folder)name[1]=0;
        else *name=0;
    }else if(!S_ISDIR(st.st_mode)){errno=EINVAL;return false;}
    DIR *dir=open_folder(folder);
    if(!dir)return false;
    // The stock format numbers at most 9999 additional parts. Keep the table
    // bounded while still accounting for every part of a large backup.
    static uint64_t sizes[10000];
    static unsigned char seen[10000];
    memset(seen,0,sizeof seen);
    memset(summary,0,sizeof *summary);
    snprintf(summary->folder,sizeof summary->folder,"%s",folder);
    int max=0;
    struct dirent *entry;
    int read_error=0;
    for(;;){
        errno=0;
        entry=readdir(dir);
        if(!entry){read_error=errno;break;}
        int index=stock_part_name(entry->d_name);
        if(index<0)continue;
        char full[1024];
        if(snprintf(full,sizeof full,"%s/%s",folder,entry->d_name)>=(int)sizeof full ||
           readable_info(full,&st) || !S_ISREG(st.st_mode) || st.st_size<=0){
            summary->unreadable++;
            continue;
        }
        seen[index]=1;sizes[index]=(uint64_t)st.st_size;
        if(index>max)max=index;
    }
    closedir(dir);
    if(read_error){errno=read_error;return false;}
    view_begin();
    for(int i=0;i<=max;i++){
        if(!seen[i]){
            if(i || max)summary->missing++;
            continue;
        }
        char name[32];
        if(i)snprintf(name,sizeof name,"archive%04d.dat",i);
        else snprintf(name,sizeof name,"archive.dat");
        view_add("",name,sizes[i]);
        summary->parts++;
        summary->bytes+=sizes[i];
    }
    summary->has_start=seen[0]!=0;
    view.active=false;
    if(!summary->parts){errno=ENOENT;return false;}
    return true;
}
bool usb_backup_base(const char *usb,char *out,size_t cap){
    char base[128];
    if(!usb_base(usb,base,true) || strlen(base)+1>cap)return false;
    strcpy(out,base);return true;
}

static bool join_path(char out[1024], const char *parent, const char *name) {
    int len = snprintf(out, 1024, "%s/%s", parent, name);
    return len > 0 && len < 1024;
}

// First pass sizes the archive. Second pass preserves existing .partNNN files verbatim.
static bool walk_slot(const char *src, const char *dst, unsigned depth,
                      uint64_t *bytes, uint64_t total) {
    if (depth > 32 || !directory(src)) return false;
    DIR *dir = open_folder(src);
    if (!dir) return false;
    bool ok = false;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) { ok = errno == 0; break; }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") ||
            (!depth && !strcmp(name, "manifest.json"))) continue;
        if (!depth && (!strcasecmp(name, "manifest.json") || !strcasecmp(name, ".manifest.tmp"))) break;
        char from[1024], to[1024];
        struct stat st;
        if (!join_path(from, src, name) || readable_info(from, &st) ||
            (dst && !join_path(to, dst, name))) break;
        if (S_ISDIR(st.st_mode)) {
            if ((dst && mkdir(to, 0700)) ||
                !walk_slot(from, dst ? to : NULL, depth+1, bytes, total)) break;
        } else if (S_ISREG(st.st_mode) && st.st_size >= 0 &&
                   (uint64_t)st.st_size <= FAT32_SPLIT_CHUNK_SIZE) {
            if (!dst) {
                if (UINT64_MAX - *bytes < (uint64_t)st.st_size) break;
                if(!tree_read(from,st.st_size))break;
                if(view.active) view_add("",from+strlen(view.root)+1,(uint64_t)st.st_size);
                *bytes += st.st_size;
            } else {
                if ((uint64_t)st.st_size > total - *bytes || !readable_info(to, &st) || errno != ENOENT) break;
                if (copy_file_split_aware(from, to, false, bytes, total) || *bytes > total) break;
            }
        } else break;
    }
    closedir(dir);
    return ok;
}

static bool hash_size(const char *root,char actual[65],uint64_t *size){
    uint64_t bytes=0;
    tree_start(root);
    bool ok=walk_slot(root,NULL,0,&bytes,0) && tree_end(actual);
    tree_reset();
    if(ok && size)*size=bytes;
    return ok;
}
static bool verify_tree(const char *root,const char *expected){
    char actual[65];
    return hash_size(root,actual,NULL) && !strcmp(actual,expected);
}
// Accept only the fixed header emitted by this writer. Old V2 archives
// can be viewed but cannot be certified against a missing baseline.
static int read_digest(const char *root,char hash[65]){
    char path[1024],line[192];
    struct stat st;
    if(!join_path(path,root,"manifest.json") || readable_info(path,&st) ||
       !S_ISREG(st.st_mode) || st.st_size<64 || st.st_size>16777216)return 0;
    FILE *f=fopen(path,"rb");
    if(!f)return 0;
    int version=0;
    if(fgets(line,sizeof line,f) && !strcmp(line,"{\n") && fgets(line,sizeof line,f)){
        if(!strcmp(line,"  \"format\": \"PS4_NON_DESTRUCTIVE_BACKUP_V2\",\n"))version=2;
        else if(!strcmp(line,"  \"format\": \"PS4_NON_DESTRUCTIVE_BACKUP_V3\",\n") &&
                fgets(line,sizeof line,f)){
            const char prefix[]="  \"tree_sha256\": \"";
            const char *data=line+sizeof(prefix)-1;
            if(!strncmp(line,prefix,sizeof(prefix)-1) && strspn(data,"0123456789abcdef")==64 &&
               !strcmp(data+64,"\",\n")){
                memcpy(hash,data,64);hash[64]=0;version=3;
            }
        }
    }
    if(fseek(f,-3,SEEK_END) || fread(line,1,3,f)!=3 || memcmp(line,"\n}\n",3)) version=0;
    fclose(f);
    return version;
}

static bool manifest_hash(const char *file,unsigned char hash[32],uint64_t *size){
    struct stat st;
    if(readable_info(file,&st) || !S_ISREG(st.st_mode) || st.st_size<=0 || st.st_size>16777216)return false;
    FILE *f=fopen(file,"rb");
    if(!f)return false;
    unsigned char buf[8192];
    Sha256 sha;sha_init(&sha);
    size_t n;
    while((n=fread(buf,1,sizeof buf,f))>0){
        sha_add(&sha,buf,n);
        if(sha.len>(uint64_t)st.st_size)break;
    }
    bool ok=!ferror(f) && sha.len==(uint64_t)st.st_size;
    if(fclose(f) || !ok)return false;
    if(size)*size=sha.len;
    sha_end(&sha,hash);
    return true;
}

static enum TransferResult transfer_error(char *message,const char *reason){
    snprintf(message,160,"%s",reason);
    return TRANSFER_ERROR;
}
static enum TransferResult storage_error(char *message,const char *path,const char *op,int code){
    snprintf(message,160,"%s (%d) / %s / %s",error_name(code),code,op,path);
    return TRANSFER_ERROR;
}

// Offer a different local destination only before creating the slot. Never
// redirect an import onto the source USB or switch after a partial write.
static enum TransferResult target_error(char *message,const char *path,const char *op,int code){
    if(reviewed_import && !switched_folder && !separate_copy &&
       (code==EACCES || code==EPERM || code==EROFS)){
        const char *other=local_archive(!reviewed_secondary);
        struct stat st;
        int rc=readable_info(other,&st);
        if((!rc && S_ISDIR(st.st_mode)) || (rc && errno==ENOENT)){
            view.offer=OFFER_FOLDER;
            snprintf(message,160,"Нет доступа к %.70s (%s %d, %s)",path,error_name(code),code,op);
            return TRANSFER_ERROR;
        }else{
            int reason=rc?errno:ENOTDIR;
            log_msg("%s (%d) / %s / %s",error_name(code),code,op,path);
            log_msg("%s (%d) / open / %s",error_name(reason),reason,other);
            return transfer_error(message,"Обе папки PS4 недоступны. Архив остался на USB. См. журнал");
        }
    }
    return storage_error(message,path,op,code);
}

bool accept_transfer_offer(bool *secondary){
    if(!secondary || *secondary!=reviewed_secondary || !reviewed_hash[0])return false;
    if(view.offer==OFFER_FOLDER && reviewed_import && !switched_folder){
        switched_folder=true;
        reviewed_secondary=!reviewed_secondary;
        *secondary=reviewed_secondary;
    }else if(view.offer==OFFER_SEPARATE && !separate_copy){
        separate_copy=true;
    }else return false;
    view.offer=OFFER_NONE;
    return true;
}

// Preserve YYYYMMDD_HHMM_NN so the existing scanner can open either copy.
static bool free_slot(const char *target,const char *name){
    char path[1024],candidate[17];
    struct stat st;
    for(int i=0;i<100;i++){
        snprintf(candidate,sizeof candidate,"%.14s%02d",name,i);
        if(!strcmp(candidate,name))continue;
        if(!join_path(path,target,candidate)){errno=ENAMETOOLONG;return false;}
        if(!readable_info(path,&st))continue;
        if(errno!=ENOENT)return false;
        strcpy(extra_name,candidate);
        return true;
    }
    errno=EEXIST;
    return false;
}

enum TransferResult transfer_slot(const char *usb,const char *name,bool importing,
                                  bool secondary,bool confirmed,char message[160]){
    char base[128],src[1024],dst[1024],manifest[1024],temp[1024],final[1024];
    view.offer=OFFER_NONE;
    const char *local=local_archive(secondary);
    if(!slot_name_ok(name) || !usb[0] || strlen(usb)>=64)
        return transfer_error(message,"Проверьте USB и откройте архив заново");
    if(!usb_base(usb,base,!importing))return storage_error(message,usb,"USB",errno);
    const char *target=importing?local:base;
    if(!join_path(src,importing?base:local,name) || !join_path(manifest,src,"manifest.json"))
        return transfer_error(message,"Слишком длинный путь архива");
    if(!reviewed_hash[0] || reviewed_secondary!=secondary || reviewed_import!=importing ||
       strcmp(view.root,src) || !directory(src))
        return transfer_error(message,"Источник изменился. Откройте архив заново");

    // Never create a missing mount or redirect an import back to USB.
    struct stat st;
    if(readable_info(target,&st)){
        if(errno!=ENOENT || !importing)return target_error(message,target,"open",errno);
        if(mkdir(target,0700))return target_error(message,target,"mkdir",errno);
        if(readable_info(target,&st))return target_error(message,target,"open",errno);
    }
    if(!S_ISDIR(st.st_mode))return storage_error(message,target,"open",ENOTDIR);
    if(separate_copy && !extra_name[0] && !free_slot(target,name)){
        if(errno==EEXIST)return transfer_error(message,"Заняты все номера от 00 до 99. Запись отменена");
        return storage_error(message,target,"open",errno);
    }
    if(!join_path(dst,target,separate_copy?extra_name:name) ||
       !join_path(temp,dst,".manifest.tmp") || !join_path(final,dst,"manifest.json"))
        return transfer_error(message,"Слишком длинный путь архива");
    bool exists=!readable_info(dst,&st);
    if(!exists && errno!=ENOENT)return target_error(message,dst,"open",errno);
    if(exists && separate_copy)
        return transfer_error(message,"Свободный номер занят. Откройте архив заново");
    uint64_t meta,bytes,done=0;
    unsigned char fingerprint[32];
    if(!manifest_hash(manifest,fingerprint,&meta) || memcmp(fingerprint,reviewed_manifest,32))
        return transfer_error(message,"manifest.json изменён или недоступен. Повторите просмотр");
    if(!exists){
        int error=probe_write(target);
        if(error)return target_error(message,target,"write",error);
        if(view.bytes>UINT64_MAX-meta)return transfer_error(message,"Слишком большой архив");
        uint64_t space=get_free_space(target),reserve=importing?1073741824ULL:0;
        int space_error=errno;
        if(space_error){
            log_msg("statfs %s (%d) %s",error_name(space_error),space_error,target);
            if(!confirmed){
                snprintf(message,160,"Место неизвестно. Для переноса нужно %.2f МБ",(view.bytes+meta)/1048576.0);
                return TRANSFER_CONFIRM;
            }
        }else if(space<=reserve || view.bytes+meta>space-reserve){
            snprintf(message,160,"Мало места. Нужно %.2f МБ с резервом, свободно %.2f МБ",
                     (view.bytes+meta)/1048576.0+reserve/1048576.0,space/1048576.0);
            return TRANSFER_ERROR;
        }
    }
    char actual[65];
    if(!hash_size(src,actual,&bytes) || bytes!=view.bytes || strcmp(actual,reviewed_hash))
        return transfer_error(message,"Ошибка SHA-256 или архив изменился после просмотра");
    if(exists){
        view.offer=OFFER_SEPARATE;
        if(!S_ISDIR(st.st_mode) || !manifest_hash(final,fingerprint,NULL))
            return transfer_error(message,"Имя занято или копия неполная. Перезапись отменена");
        if(memcmp(fingerprint,reviewed_manifest,32) || !verify_tree(dst,reviewed_hash))
            return transfer_error(message,"Имя совпало, содержимое отличается или повреждено. Запись отменена");
        snprintf(message,160,"Архив совпадает по SHA-256. Перенос пропущен: %.74s",dst);
        return TRANSFER_DUPLICATE;
    }
    uint64_t total=meta+bytes;
    if(mkdir(dst,0700))return target_error(message,dst,"mkdir",errno);
    if(!walk_slot(src,dst,0,&done,total) || done!=bytes){
        log_msg("Неполная папка %s",dst);
        return transfer_error(message,"Перенос прерван. Папка неполная, оригинал сохранён");
    }
    if(!verify_tree(dst,reviewed_hash))
        return transfer_error(message,"Ошибка SHA-256 после переноса. Копия не завершена");
    if(!readable_info(temp,&st) || errno!=ENOENT ||
       copy_file_split_aware(manifest,temp,false,&done,total) || done!=total ||
       !manifest_hash(temp,fingerprint,NULL) || memcmp(fingerprint,reviewed_manifest,32) ||
       !readable_info(final,&st) || errno!=ENOENT || rename(temp,final))
        return transfer_error(message,"Сбой записи manifest.json. Копия не завершена");
    snprintf(message,160,"Архив проверен и скопирован: %.96s",dst);
    return TRANSFER_DONE;
}

// Read-only restore preflight. Compare bytes, not only names or file sizes.
// A split archive part and a truncated preview remain unknown.
static int equal_files(const char *a,const char *b,uint64_t size){
    FILE *left=fopen(a,"rb"),*right=fopen(b,"rb");
    if(!left || !right){if(left)fclose(left);if(right)fclose(right);return -1;}
    static unsigned char x[65536],y[65536]; int same=1;
    while(size){size_t n=size>sizeof x?sizeof x:(size_t)size;
        if(fread(x,1,n,left)!=n || fread(y,1,n,right)!=n){same=-1;break;}
        if(memcmp(x,y,n)){same=0;break;}
        size-=n;
    }
    if(same==1 && (fgetc(left)!=EOF || fgetc(right)!=EOF))same=-1;
    if(ferror(left)||ferror(right))same=-1;
    fclose(left);fclose(right);return same;
}
static void restore_preflight(void){
    view.duplicate=view.conflict=view.missing=view.unknown=0;
    for(int i=0;i<view.count;i++){
        const char *rel=view.rows[i].path,*target=NULL;
        char dst[1024],src[1024];
        size_t n=strlen(rel);
        if(n>=8 && !strncmp(rel+n-8,".part",5) && strspn(rel+n-3,"0123456789")==3){view.unknown++;continue;}
        if(!strncmp(rel,"user/",5))target=rel;
        else if(!strncmp(rel,"system_data_ref/",16)){
            int len=!strncmp(rel,"system_data_ref/mms/",20)?
                snprintf(dst,sizeof dst,"/system_data/priv/mms/%s",rel+20):
                snprintf(dst,sizeof dst,"/system_data/%s",rel+16);
            if(len<0 || len>=(int)sizeof dst){view.unknown++;continue;}
            target=dst;
        }else if(!strncmp(rel,"custom/",7))target=rel+7;
        if(!target){view.unknown++;continue;}
        if(target!=dst && snprintf(dst,sizeof dst,"/%s",target)>=sizeof dst){view.unknown++;continue;}
        struct stat st;
        if(readable_info(dst,&st)){
            if(errno==ENOENT)view.missing++;else view.unknown++;
            continue;
        }
        if(!S_ISREG(st.st_mode)){view.unknown++;continue;}
        if(st.st_size<0 || (uint64_t)st.st_size!=view.rows[i].bytes){view.conflict++;continue;}
        if(snprintf(src,sizeof src,"%s/%s",view.root,rel)>=sizeof src){view.unknown++;continue;}
        int same=equal_files(src,dst,view.rows[i].bytes);
        if(same<0)view.unknown++;
        else if(same)view.duplicate++;
        else view.conflict++;
    }
    view.unknown+=view.total-view.count;
}

bool view_archive(const char *usb,const char *name,bool importing,bool secondary){
    view_begin();
    char base[128],manifest[1024],expected[65],actual[65];
    bool ok=slot_name_ok(name) && (!importing || usb_base(usb,base,false));
    if(ok){
        int n=snprintf(view.root,sizeof view.root,"%s/%s",importing?base:local_archive(secondary),name);
        ok=n>0 && n<(int)sizeof view.root && join_path(manifest,view.root,"manifest.json");
    }
    int version=ok?read_digest(view.root,expected):0;
    view.legacy=version==2;
    bool valid=version && manifest_hash(manifest,reviewed_manifest,NULL) &&
               hash_size(view.root,actual,NULL) && view.total && (version==2 || !strcmp(actual,expected));
    view.active=false;
    if(valid){
        strcpy(reviewed_hash,actual);
        reviewed_secondary=secondary;
        reviewed_import=importing;
        if(importing)restore_preflight();
    }
    return valid;
}
