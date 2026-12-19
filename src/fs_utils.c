#include "integrity.h"
#include "fs_utils.h"
#include "logger.h"
#include "ui_fb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>

#include <sys/statfs.h>

#define COPY_BUF_SIZE (4 * 1024 * 1024) // 4 MB I/O buffer

// PS4 returns a 120-byte FreeBSD record. In the 0.5.4 musl headers,
// sizeof(mode_t) can move st_size to 80 (the native block count).
#if defined(PS4_NATIVE_FS) || defined(TEST_NATIVE_STAT)
static bool sdk_record;
static void decode_ps4_stat(const unsigned char *raw,struct stat *st){
    uint16_t mode;
    uint32_t device,inode;
    int64_t bytes;
    memcpy(&device,raw,4);
    memcpy(&inode,raw+4,4);
    memcpy(&mode,raw+8,2);
    memcpy(&bytes,raw+72,8);
    memset(st,0,sizeof *st);
    st->st_dev=device;st->st_ino=inode;st->st_mode=mode;st->st_size=bytes;
}
#endif
int file_info(int fd,struct stat *st){
#ifdef PS4_NATIVE_FS
    union { struct stat aligned; unsigned char raw[512]; } result={0};
    if(fstat(fd,&result.aligned))return -1;
    if(sdk_record)*st=result.aligned;
    else decode_ps4_stat(result.raw,st);
    return 0;
#else
    return fstat(fd,st);
#endif
}

// Keep a no-follow descriptor until the stream's identity has been checked.
// No speculative readdir/rewind: the caller sees the first record exactly once.
DIR *open_folder(const char *path){
    int fd=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    if(fd<0)return NULL;
    DIR *d=opendir(path);
    int err=d?0:errno;
    if(d){
        struct stat pin,current;
        if(file_info(fd,&pin) || file_info(dirfd(d),&current))err=errno?errno:EIO;
        else if(!S_ISDIR(current.st_mode) || pin.st_dev!=current.st_dev ||
                pin.st_ino!=current.st_ino)err=EIO;
        if(err){closedir(d);d=NULL;}
    }
    close(fd);
    if(!d)errno=err;
    return d;
}

int probe_write(const char *path){
    char file[1024];
    int n=snprintf(file,sizeof file,"%s/.ps4backup-XXXXXX",path);
    if(n<0 || n>=sizeof file)return ENAMETOOLONG;
    int fd=mkstemp(file);
    if(fd<0)return errno?errno:EIO;
    int e=write(fd,"1",1)==1?0:EIO;
    if(close(fd) && !e)e=errno;
    if(unlink(file)){e=errno;log_msg("Не удалён тестовый файл %s",file);}
    return e;
}

// Query the object actually opened, without following a final symlink.
int readable_info(const char *path, struct stat *info) {
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) return -1;
    int result = file_info(fd, info);
    int saved = errno;
    close(fd);
    if (result) errno = saved;
    return result;
}

const char *error_name(int code) {
    switch (code) {
        case EEXIST: return "EEXIST";
        case EIO: return "EIO";
        case ENAMETOOLONG: return "ENAMETOOLONG";
        case EPERM: return "EPERM";
        case EACCES: return "EACCES";
        case ENOENT: return "ENOENT";
        case EROFS: return "EROFS";
        case ENOSPC: return "ENOSPC";
        case ENOTDIR: return "ENOTDIR";
        case ELOOP: return "ELOOP";
        case ENOSYS: return "ENOSYS";
        default: return "errno";
    }
}

static const char *step = "";
const char *storage_step(void) { return step; }

bool prepare_storage_at(const char *path) {
    step = "open";
    int fd = open(path, O_DIRECTORY | O_RDONLY | O_NOFOLLOW);
    if (fd < 0 && errno == ENOENT) {
        step = "mkdir";
        if (mkdir_p(path,0700)) return false;
        step = "open";
        fd = open(path, O_DIRECTORY | O_RDONLY | O_NOFOLLOW);
    }
    if (fd < 0) return false;
    step = "close dir";
    if (close(fd)) return false;
    char probe[256];
    if(snprintf(probe,sizeof probe,"%s/.test-XXXXXX",path)>=(int)sizeof probe){errno=ENAMETOOLONG;return false;}
    step = "mkstemp";
    fd = mkstemp(probe);
    if (fd < 0) return false;
    step = "write";
    ssize_t n = write(fd,"1",1);
    int failure = n < 0 ? errno : n == 1 ? 0 : EIO;
    if(!failure){
        step="fstat";
        struct stat st;
        if(file_info(fd,&st))failure=errno?errno:EIO;
        else if(!S_ISREG(st.st_mode) || st.st_size!=1){
#ifdef PS4_NATIVE_FS
            struct stat alt={0};
            if(!fstat(fd,&alt) && S_ISREG(alt.st_mode) && alt.st_size==1)
                sdk_record=true;
            else
#endif
                failure=EIO;
        }
    }
    if (close(fd) && !failure) { step="close"; failure=errno; }
    if (unlink(probe) && !failure) { step="unlink"; failure=errno; }
    if (failure) { errno=failure; return false; }
    step = "OK";
    return true;
}
bool prepare_storage(void){return prepare_storage_at(BACKUP_DIR);}

