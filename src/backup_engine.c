#include "backup_engine.h"
#include "fs_utils.h"
#include "sfo_parser.h"
#include "logger.h"
#include "ui_fb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>

extern int sceKernelLoadStartModule(const char *name, size_t argc, const void *argv, unsigned int flags, void *opt, int *res);
extern int sceKernelDlsym(int handle, const char *symbol, void **addrp);

typedef int (*pfn_sceAppInstUtilInitialize)(void);
typedef int (*pfn_sceAppInstUtilAppInstallPkg)(const char *file_path, void *reserved);

static pfn_sceAppInstUtilInitialize fn_AppInstInit = NULL;
static pfn_sceAppInstUtilAppInstallPkg fn_AppInstallPkg = NULL;

static bool init_app_inst_util(void) {
    if (fn_AppInstallPkg) return true;

    int mod = sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, NULL);
    if (mod < 0) {
        log_msg("WARN: Failed to load libSceAppInstUtil.sprx (0x%08X)", mod);
        return false;
    }

    sceKernelDlsym(mod, "sceAppInstUtilInitialize", (void **)&fn_AppInstInit);
    sceKernelDlsym(mod, "sceAppInstUtilAppInstallPkg", (void **)&fn_AppInstallPkg);

    if (fn_AppInstInit) {
        fn_AppInstInit();
    }
    return (fn_AppInstallPkg != NULL);
}

bool detect_active_ps4_user(char *out_uid, size_t uid_len, char *out_name, size_t name_len) {
    DIR *dir = opendir("/user/home");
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

int scan_usb_backups(const char *usb_root, char slots[][64], int max_slots) {
    char base[512];
    snprintf(base, sizeof(base), "%s/PS4/EXPORT/BACKUP", usb_root);

    DIR *dir = opendir(base);
    if (!dir) return 0;

    int count = 0;
    struct dirent *entry;
    char check_path[768];
    struct stat st;

    while ((entry = readdir(dir)) != NULL && count < max_slots) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        snprintf(check_path, sizeof(check_path), "%s/%s", base, entry->d_name);
        if (stat(check_path, &st) == 0 && S_ISDIR(st.st_mode)) {
            snprintf(slots[count++], 64, "%s", entry->d_name);
        }
    }

    closedir(dir);
    return count;
}

