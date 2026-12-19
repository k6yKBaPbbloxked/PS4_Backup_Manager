#ifndef FS_UTILS_H
#define FS_UTILS_H

#include <stddef.h>
#include <dirent.h>
DIR *open_folder(const char *path);
int probe_write(const char *path);
#include <stdint.h>
#include <stdbool.h>

// Split threshold: 3.95 GiB (safe for FAT32 4 GiB - 1 byte limit)
#define FAT32_SPLIT_CHUNK_SIZE (4240000000ULL)

#define BACKUP_DIR "/data/PS4BACKUP"
#ifndef USB_MOUNT_PREFIX
#define USB_MOUNT_PREFIX "/mnt/usb"
#endif
struct stat;
int file_info(int fd,struct stat *st);
int readable_info(const char *path, struct stat *info);
const char *storage_step(void);
const char *error_name(int code);
bool prepare_storage(void);
bool prepare_storage_at(const char *path);
bool can_read_db(void);
bool find_usb_mount(char *out_path, size_t max_len);
int list_usb_mounts(char paths[][64], int limit);
uint64_t get_free_space(const char *mount_path);
int mkdir_p(const char *path, int mode);
bool path_exists(const char *path);
uint64_t get_file_size(const char *path);
uint64_t get_dir_size(const char *path);

// Copies a file safely; automatically splits into .part000, .part001 if > 3.95 GiB
int copy_file_split_aware(const char *src, const char *dst, bool backup_existing,
                          uint64_t *global_done, uint64_t global_total);

// Restores a single file or reassembles .part000..partNNN into dst
int restore_file_split_aware(const char *src_base, const char *dst, bool backup_existing,
                             uint64_t *global_done, uint64_t global_total);

// Recursively merges src_dir into dst_dir without deleting existing files in dst_dir
int copy_dir_merge(const char *src_dir, const char *dst_dir, bool backup_existing,
                   bool restore_mode, uint64_t *global_done, uint64_t global_total);

#endif // FS_UTILS_H