bool can_read_db(void) {
    FILE *db = fopen("/system_data/priv/mms/app.db", "rb");
    if (!db) return false;
    bool ok = fgetc(db) != EOF;
    fclose(db);
    return ok;
}

int list_usb_mounts(char paths[][64], int limit) {
    if (!paths || limit <= 0) return 0;
    int count=0;
    for (int i = 0; i < 8; i++) {
        char candidate[64];
        snprintf(candidate, sizeof(candidate), USB_MOUNT_PREFIX "%d", i);
        DIR *dir = open_folder(candidate);
        if (!dir) continue;
        closedir(dir);
        snprintf(paths[count++],64,"%s",candidate);
        if(count==limit)break;
    }
    return count;
}

bool find_usb_mount(char *out_path, size_t max_len) {
    if (!max_len) return false;
    char mounts[8][64];
    int count=list_usb_mounts(mounts,8);
    snprintf(out_path,max_len,"%s",count?mounts[0]:"");
    return count>0;
}

uint64_t get_free_space(const char *mount_path) {
    struct statfs st = {0};
    errno=0;
    if (statfs(mount_path,&st)) {
        int failure=errno ? errno : EIO;
        // A parent is usable only if both paths refer to the same device.
        char parent[1024];
        if(strlen(mount_path)>=sizeof parent){ errno=ENAMETOOLONG; return 0; }
        strcpy(parent,mount_path);
        char *slash=strrchr(parent,'/');
        if(!slash || slash==parent){errno=failure;return 0;}
        *slash=0;
        struct stat target,base;
        if(readable_info(mount_path,&target) || readable_info(parent,&base) ||
           !target.st_dev || target.st_dev!=base.st_dev || statfs(parent,&st)){
            errno=failure;
            return 0;
        }
    }
    if(!st.f_bsize){errno=EIO;return 0;}
    if(st.f_bavail<=0){errno=0;return 0;}
    if((uint64_t)st.f_bavail>UINT64_MAX/st.f_bsize){errno=EOVERFLOW;return 0;}
    errno=0;
    return (uint64_t)st.f_bavail * st.f_bsize;
}

static int ensure_dir(const char *path, int mode) {
    struct stat st;
    if (readable_info(path, &st)) {
        if (errno != ENOENT) return -1;
        if (!mkdir(path, mode)) return 0;
        if (errno != EEXIST || readable_info(path, &st)) return -1;
    }
    if (S_ISDIR(st.st_mode)) return 0;
    errno = ENOTDIR;
    return -1;
}

int mkdir_p(const char *path, int mode) {
    char tmp[1024];
    char *p = NULL;
    size_t len;

    if (strlen(path)>=sizeof tmp) { errno=ENAMETOOLONG; return -1; }
    snprintf(tmp, sizeof(tmp), "%s", path);
    len = strlen(tmp);
    if (len == 0) return -1;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';

    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (ensure_dir(tmp, mode) != 0) {
                return -1;
            }
            *p = '/';
        }
    }
    if (ensure_dir(tmp, mode) != 0) {
        return -1;
    }
    return 0;
}

bool path_exists(const char *path) {
    struct stat st;
    return readable_info(path, &st) == 0;
}

uint64_t get_file_size(const char *path) {
    struct stat st;
    if (readable_info(path, &st) != 0) return 0;
    return (uint64_t)st.st_size;
}

