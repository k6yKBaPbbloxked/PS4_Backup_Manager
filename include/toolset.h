#pragma once
#include <stdint.h>
#include <stdbool.h>

#define TOOLSET_ROOT "/system_data/priv/mms/SAandT_Bkps"
#define TS_DATES 256
#define TS_ROWS 2048
enum TsPage { TS_CLOSED, TS_LIST, TS_LOADING, TS_SUMMARY, TS_CONTENT };
enum TsKind { TS_APPS, TS_ADDONS, TS_MEDIA, TS_FILES };
typedef struct {
    char title[160], id[48], content[96], detail[192];
} TsRow;
typedef struct {
    uint64_t bytes;
    char error[128], digest[65];
    int count;
    bool limited;
    TsRow rows[TS_ROWS];
} TsFile;
typedef struct {
    enum TsPage page;
    char root[192], dates[TS_DATES][9];
    int count, selected, kind, row, error;
    bool limited;
    TsFile db[TS_FILES];
} TsState;

extern TsState ts;
extern const char *const ts_names[TS_FILES];
void ts_scan(const char *root);
void ts_preview(void);
void ts_key(uint32_t key);
