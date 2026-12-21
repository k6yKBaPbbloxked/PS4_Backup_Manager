#ifndef UI_FB_H
#define UI_FB_H
#include <stdint.h>
#include "backup_engine.h"
#include <stdbool.h>

#define MAX_BACKUP_SLOTS 128
enum MenuItem { CREATE, FILES, PHONE, ARCHIVE, IMPORT_USB, TOOLSET, JOURNAL, UPDATE, MAX_MENU_ITEMS };
enum CopyMode { SELECTED, FULL, QUICK, MODE_COUNT };
typedef struct {
    bool choosing, result_open, partial, keyboard;
    int mode, backup_result;
    bool reviewing, calculating;
    int category;
    int row, item_rows;
    bool picking;
    bool source_picker, import_picker, stock_browse, stock_preview;
    StockSummary stock;
    int import_row,ftp_row;
    bool ftp_view;
    bool preview, archived, preview_ok, secondary_archive, transfer_confirm;
    char reviewed_store[128];
    int cursor;
    char preview_usb[64];
    unsigned mask, unavailable, partial_mask;
    bool review_space_unknown;
    uint64_t sizes[CATEGORY_COUNT], sum;
    unsigned files[CATEGORY_COUNT];
    bool writable, db_readable, system_readable;
    char usb_path[64];
    char usb_mounts[8][64];
    int usb_count, selected_usb;
    char backup_store[128];
    bool usb_backup;
    char update_path[128];
    bool update_confirm;
    bool update_downloading;
    uint64_t disk_free_bytes;
    char active_user_name[64];
    int menu_index;
    bool busy;
    bool pad_missing;
    bool failed;
    char status[160];
    char current_item[256];
    uint64_t bytes_done, bytes_total;
    char backup_slots[MAX_BACKUP_SLOTS][64];
    int backup_slot_count, selected_slot, slot_error;
    int stock_backup_count;
} UiState;

bool ui_init(void);
void ui_shutdown(void);
UiState *ui_get_state(void);
void ui_add_log(const char *line);
void ui_set_progress(const char *task, const char *item, uint64_t done, uint64_t total);
void ui_render(void);
#endif
