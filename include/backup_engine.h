#ifndef BACKUP_ENGINE_H
#define BACKUP_ENGINE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
    bool include_apps;      // /user/app + /user/patch + /user/appmeta
    bool include_dlc;       // /user/addcont + /user/addcont_meta + /user/license
    bool include_savedata;  // /user/home/<uid>/savedata + savedata_meta + trophy + db
    bool include_media;     // /user/av_contents (screenshots & video clips)
    bool include_sys_dbs;   // Reference copy of /system_data/priv/mms
} BackupOptions;

// Detects active local user directory in /user/home/<hex_uid> and reads username.dat
bool detect_active_ps4_user(char *out_uid, size_t uid_len, char *out_name, size_t name_len);

// Scans <usb_root>/PS4/EXPORT/BACKUP/ for available backup slots
int scan_usb_backups(const char *usb_root, char slots[][64], int max_slots);

// Creates a timestamped PS4 backup on USB without altering any console data
int backup_create(const char *usb_root, const BackupOptions *opts);

// Non-destructive restore (Merge) from <usb_root>/PS4/EXPORT/BACKUP/<backup_name>
int backup_restore_non_destructive(const char *usb_root, const char *backup_name,
                                   const char *target_uid, const BackupOptions *opts);

#endif // BACKUP_ENGINE_H
