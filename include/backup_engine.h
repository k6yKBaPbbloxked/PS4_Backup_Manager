#ifndef BACKUP_ENGINE_H
#define BACKUP_ENGINE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum { BACKUP_NO_INPUT=-2, BACKUP_CONFIRM_SPACE=-3, BACKUP_SELECT_SMALL=-4 };
#define SMALL_BACKUP_LIMIT (32ULL*1024*1024)
typedef struct {
    bool include_apps;      // /user/app + /user/patch + /user/appmeta
    bool include_dlc;       // /user/addcont + /user/addcont_meta
    bool include_savedata;  // /user/home/<uid>/savedata + savedata_meta + db
    bool include_media;     // /user/av_contents (screenshots & video clips)
    bool include_sys_dbs;   // Reference copy of /system_data/priv/mms
    bool confirm_small;  // Explicit confirmation for a small export.
    bool trophies, preferences, themes, omit_custom;
} BackupOptions;
enum Category { GAMES, SAVES, CAPTURES, PREFERENCES, DLC, TROPHIES, DATABASES, THEMES, EXTRA, CATEGORY_COUNT };
#define CATEGORY(n) (1u << (n))
#define ALL_CATEGORIES ((1u << CATEGORY_COUNT)-1)
#define QUICK_SET (CATEGORY(SAVES)|CATEGORY(TROPHIES)|CATEGORY(DATABASES))
BackupOptions backup_options(unsigned mask);
#define THEME_MOUNT_ROOT "/mnt/sandbox/pfsmnt"
#define IMPORT_ROOT "/data/PS4IMPORT"
#ifndef IMPORT_USB_PREFIX
#define IMPORT_USB_PREFIX "/mnt/usb"
#endif
#define IMPORT_LIMIT 32
typedef struct { char paths[IMPORT_LIMIT][256]; int count,error; bool partial; } ImportList;
extern ImportList imports;
void discover_imports(void);
bool use_import(int row);
const char *user_source(void);
bool choose_source(const char *path);
bool source_missing(void);
const char *source_report(void);
void set_profile_id(unsigned id);
const char *scan_message(int i);
bool item_info_only(int i);
#define VIEW_LIMIT 4096
typedef struct { char path[1024]; uint64_t bytes; unsigned char hash[32]; } ViewFile;
enum TransferOffer { OFFER_NONE, OFFER_FOLDER, OFFER_SEPARATE };
typedef struct { enum TransferOffer offer; ViewFile rows[VIEW_LIMIT]; char root[256]; int count; unsigned total; uint64_t bytes; bool active,legacy; unsigned duplicate,conflict,missing,unknown; } Preview;
extern Preview view;
void view_begin(void);
void view_add(const char *prefix,const char *suffix,uint64_t size);
#define SECONDARY_ARCHIVE "/user/PS4BACKUP"
const char *local_archive(bool secondary);
bool view_archive(const char *usb,const char *name,bool importing,bool secondary);
int list_items(int cat);
int filter_count(int cat);
void clear_filters(void);
bool item_partial(void);
const char *item_key(int i);
const char *item_title(int i);
bool item_marked(int i);
int item_total(void);
void mark_item(int i);
int apply_items(void);
int category_size(int category, uint64_t *size, unsigned *files);

// Detects active local user directory in /user/home/<hex_uid> and reads username.dat
bool detect_active_ps4_user(char *out_uid, size_t uid_len, char *out_name, size_t name_len);

// Scans <store>/ for available backup slots
int scan_backups(const char *store, char slots[][64], int max_slots);

// Creates a timestamped PS4 backup in the selected local directory
// 0 = success, 1 = partial (unavailable preset roots), negative = failed.
int backup_create(const char *store, const BackupOptions *opts);

int usb_slots(const char *usb, char slots[][64], int limit);
int stock_backup_count(const char *usb);
enum StockHeader { STOCK_NO_START, STOCK_SHORT, STOCK_UNKNOWN, STOCK_INVALID, STOCK_CAF };
typedef struct {
    char folder[896];
    unsigned parts, missing, unreadable, first_missing, selected;
    uint64_t bytes, declared, segments;
    bool has_start;
    enum StockHeader header;
    char issue[32], digest[65];
} StockSummary;
bool stock_inspect(const char *path,StockSummary *summary);
typedef bool (*StockProgress)(const char *name,uint64_t done,uint64_t total);
// row=-1 streams the entire ordered set, otherwise a visible part. Read only.
bool stock_read(StockSummary *summary,int row,StockProgress progress);
bool usb_backup_base(const char *usb, char *out, size_t cap);
enum TransferResult { TRANSFER_ERROR=-1, TRANSFER_DONE, TRANSFER_DUPLICATE, TRANSFER_CONFIRM };
// Only OPTIONS / F9 accepts an offer. This never confirms unknown disk space.
bool accept_transfer_offer(bool *secondary);
enum TransferResult transfer_slot(const char *usb, const char *name, bool importing,
                                  bool secondary, bool confirmed, char message[160]);
#endif