static void write_detailed_manifest(const char *backup_root, const char *slot_name, const BackupOptions *opts) {
    char manifest_path[1024];
    snprintf(manifest_path, sizeof(manifest_path), "%s/manifest.json", backup_root);

    FILE *f = fopen(manifest_path, "w");
    if (!f) return;

    fprintf(f, "{\n");
    fprintf(f, "  \"format\": \"PS4_NON_DESTRUCTIVE_BACKUP_V2\",\n");
    fprintf(f, "  \"slot\": \"%s\",\n", slot_name);
    fprintf(f, "  \"options\": {\n");
    fprintf(f, "    \"apps\": %s,\n", opts->include_apps ? "true" : "false");
    fprintf(f, "    \"dlc\": %s,\n", opts->include_dlc ? "true" : "false");
    fprintf(f, "    \"savedata\": %s,\n", opts->include_savedata ? "true" : "false");
    fprintf(f, "    \"media\": %s\n", opts->include_media ? "true" : "false");
    fprintf(f, "  },\n");
    fprintf(f, "  \"titles\": [\n");

    DIR *dir = opendir("/user/appmeta");
    bool first = true;
    if (dir) {
        struct dirent *entry;
        char sfo_path[1024], title[256];
        while ((entry = readdir(dir)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                continue;
            snprintf(sfo_path, sizeof(sfo_path), "/user/appmeta/%s/param.sfo", entry->d_name);
            if (sfo_read_string(sfo_path, "TITLE", title, sizeof(title))) {
                for (char *p = title; *p; p++) {
                    if (*p == '"' || *p == '\n' || *p == '\r') *p = ' ';
                }
                fprintf(f, "%s    { \"title_id\": \"%s\", \"title\": \"%s\" }",
                        first ? "" : ",\n", entry->d_name, title);
                first = false;
            }
        }
        closedir(dir);
    }

    fprintf(f, "\n  ]\n");
    fprintf(f, "}\n");
    fclose(f);
}

static uint64_t calculate_backup_total_bytes(const BackupOptions *opts) {
    uint64_t total = 0;
    if (opts->include_apps) {
        total += get_dir_size("/user/app");
        total += get_dir_size("/user/patch");
        total += get_dir_size("/user/appmeta");
    }
    if (opts->include_dlc) {
        total += get_dir_size("/user/addcont");
        total += get_dir_size("/user/license");
    }
    if (opts->include_savedata) {
        total += get_dir_size("/user/home");
    }
    if (opts->include_media) {
        total += get_dir_size("/user/av_contents");
    }
    return total;
}

int backup_create(const char *usb_root, const BackupOptions *opts) {
    time_t now = time(NULL);
    struct tm tm_now;
    char slot_name[64] = {0};
    char backup_root[1024] = {0};

    if (now == (time_t)-1 || localtime_r(&now, &tm_now) == NULL) {
        log_msg("ERR: Cannot read system time; backup slot cannot be named safely.");
        return -1;
    }

    /* Include seconds and probe for an unused suffix. Never merge a new backup
       into an existing slot: doing so could overwrite files from an older backup. */
    for (unsigned int suffix = 0; suffix < 1000; ++suffix) {
        snprintf(slot_name, sizeof(slot_name), "%04d%02d%02d_%02d%02d%02d_%03u",
                 tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
                 tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, suffix);
        snprintf(backup_root, sizeof(backup_root), "%s/PS4/EXPORT/BACKUP/%s",
                 usb_root, slot_name);
        if (!path_exists(backup_root)) break;
        backup_root[0] = '\0';
    }
    if (backup_root[0] == '\0') {
        log_msg("ERR: Cannot allocate a unique backup slot.");
        return -1;
    }

    uint64_t total_bytes = calculate_backup_total_bytes(opts);
    uint64_t usb_free = get_free_space(usb_root);

    log_msg("Preparing backup slot: %s (Size: %.2f GB)",
            slot_name,
            (double)total_bytes / (1024.0 * 1024.0 * 1024.0));
    if (usb_free == 0) {
        log_msg("WARN: USB free space cannot be queried from an OpenOrbis title; "
                "the backup may stop if the drive fills up.");
    }

    if (usb_free > 0 && total_bytes > usb_free) {
        log_msg("ERR: Not enough free space on USB drive!");
        notify_ps4("PKG_BACKUP: Not enough USB space!");
        return -1;
    }

    if (mkdir_p(backup_root, 0777) != 0) {
        log_msg("ERR: Cannot create directory %s", backup_root);
        return -1;
    }

    notify_ps4("PKG_BACKUP: Backup started (%s)", slot_name);
    uint64_t done_bytes = 0;
    ui_set_progress("BACKUP IN PROGRESS (READ-ONLY ON PS4)", "Starting...", 0, total_bytes);

    char dst[1024];

    if (opts->include_apps) {
        log_msg("[1/4] Exporting installed games (/user/app)...");
        snprintf(dst, sizeof(dst), "%s/user/app", backup_root);
        if (copy_dir_merge("/user/app", dst, false, false, &done_bytes, total_bytes) != 0) return -1;

        log_msg("[1/4] Exporting game updates (/user/patch)...");
        snprintf(dst, sizeof(dst), "%s/user/patch", backup_root);
        if (copy_dir_merge("/user/patch", dst, false, false, &done_bytes, total_bytes) != 0) return -1;

        log_msg("[1/4] Exporting app metadata (/user/appmeta)...");
        snprintf(dst, sizeof(dst), "%s/user/appmeta", backup_root);
        if (copy_dir_merge("/user/appmeta", dst, false, false, &done_bytes, total_bytes) != 0) return -1;
    }

    if (opts->include_dlc) {
        log_msg("[2/4] Exporting DLCs & licenses (/user/addcont, /user/license)...");
        snprintf(dst, sizeof(dst), "%s/user/addcont", backup_root);
        if (copy_dir_merge("/user/addcont", dst, false, false, &done_bytes, total_bytes) != 0) return -1;

        snprintf(dst, sizeof(dst), "%s/user/addcont_meta", backup_root);
        copy_dir_merge("/user/addcont_meta", dst, false, false, &done_bytes, total_bytes);

        snprintf(dst, sizeof(dst), "%s/user/license", backup_root);
        copy_dir_merge("/user/license", dst, false, false, &done_bytes, total_bytes);
    }

    if (opts->include_savedata) {
        log_msg("[3/4] Exporting user profiles, savedata & trophies...");
        DIR *dir = opendir("/user/home");
        if (dir) {
            struct dirent *entry;
            char src[1024];
            while ((entry = readdir(dir)) != NULL) {
                if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                    continue;

                snprintf(src, sizeof(src), "/user/home/%s/savedata", entry->d_name);
                if (path_exists(src)) {
                    snprintf(dst, sizeof(dst), "%s/user/home/%s/savedata", backup_root, entry->d_name);
                    if (copy_dir_merge(src, dst, false, false, &done_bytes, total_bytes) != 0) {
                        closedir(dir);
                        return -1;
                    }
                }

                snprintf(src, sizeof(src), "/user/home/%s/savedata_meta", entry->d_name);
                if (path_exists(src)) {
                    snprintf(dst, sizeof(dst), "%s/user/home/%s/savedata_meta", backup_root, entry->d_name);
                    copy_dir_merge(src, dst, false, false, &done_bytes, total_bytes);
                }

                snprintf(src, sizeof(src), "/user/home/%s/trophy", entry->d_name);
                if (path_exists(src)) {
                    snprintf(dst, sizeof(dst), "%s/user/home/%s/trophy", backup_root, entry->d_name);
                    copy_dir_merge(src, dst, false, false, &done_bytes, total_bytes);
                }

                snprintf(src, sizeof(src), "/system_data/savedata/%s/db/user", entry->d_name);
                if (path_exists(src)) {
                    snprintf(dst, sizeof(dst), "%s/system_data_ref/savedata/%s/db/user", backup_root, entry->d_name);
                    copy_dir_merge(src, dst, false, false, &done_bytes, total_bytes);
                }
            }
            closedir(dir);
        }
    }

    if (opts->include_media) {
        log_msg("[4/4] Exporting screenshots & captures (/user/av_contents)...");
        snprintf(dst, sizeof(dst), "%s/user/av_contents", backup_root);
        copy_dir_merge("/user/av_contents", dst, false, false, &done_bytes, total_bytes);
    }

    if (opts->include_sys_dbs) {
        log_msg("Saving reference copy of system databases (/system_data/priv/mms)...");
        snprintf(dst, sizeof(dst), "%s/system_data_ref/mms", backup_root);
        copy_dir_merge("/system_data/priv/mms", dst, false, false, &done_bytes, total_bytes);
    }

    write_detailed_manifest(backup_root, slot_name, opts);
    ui_set_progress("BACKUP COMPLETED SUCCESSFULLY", slot_name, total_bytes, total_bytes);
    log_msg("Backup %s finished! Console data remained 100%% untouched.", slot_name);
    notify_ps4("PKG_BACKUP: Backup completed (%s)", slot_name);
    return 0;
}

static void register_packages_in_dir(const char *dir_path, const char *pkg_filename) {
    DIR *dir = opendir(dir_path);
    if (!dir) return;

    struct dirent *entry;
    char pkg_path[1024];

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        snprintf(pkg_path, sizeof(pkg_path), "%s/%s/%s", dir_path, entry->d_name, pkg_filename);
        if (path_exists(pkg_path)) {
            log_msg("Registering %s/%s in PS4 database...", entry->d_name, pkg_filename);
            int ret = fn_AppInstallPkg(pkg_path, NULL);
            if (ret != 0) {
                log_msg("WARN: sceAppInstUtilAppInstallPkg returned 0x%08X for %s", ret, pkg_path);
            }
        }
    }
    closedir(dir);
}

