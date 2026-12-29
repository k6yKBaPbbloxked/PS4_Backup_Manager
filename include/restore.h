#pragma once
#include "backup_engine.h"

enum RestorePage { R_CLOSED, R_SLOTS, R_BROWSE, R_CHECK, R_FILES, R_CONFIRM, R_WRITE, R_RESULT };
enum RestoreStatus { R_NEW, R_DUP, R_CONFLICT, R_LOCKED, R_UNREADABLE };
enum RestoreTarget { R_DATA, R_USER, R_ORIGINAL, R_TARGETS };
typedef struct {
    int first, parts;
    uint64_t bytes;
    enum RestoreStatus status;
    bool pick;
    char target[1100];
} RestoreFile;
typedef struct {
    enum RestorePage page;
    enum RestoreTarget target;
    int source, slot, slots, count, cursor, chosen, duplicates, conflicts, blocked, written;
    char names[128][64], usb[64], base[128], message[256];
    uint64_t bytes;
    bool unknown, failed;
    RestoreFile files[VIEW_LIMIT];
} Restore;
extern Restore restore;
bool restore_view(const char *usb,const char *name,bool secondary,StockProgress progress);
bool restore_recheck(StockProgress progress);
void restore_list(int source,const char *usb);
bool restore_plan(StockProgress progress);
void restore_select(int row);
bool restore_review(void);
bool restore_apply(StockProgress progress);
