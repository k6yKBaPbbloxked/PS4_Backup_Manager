#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>

#include "../ps4-libjbc/jailbreak.h"
#include "logger.h"
#include "fs_utils.h"
#include "backup_engine.h"
#include "ui_fb.h"

typedef struct {
    uint32_t buttons;
    uint8_t leftStickX;
    uint8_t leftStickY;
    uint8_t rightStickX;
    uint8_t rightStickY;
    uint8_t l2;
    uint8_t r2;
    uint8_t padding[2];
} ScePadData;

#define SCE_PAD_BUTTON_UP       0x00000010
#define SCE_PAD_BUTTON_RIGHT    0x00000020
#define SCE_PAD_BUTTON_DOWN     0x00000040
#define SCE_PAD_BUTTON_LEFT     0x00000080
#define SCE_PAD_BUTTON_TRIANGLE 0x00001000
#define SCE_PAD_BUTTON_CIRCLE   0x00002000
#define SCE_PAD_BUTTON_CROSS    0x00004000
#define SCE_PAD_BUTTON_SQUARE   0x00008000

extern int sceUserServiceInitialize(void *params);
extern int sceUserServiceGetInitialUser(int *userId);
extern int scePadInit(void);
extern int scePadOpen(int userId, int type, int index, void *param);
extern int scePadReadState(int handle, ScePadData *data);
extern int sceSystemServiceLoadExec(const char *path, const char *argv[]);

static void refresh_environment(UiState *st) {
    if (find_usb_mount(st->usb_path, sizeof(st->usb_path))) {
        st->usb_free_bytes = get_free_space(st->usb_path);
        st->backup_slot_count = scan_usb_backups(st->usb_path, st->backup_slots, MAX_BACKUP_SLOTS);
        if (st->selected_slot >= st->backup_slot_count) {
            st->selected_slot = (st->backup_slot_count > 0) ? (st->backup_slot_count - 1) : 0;
        }
    } else {
        st->usb_path[0] = '\0';
        st->usb_free_bytes = 0;
        st->backup_slot_count = 0;
    }

    st->hdd_free_bytes = get_free_space("/user");
    if (!detect_active_ps4_user(st->active_user_id, sizeof(st->active_user_id),
                                st->active_user_name, sizeof(st->active_user_name))) {
        snprintf(st->active_user_id, sizeof(st->active_user_id), "10000000");
        snprintf(st->active_user_name, sizeof(st->active_user_name), "User1");
    }
}

int main(void) {
    struct jbc_cred orig_cred, root_cred;

    // 1. Elevate privileges & escape sandbox via ps4-libjbc
    if (jbc_get_cred(&orig_cred) != 0) {
        return -1;
    }
    root_cred = orig_cred;
    jbc_jailbreak_cred(&root_cred);
    if (jbc_set_cred(&root_cred) != 0) {
        return -1;
    }

    // 2. Initialize VideoOut Framebuffer UI
    ui_init();
    UiState *st = ui_get_state();
    refresh_environment(st);

    if (st->usb_path[0] == '\0') {
        notify_ps4("PKG_BACKUP: Please insert a FAT32/exFAT USB drive!");
        log_msg("ERROR: No writable USB drive detected (/mnt/usb0..7).");
        ui_render();
        sleep(5);
        ui_shutdown();
        jbc_set_cred(&orig_cred);
        sceSystemServiceLoadExec("exit", NULL);
        return -1;
    }

    char backup_base[256];
    snprintf(backup_base, sizeof(backup_base), "%s/PS4/EXPORT/BACKUP", st->usb_path);
    mkdir_p(backup_base, 0777);
    log_init(st->usb_path);
    log_msg("Ready. USB: %s | Active profile: %s (%s)",
            st->usb_path, st->active_user_name, st->active_user_id);

    // 3. Initialize DualShock 4 input
    int user_id = 0;
    sceUserServiceInitialize(NULL);
    sceUserServiceGetInitialUser(&user_id);
    scePadInit();
    int pad = scePadOpen(user_id, 0, 0, NULL);

    ui_render();

    ScePadData pad_data;
    uint32_t prev_buttons = 0;
    bool running = true;

    while (running) {
        if (pad >= 0 && scePadReadState(pad, &pad_data) == 0) {
            uint32_t pressed = pad_data.buttons & ~prev_buttons;
            prev_buttons = pad_data.buttons;

            if (pressed & SCE_PAD_BUTTON_UP) {
                st->menu_index = (st->menu_index - 1 + MAX_MENU_ITEMS) % MAX_MENU_ITEMS;
                ui_render();
            } else if (pressed & SCE_PAD_BUTTON_DOWN) {
                st->menu_index = (st->menu_index + 1) % MAX_MENU_ITEMS;
                ui_render();
            } else if (pressed & SCE_PAD_BUTTON_LEFT) {
                if (st->backup_slot_count > 0) {
                    st->selected_slot = (st->selected_slot - 1 + st->backup_slot_count) % st->backup_slot_count;
                    ui_render();
                }
            } else if (pressed & SCE_PAD_BUTTON_RIGHT) {
                if (st->backup_slot_count > 0) {
                    st->selected_slot = (st->selected_slot + 1) % st->backup_slot_count;
                    ui_render();
                }
            } else if (pressed & SCE_PAD_BUTTON_TRIANGLE) {
                refresh_environment(st);
                log_msg("Refreshed USB & HDD status.");
                ui_render();
            } else if (pressed & SCE_PAD_BUTTON_CIRCLE) {
                running = false;
            } else if (pressed & SCE_PAD_BUTTON_CROSS) {
                st->busy = true;
                ui_render();

                if (st->menu_index == 0) {
                    // Full Backup
                    BackupOptions opts = { true, true, true, true, true };
                    backup_create(st->usb_path, &opts);
                    refresh_environment(st);
                } else if (st->menu_index == 1) {
                    // Quick Backup (Saves + Trophies + Licenses)
                    BackupOptions opts = { false, false, true, false, true };
                    backup_create(st->usb_path, &opts);
                    refresh_environment(st);
                } else if (st->menu_index == 2) {
                    // Non-Destructive Restore (All)
                    if (st->backup_slot_count > 0) {
                        BackupOptions opts = { true, true, true, true, false };
                        backup_restore_non_destructive(st->usb_path,
                                                       st->backup_slots[st->selected_slot],
                                                       st->active_user_id, &opts);
                        refresh_environment(st);
                    } else {
                        log_msg("WARN: No backup slot available to restore.");
                    }
                } else if (st->menu_index == 3) {
                    // Non-Destructive Restore (Saves & Trophies Only)
                    if (st->backup_slot_count > 0) {
                        BackupOptions opts = { false, false, true, false, false };
                        backup_restore_non_destructive(st->usb_path,
                                                       st->backup_slots[st->selected_slot],
                                                       st->active_user_id, &opts);
                        refresh_environment(st);
                    } else {
                        log_msg("WARN: No backup slot available to restore.");
                    }
                } else if (st->menu_index == 4) {
                    if (st->backup_slot_count > 0) {
                        st->selected_slot = (st->selected_slot + 1) % st->backup_slot_count;
                    }
                } else if (st->menu_index == 5) {
                    running = false;
                }

                st->busy = false;
                ui_render();
            }
        }
        usleep(16000);
    }

    log_close();
    ui_shutdown();

    // 4. Restore original process credentials before exit
    jbc_set_cred(&orig_cred);
    sceSystemServiceLoadExec("exit", NULL);
    return 0;
}