int backup_restore_non_destructive(const char *usb_root, const char *backup_name,
                                   const char *target_uid, const BackupOptions *opts) {
    char backup_root[1024];
    snprintf(backup_root, sizeof(backup_root), "%s/PS4/EXPORT/BACKUP/%s", usb_root, backup_name);

    if (!path_exists(backup_root)) {
        log_msg("ERR: Backup slot not found: %s", backup_root);
        return -1;
    }

    uint64_t total_bytes = get_dir_size(backup_root);
    uint64_t hdd_free = get_free_space("/user");
    if (hdd_free == 0) {
        log_msg("WARN: PS4 free space cannot be queried from an OpenOrbis title; "
                "restore may stop if internal storage fills up.");
    }

    if (hdd_free > 0 && total_bytes > hdd_free) {
        log_msg("ERR: Not enough free space on PS4 HDD (/user)!");
        notify_ps4("PKG_BACKUP: Not enough PS4 HDD space!");
        return -1;
    }

    notify_ps4("PKG_BACKUP: Non-destructive restore started...");
    log_msg("Starting NON-DESTRUCTIVE MERGE from %s", backup_name);
    log_msg("Existing games, profiles, and saves will NOT be deleted.");

    uint64_t done_bytes = 0;
    ui_set_progress("NON-DESTRUCTIVE RESTORE (MERGE MODE)", "Initializing...", 0, total_bytes);

    char src[1024];

    // 1. Restore applications, patches, and metadata without wiping existing games
    if (opts->include_apps) {
        log_msg("[1/4] Restoring games & patches (handling split chunks if any)...");

        snprintf(src, sizeof(src), "%s/user/app", backup_root);
        if (copy_dir_merge(src, "/user/app", false, true, &done_bytes, total_bytes) != 0) return -1;

        snprintf(src, sizeof(src), "%s/user/patch", backup_root);
        if (copy_dir_merge(src, "/user/patch", false, true, &done_bytes, total_bytes) != 0) return -1;

        snprintf(src, sizeof(src), "%s/user/appmeta", backup_root);
        copy_dir_merge(src, "/user/appmeta", false, true, &done_bytes, total_bytes);

        if (init_app_inst_util()) {
            register_packages_in_dir("/user/app", "app.pkg");
            register_packages_in_dir("/user/patch", "patch.pkg");
        } else {
            log_msg("WARN: AppInstUtil unavailable; rebuild DB in Safe Mode to show restored icons.");
        }
    }

    // 2. Merge DLCs and RIF licenses without deleting existing ones
    if (opts->include_dlc) {
        log_msg("[2/4] Merging DLCs & licenses (/user/addcont, /user/license)...");
        snprintf(src, sizeof(src), "%s/user/addcont", backup_root);
        copy_dir_merge(src, "/user/addcont", false, true, &done_bytes, total_bytes);

        snprintf(src, sizeof(src), "%s/user/addcont_meta", backup_root);
        copy_dir_merge(src, "/user/addcont_meta", false, true, &done_bytes, total_bytes);

        snprintf(src, sizeof(src), "%s/user/license", backup_root);
        copy_dir_merge(src, "/user/license", false, true, &done_bytes, total_bytes);
    }

    // 3. Merge savedata & trophies into matching user OR active user profile (with .bak protection)
    if (opts->include_savedata) {
        log_msg("[3/4] Merging savedata & trophies (existing files preserved as .bak)...");
        char users_dir[1024];
        snprintf(users_dir, sizeof(users_dir), "%s/user/home", backup_root);
        DIR *dir = opendir(users_dir);
        if (dir) {
            struct dirent *entry;
            char dst[1024];
            while ((entry = readdir(dir)) != NULL) {
                if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                    continue;

                // Use same User ID if it exists locally; otherwise remap to current active User ID
                char local_user_check[512];
                snprintf(local_user_check, sizeof(local_user_check), "/user/home/%s", entry->d_name);
                const char *dest_uid = path_exists(local_user_check) ? entry->d_name : target_uid;

                log_msg("Merging backup user %s -> local user %s...", entry->d_name, dest_uid);

                snprintf(src, sizeof(src), "%s/%s/savedata", users_dir, entry->d_name);
                snprintf(dst, sizeof(dst), "/user/home/%s/savedata", dest_uid);
                if (copy_dir_merge(src, dst, true, true, &done_bytes, total_bytes) != 0) {
                    closedir(dir);
                    return -1;
                }

                snprintf(src, sizeof(src), "%s/%s/savedata_meta", users_dir, entry->d_name);
                snprintf(dst, sizeof(dst), "/user/home/%s/savedata_meta", dest_uid);
                copy_dir_merge(src, dst, true, true, &done_bytes, total_bytes);

                snprintf(src, sizeof(src), "%s/%s/trophy", users_dir, entry->d_name);
                snprintf(dst, sizeof(dst), "/user/home/%s/trophy", dest_uid);
                copy_dir_merge(src, dst, false, true, &done_bytes, total_bytes);
            }
            closedir(dir);
        }
    }

    // 4. Merge media captures
    if (opts->include_media) {
        log_msg("[4/4] Merging screenshots & captures (/user/av_contents)...");
        snprintf(src, sizeof(src), "%s/user/av_contents", backup_root);
        copy_dir_merge(src, "/user/av_contents", false, true, &done_bytes, total_bytes);
    }

    ui_set_progress("NON-DESTRUCTIVE RESTORE COMPLETED", backup_name, total_bytes, total_bytes);
    log_msg("Restore finished! All prior games and saves remain intact.");
    notify_ps4("PKG_BACKUP: Non-destructive restore finished!");
    return 0;
}
