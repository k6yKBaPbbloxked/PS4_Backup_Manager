#include "fs_utils.h"
#include "logger.h"
#include "ui_fb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>

#define COPY_BUF_SIZE (4 * 1024 * 1024) // 4 MB I/O buffer

bool find_usb_mount(char *out_path, size_t max_len) {
    char candidate[64];
    struct stat st;
    for (int i = 0; i < 8; i++) {
        snprintf(candidate, sizeof(candidate), "/mnt/usb%d", i);
        if (stat(candidate, &st) == 0 && S_ISDIR(st.st_mode)) {
            char probe[96];
            snprintf(probe, sizeof(probe), "%s/.pkg_backup_probe", candidate);
            FILE *f = fopen(probe, "w");
            if (f) {
                fclose(f);
                unlink(probe);
                snprintf(out_path, max_len, "%s", candidate);
                return true;
            }
        }
    }
    return false;
}

/*
 * OpenOrbis v0.5.4 does not provide a usable filesystem-capacity query to a
 * normal title process: statfs is not declared by its sysroot, and the SDK's
 * statvfs wrapper does not populate the caller's result structure. Do not
 * import a kernel-only symbol or report fabricated capacity. Zero means
 * "unknown"; callers must treat it as unavailable and let writes report
 * ENOSPC if the target volume fills up.
 */
uint64_t get_free_space(const char *mount_path) {
    (void)mount_path;
    return 0;
}

int mkdir_p(const char *path, int mode) {
    char tmp[1024];
    char *p = NULL;
    size_t len;

    snprintf(tmp, sizeof(tmp), "%s", path);
    len = strlen(tmp);
    if (len == 0) return -1;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';

    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
        return -1;
    }
    return 0;
}

bool path_exists(const char *path) {
    struct stat st;
    return (stat(path, &st) == 0);
}

uint64_t get_file_size(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (uint64_t)st.st_size;
}

uint64_t get_dir_size(const char *path) {
    DIR *dir = opendir(path);
    if (!dir) return 0;

    uint64_t total = 0;
    struct dirent *entry;
    char full_path[1024];
    struct stat st;

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        snprintf(full_path, sizeof(full_path), "%s/%s", path, entry->d_name);
        if (lstat(full_path, &st) == 0) {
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

int copy_file_split_aware(const char *src, const char *dst, bool backup_existing,
                          uint64_t *global_done, uint64_t global_total) {
    uint64_t src_size = get_file_size(src);
    FILE *in = fopen(src, "rb");
    if (!in) {
        log_msg("ERR: Cannot open src %s (errno=%d)", src, errno);
        return -1;
    }

    uint8_t *buf = (uint8_t *)malloc(COPY_BUF_SIZE);
    if (!buf) {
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

    FILE *out = fopen(current_dst, "wb");
    if (!out) {
        log_msg("ERR: Cannot open dst %s (errno=%d)", current_dst, errno);
        free(buf);
        fclose(in);
        return -1;
    }

    size_t n;
    int err = 0;
    uint64_t since_ui = 0;

    while ((n = fread(buf, 1, COPY_BUF_SIZE, in)) > 0) {
        if (need_split && (part_written + n > FAT32_SPLIT_CHUNK_SIZE)) {
            fflush(out);
            fclose(out);
            part_idx++;
            part_written = 0;
            snprintf(current_dst, sizeof(current_dst), "%s.part%03d", dst, part_idx);
            out = fopen(current_dst, "wb");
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

        part_written += n;
        if (global_done) *global_done += n;
        since_ui += n;

        // Refresh progress bar every ~16 MB
        if (since_ui >= (16 * 1024 * 1024)) {
            since_ui = 0;
            ui_set_progress(NULL, dst, global_done ? *global_done : 0, global_total);
        }
    }

    free(buf);
    if (out) {
        fflush(out);
        fclose(out);
    }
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
    DIR *dir = opendir(src_dir);
    if (!dir) {
        return 0; // Optional directory does not exist
    }

    if (mkdir_p(dst_dir, 0777) != 0) {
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

        snprintf(src_path, sizeof(src_path), "%s/%s", src_dir, entry->d_name);
        snprintf(dst_path, sizeof(dst_path), "%s/%s", dst_dir, entry->d_name);

        if (lstat(src_path, &st) != 0) continue;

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