uint64_t get_dir_size(const char *path) {
    DIR *dir = open_folder(path);
    if (!dir) return 0;

    uint64_t total = 0;
    struct dirent *entry;
    char full_path[1024];
    struct stat st;

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        if(snprintf(full_path,sizeof full_path,"%s/%s",path,entry->d_name)>=(int)sizeof full_path) continue;
        if (readable_info(full_path, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                total += get_dir_size(full_path);
            } else if (S_ISREG(st.st_mode)) {
                total += (uint64_t)st.st_size;
            }
        }
    }
    closedir(dir);
    return total;
}

static void preserve_existing_file(const char *dst) {
    if (!path_exists(dst)) return;
    char bak_path[1152];
    snprintf(bak_path, sizeof(bak_path), "%s.bak", dst);
    if (path_exists(bak_path)) {
        snprintf(bak_path, sizeof(bak_path), "%s.bak.%ld", dst, (long)time(NULL));
    }
    rename(dst, bak_path);
}

// Do not truncate existing files, including a split part with a colliding name.
static FILE *new_output(const char *path){
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0)return NULL;
    FILE *f=fdopen(fd,"wb");
    if(!f){int saved=errno;close(fd);errno=saved;}
    return f;
}

int copy_file_split_aware(const char *src, const char *dst, bool backup_existing,
                          uint64_t *global_done, uint64_t global_total) {
    int input = open(src,O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    struct stat info;
    if (input < 0 || file_info(input,&info) || !S_ISREG(info.st_mode) || info.st_size < 0) {
        int error=errno;
        if (input>=0) close(input);
        log_msg("Чтение: %s (%d) %s",error_name(error),error,src);
        return -1;
    }
    uint64_t src_size = info.st_size;
    FILE *in = fdopen(input, "rb");
    if (!in) {
        close(input);
        log_msg("ERR: Cannot open src %s (errno=%d)", src, errno);
        return -1;
    }

    size_t buf_size=COPY_BUF_SIZE;
    uint8_t *buf=NULL;
    while(!(buf=malloc(buf_size)) && buf_size>65536) buf_size/=2;
    if (!buf) {
        log_msg("Недостаточно памяти для буфера");
        fclose(in);
        return -2;
    }

    bool need_split = (src_size > FAT32_SPLIT_CHUNK_SIZE);
    int part_idx = 0;
    uint64_t part_written = 0;
    char current_dst[1152];

    if (need_split) {
        snprintf(current_dst, sizeof(current_dst), "%s.part%03d", dst, part_idx);
    } else {
        snprintf(current_dst, sizeof(current_dst), "%s", dst);
        if (backup_existing) preserve_existing_file(current_dst);
    }

    FILE *out = new_output(current_dst);
    if (!out) {
        log_msg("ERR: Cannot open dst %s (errno=%d)", current_dst, errno);
        free(buf);
        fclose(in);
        return -1;
    }

    Sha256 part;sha_init(&part);
    size_t n;
    int err = 0;
    uint64_t since_ui = 0;

    uint64_t copied=0;
    while ((n = fread(buf, 1, buf_size, in)) > 0) {
        if(n > src_size-copied){err=-3;break;}
        copied+=n;
        if (need_split && (part_written + n > FAT32_SPLIT_CHUNK_SIZE)) {
            if (fclose(out) != 0) {
                out = NULL;
                err = -3;
                break;
            }
            out=NULL;
            if(!tree_record(current_dst,&part)){err=-3;break;}
            sha_init(&part);
            part_idx++;
            part_written = 0;
            snprintf(current_dst, sizeof(current_dst), "%s.part%03d", dst, part_idx);
            out = new_output(current_dst);
            if (!out) {
                log_msg("ERR: Cannot open split chunk %s (errno=%d)", current_dst, errno);
                err = -1;
                break;
            }
        }

        if (fwrite(buf, 1, n, out) != n) {
            log_msg("ERR: Write error on %s (errno=%d)", current_dst, errno);
            err = -3;
            break;
        }

        sha_add(&part,buf,n);
        part_written += n;
        if (global_done) *global_done += n;
        since_ui += n;

        // Refresh progress bar every ~16 MB
        if (since_ui >= (16 * 1024 * 1024)) {
            since_ui = 0;
            ui_set_progress(NULL, dst, global_done ? *global_done : 0, global_total);
        }
    }

    if (ferror(in) || copied!=src_size) err = -3;
    free(buf);
    if (out && fclose(out) != 0) err = -3;
    if (!err && !tree_record(current_dst,&part))err=-3;
    if (err) log_msg("Ошибка копирования (%d): %s",errno,src);
    fclose(in);
    return err;
}

int restore_file_split_aware(const char *src_base, const char *dst, bool backup_existing,
                             uint64_t *global_done, uint64_t global_total) {
    char part0[1152];
    snprintf(part0, sizeof(part0), "%s.part000", src_base);

    if (!path_exists(part0)) {
        // Normal unsplit file
        return copy_file_split_aware(src_base, dst, backup_existing, global_done, global_total);
    }

    // Reassemble .part000, .part001, ... into single dst file on PS4 HDD
    if (backup_existing) preserve_existing_file(dst);

    FILE *out = fopen(dst, "wb");
    if (!out) {
        log_msg("ERR: Cannot open restore dst %s (errno=%d)", dst, errno);
        return -1;
    }

    uint8_t *buf = (uint8_t *)malloc(COPY_BUF_SIZE);
    if (!buf) {
        fclose(out);
        return -2;
    }

    int err = 0;
    uint64_t since_ui = 0;

    for (int part_idx = 0; part_idx < 1000; part_idx++) {
        char part_path[1152];
        snprintf(part_path, sizeof(part_path), "%s.part%03d", src_base, part_idx);
        if (!path_exists(part_path)) {
            if (part_idx == 0) err = -1;
            break;
        }

        FILE *in = fopen(part_path, "rb");
        if (!in) {
            err = -1;
            break;
        }

        size_t n;
        while ((n = fread(buf, 1, COPY_BUF_SIZE, in)) > 0) {
            if (fwrite(buf, 1, n, out) != n) {
                err = -3;
                break;
            }
            if (global_done) *global_done += n;
            since_ui += n;
            if (since_ui >= (16 * 1024 * 1024)) {
                since_ui = 0;
                ui_set_progress(NULL, dst, global_done ? *global_done : 0, global_total);
            }
        }
        fclose(in);
        if (err != 0) break;
    }

    free(buf);
    fflush(out);
    fclose(out);
    return err;
}

static bool is_secondary_split_part(const char *name) {
    const char *p = strstr(name, ".part");
    if (!p) return false;
    return (strcmp(p, ".part000") != 0);
}

int copy_dir_merge(const char *src_dir, const char *dst_dir, bool backup_existing,
                   bool restore_mode, uint64_t *global_done, uint64_t global_total) {
    DIR *dir = open_folder(src_dir);
    if (!dir) {
        log_msg("Нет доступа к %s (код %d)", src_dir, errno);
        return -1;
    }

    if (mkdir_p(dst_dir, 0700) != 0) {
        log_msg("mkdir (%d): %s",errno,dst_dir);
        closedir(dir);
        return -1;
    }

    struct dirent *entry;
    char src_path[1024];
    char dst_path[1024];
    struct stat st;

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        if (restore_mode && is_secondary_split_part(entry->d_name)) {
            continue; // Handled automatically when .part000 is processed
        }

        if (snprintf(src_path,sizeof src_path,"%s/%s",src_dir,entry->d_name)>=(int)sizeof src_path ||
            snprintf(dst_path,sizeof dst_path,"%s/%s",dst_dir,entry->d_name)>=(int)sizeof dst_path) {
            log_msg("Слишком длинный путь: %s",entry->d_name);
            closedir(dir);
            return -1;
        }

        if (readable_info(src_path, &st) != 0) {
            if (errno==ELOOP) continue;
            log_msg("Не удалось проверить %s (код %d)",src_path,errno);
            closedir(dir);
            return -1;
        }

        if (S_ISDIR(st.st_mode)) {
            if (copy_dir_merge(src_path, dst_path, backup_existing, restore_mode, global_done, global_total) != 0) {
                closedir(dir);
                return -1;
            }
        } else if (S_ISREG(st.st_mode)) {
            if (restore_mode) {
                // Strip ".part000" suffix from destination filename if split
                char *part_tag = strstr(dst_path, ".part000");
                if (part_tag) *part_tag = '\0';

                char src_base[1024];
                snprintf(src_base, sizeof(src_base), "%s", src_path);
                char *src_part_tag = strstr(src_base, ".part000");
                if (src_part_tag) *src_part_tag = '\0';

                if (restore_file_split_aware(src_base, dst_path, backup_existing, global_done, global_total) != 0) {
                    closedir(dir);
                    return -1;
                }
            } else {
                if (copy_file_split_aware(src_path, dst_path, backup_existing, global_done, global_total) != 0) {
                    closedir(dir);
                    return -1;
                }
            }
        }
    }

    closedir(dir);
    return 0;
}
