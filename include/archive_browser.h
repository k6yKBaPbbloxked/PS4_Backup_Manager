#pragma once
#include "backup_engine.h"

// Indices into the verified preview. No device paths or write operations.
typedef struct {
    int first, files;
    size_t length;
    uint64_t bytes;
    bool folder;
} ArchiveEntry;
typedef struct {
    char prefix[1024];
    ArchiveEntry entries[VIEW_LIMIT];
    int count, cursor;
    bool detail;
} ArchiveBrowser;
extern ArchiveBrowser archive_browser;
bool archive_index(const char *usb,const char *slot,bool secondary,StockProgress progress);
bool archive_browser_open(StockProgress progress);
void archive_browser_key(uint32_t key);
