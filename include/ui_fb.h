#ifndef UI_FB_H
#define UI_FB_H

#include <stdint.h>
#include <stdbool.h>

#define MAX_BACKUP_SLOTS 32
#define MAX_MENU_ITEMS   6

typedef struct {
    char usb_path[64];
    uint64_t usb_free_bytes;
    uint64_t hdd_free_bytes;
    char active_user_id[32];
    char active_user_name[64];

    int menu_index;
    bool busy;
    char task_title[128];
    char current_item[256];
    uint64_t bytes_done;
    uint64_t bytes_total;

    char backup_slots[MAX_BACKUP_SLOTS][64];
    int backup_slot_count;
    int selected_slot;
} UiState;

bool ui_init(void);
void ui_shutdown(void);
UiState *ui_get_state(void);
void ui_add_log(const char *line);
void ui_set_progress(const char *task, const char *item, uint64_t done, uint64_t total);
void ui_render(void);

#endif // UI_FB_H
