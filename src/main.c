#include "archive_browser.h"
#include "restore.h"
#include "system_access.h"
#include "update_pkg.h"
#include "ftp_import.h"
#include "phone.h"
#include "explorer.h"
#include "logger.h"
#include "fs_utils.h"
#include "backup_engine.h"
#include "ui_fb.h"
#include <stdio.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <string.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <sched.h>
#include <orbis/libkernel.h>

#include <orbis/Keyboard.h>
#include <orbis/Sysmodule.h>

static int keyboard=-1;
static bool keyboard_ready;
static OrbisKeyboardData last_keys;
static int keyboard_error;

static void keyboard_connect(void) {
    int user;
    if (keyboard_ready && keyboard<0 && !sceUserServiceGetInitialUser(&user)) {
        keyboard=sceKeyboardOpen(user,0,0,NULL);
        if(keyboard<0 && keyboard_error!=keyboard){
            keyboard_error=keyboard;
            log_msg("KeyboardOpen user=%d: 0x%08X",user,(unsigned)keyboard);
        }
        if(keyboard>=0){keyboard_error=0;log_msg("Keyboard: подключена (handle %d)",keyboard);}
    }
}

static void keyboard_init(void) {
    int code=sceSysmoduleIsLoaded(ORBIS_SYSMODULE_KEYBOARD);
    if(code!=0) code=sceSysmoduleLoadModule(ORBIS_SYSMODULE_KEYBOARD);
    if(!code) code=sceKeyboardInit();
    if(code){
        if(keyboard_error!=code){keyboard_error=code;log_msg("KeyboardInit: 0x%08X",(unsigned)code);}
        return;
    }
    keyboard_ready=true;
    keyboard_connect();
}

static bool down(const OrbisKeyboardData *keys,uint16_t key) {
    for(int i=0;i<keys->nkeys && i<32;i++)
        if(keys->keycodes[i]==key) return true;
    return false;
}

// Use USB HID usages. Only process new presses, including after a long copy.
static uint32_t key_action(const OrbisKeyboardData *keys) {
    uint32_t action=0;
    for(int i=0;i<keys->nkeys && i<32 && !action;i++){
        uint16_t key=keys->keycodes[i];
        if(!key || down(&last_keys,key)) continue;
        switch(key){
        case 82: action=ORBIS_PAD_BUTTON_UP; break;
        case 81: action=ORBIS_PAD_BUTTON_DOWN; break;
        case 80: action=ORBIS_PAD_BUTTON_LEFT; break;
        case 79: action=ORBIS_PAD_BUTTON_RIGHT; break;
        case ORBIS_KEYBOARD_KEY_RETURN: case 88:
            if(explorer.open) explorer.mark=false;
            action=ORBIS_PAD_BUTTON_CROSS; break;
        case ORBIS_KEYBOARD_KEY_ESCAPE: case ORBIS_KEYBOARD_KEY_BACKSPACE:
            action=ORBIS_PAD_BUTTON_CIRCLE; break;
        case 44:
            action=explorer.open ? ORBIS_PAD_BUTTON_LEFT|ORBIS_PAD_BUTTON_CROSS : ORBIS_PAD_BUTTON_CROSS;
            break;
        case 4:
            if(explorer.open && (keys->mods & (ORBIS_KEYBOARD_MOD_LEFT_CTRL|ORBIS_KEYBOARD_MOD_RIGHT_CTRL)))
                action=ORBIS_PAD_BUTTON_SQUARE;
            break;
        case ORBIS_KEYBOARD_KEY_F4: action=ORBIS_PAD_BUTTON_R1;break;
        case ORBIS_KEYBOARD_KEY_F3: action=ORBIS_PAD_BUTTON_L1;break;
        case ORBIS_KEYBOARD_KEY_F2:
            action=ORBIS_PAD_BUTTON_SQUARE;
            break;
        case ORBIS_KEYBOARD_KEY_F5: action=ORBIS_PAD_BUTTON_TRIANGLE; break;
        case ORBIS_KEYBOARD_KEY_F9:
            action=ORBIS_PAD_BUTTON_OPTIONS;
            break;
        }
    }
    last_keys=*keys;
    return action;
}

static uint32_t keyboard_poll(unsigned ticks) {
    if(!keyboard_ready && ticks%300==299)keyboard_init();
    if(keyboard<0 && ticks%180==179) keyboard_connect();
    if(keyboard<0) return 0;
    OrbisKeyboardData keys={0};
    int rc=sceKeyboardReadState(keyboard,&keys);
    if(rc<0){
        log_msg("KeyboardReadState: 0x%08X",(unsigned)rc);
        sceKeyboardClose(keyboard);
        keyboard=-1;
        memset(&last_keys,0,sizeof last_keys);
        return 0;
    }
    return key_action(&keys);
}

static void list_slots(UiState *state) {
    state->selected_slot = 0;
    state->stock_backup_count=state->menu_index==IMPORT_USB?stock_backup_count(state->usb_path):0;
    errno=0;
    state->backup_slot_count = state->menu_index == IMPORT_USB
        ? usb_slots(state->usb_path, state->backup_slots, MAX_BACKUP_SLOTS)
        : scan_backups(local_archive(state->secondary_archive), state->backup_slots, MAX_BACKUP_SLOTS);
    state->slot_error=errno;
}

static bool refresh_usb(UiState *state) {
    char previous[64];
    snprintf(previous,sizeof previous,"%s",state->usb_path);
    state->usb_count=list_usb_mounts(state->usb_mounts,8);
    state->selected_usb=0;
    for(int i=0;i<state->usb_count;i++)
        if(!strcmp(previous,state->usb_mounts[i])){state->selected_usb=i;break;}
    snprintf(state->usb_path,sizeof state->usb_path,"%s",
             state->usb_count?state->usb_mounts[state->selected_usb]:"");
    return strcmp(previous,state->usb_path)!=0;
}

static void scan_drive(UiState *state);
static void select_usb(UiState *state,int step) {
    if(!state->usb_count){list_slots(state);snprintf(state->status,sizeof state->status,"USB не найден: подключите накопитель и нажмите △ / F5");return;}
    state->selected_usb=(state->selected_usb+state->usb_count+step)%state->usb_count;
    snprintf(state->usb_path,sizeof state->usb_path,"%s",state->usb_mounts[state->selected_usb]);
    state->preview_ok=false;
    state->status[0]=0;
    if(!state->writable || state->usb_backup)scan_drive(state);
    else list_slots(state);
    log_msg("USB выбран: %s (%d/%d)",state->usb_path,state->selected_usb+1,state->usb_count);
}

static void scan_drive(UiState *state) {
    state->writable = prepare_storage();
    state->usb_backup=false;
    snprintf(state->backup_store,sizeof state->backup_store,"%s",BACKUP_DIR);
    if (!state->writable) {
        int error=errno;
        char reason[96];
        snprintf(reason,sizeof reason,BACKUP_DIR " / %s: %s (%d)",storage_step(),error_name(error),error);
        log_msg("%s",reason);
        char usb_store[128];
        if(state->usb_path[0] && usb_backup_base(state->usb_path,usb_store,sizeof usb_store) &&
           prepare_storage_at(usb_store)){
            state->writable=true;
            state->usb_backup=true;
            snprintf(state->backup_store,sizeof state->backup_store,"%s",usb_store);
            snprintf(state->status,sizeof state->status,"Локальная папка недоступна; копия на USB: %s",usb_store);
            state->failed=false;
            log_msg("%s",state->status);
        }else{
            state->failed=true;
            snprintf(state->status,sizeof state->status,"%s; USB: %s (%d)",reason,storage_step(),errno);
            log_msg("%s", state->status);
        }
    }
    list_slots(state);
    state->disk_free_bytes = get_free_space(state->backup_store);
    state->review_space_unknown=errno!=0;
}

static void refresh(UiState *state) {
    state->status[0] = 0;
    state->failed = false;
    refresh_usb(state);
    scan_drive(state);
    if (state->usb_path[0]) log_msg("USB: %s", state->usb_path);
    if (state->writable) log_msg("%s: запись и размер 1 Б проверены",state->backup_store);
    if(state->writable && !state->disk_free_bytes)log_msg("%s",state->review_space_unknown?"statfs: свободное место неизвестно":"Диск заполнен");
    state->db_readable = can_read_db();
    const char *msg = state->db_readable ? "app.db: чтение доступно" : "app.db: чтение не подтверждено";
    log_msg("%s", msg);
}

static void run_backup(UiState *state, bool only, bool confirmed) {
    state->backup_result=0;
    state->reviewing=false;
    if(only) { state->mask=CATEGORY(EXTRA); state->mode=SELECTED; }
    state->choosing=false;
    state->menu_index=CREATE;
    state->result_open=false;
    state->partial=false;
    scan_drive(state);
    if(state->writable && strcmp(state->reviewed_store,state->backup_store)){
        snprintf(state->status,sizeof state->status,"Назначение изменилось. Повторите предпросмотр");
        state->failed=true;
        state->result_open=true;
        return;
    }
    if (!state->writable) {
        state->failed = true;
        state->result_open = true;
        ui_render();
        return;
    }
    BackupOptions options=backup_options(state->mask);
    options.confirm_small=confirmed;
    state->busy = true;
    state->failed = false;
    state->status[0] = 0;
    ui_set_progress(NULL, "Поиск доступных файлов", 0, 0);
    log_init(state->backup_store);
    int result = backup_create(state->backup_store, &options);
    state->backup_result=result;
    snprintf(state->status,sizeof state->status,"%s",last_log());
    log_close();
    state->busy = false;
    state->failed = result < 0;
    state->partial = result == 1;
    state->result_open=true;
    if(result<0 && result!=BACKUP_CONFIRM_SPACE) notify_ps4("Backup: %s",state->status);
    list_slots(state);
    state->disk_free_bytes=get_free_space(state->backup_store);
    state->review_space_unknown=errno!=0;
}

static int open_pad(UiState *state) {
    int user;
    int result = sceUserServiceGetInitialUser(&user);
    if (result < 0) return result;
    set_profile_id((unsigned)user);
    sceUserServiceGetUserName(user, state->active_user_name, sizeof(state->active_user_name));
    state->active_user_name[sizeof(state->active_user_name)-1] = 0;
    return scePadOpen(user, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
}

static void transfer(UiState *state) {
    bool importing = state->menu_index == IMPORT_USB;
    const char *name = state->backup_slots[state->selected_slot];
    state->busy = true;
    state->status[0] = 0;
    ui_set_progress(NULL, "Проверка архива и свободного места", 0, 0);
    log_msg("%s: %s", importing ? "С USB на PS4" : "С PS4 на USB", name);
    enum TransferResult result=transfer_slot(state->usb_path,name,importing,state->secondary_archive,
                                            state->transfer_confirm,state->status);
    state->busy=false;
    state->failed=result==TRANSFER_ERROR;
    state->transfer_confirm=result==TRANSFER_CONFIRM;
    state->preview=state->transfer_confirm || view.offer!=OFFER_NONE;
    log_msg("%s",state->status);
    if(state->preview)return;
    state->disk_free_bytes=get_free_space(state->backup_store);
    notify_ps4("%s",state->status);
}

static void review_categories(UiState *state){
    if(!state->mask){
        snprintf(state->status,sizeof state->status,"Выберите хотя бы одну категорию");
        return;
    }
    scan_drive(state);
    if(!state->writable){state->reviewing=false;return;}
    snprintf(state->reviewed_store,sizeof state->reviewed_store,"%s",state->backup_store);
    log_init(state->backup_store);
    log_msg("Предпросмотр: маска %u, отмечено путей %d",state->mask,explorer.picked);
    view_begin();
    state->reviewing=true;
    state->calculating=true;
    state->unavailable=0;
    state->partial_mask=0;
    state->sum=0;
    memset(state->files,0,sizeof state->files);
    memset(state->sizes,0,sizeof state->sizes);
    for(int i=0;i<CATEGORY_COUNT;i++){
        if(!(state->mask&CATEGORY(i))) continue;
        state->category=i;
        ui_render();
        int saved_count=view.count;
        unsigned saved_total=view.total;
        uint64_t saved_bytes=view.bytes;
        int rc=category_size(i,&state->sizes[i],&state->files[i]);
        log_msg("Категория %d: результат %d, файлов %u, байт %llu",i,rc,state->files[i],(unsigned long long)state->sizes[i]);
        if(rc>0) state->partial_mask|=CATEGORY(i);
        if(rc<0 || !state->files[i] || UINT64_MAX-state->sum<state->sizes[i]){
            view.count=saved_count;view.total=saved_total;view.bytes=saved_bytes;
            state->unavailable|=CATEGORY(i);
            continue;
        }
        state->sum+=state->sizes[i];
    }
    state->disk_free_bytes=get_free_space(state->backup_store);
    state->review_space_unknown=errno!=0;
    view.active=false;
    state->calculating=false;
    state->category=CATEGORY_COUNT;
    log_close();
}

static void open_list(UiState *s){
    s->row=0;
    s->picking=true;
    s->item_rows=-1;
    ui_render();
    s->item_rows=list_items(s->category);
    if(!(s->mask&CATEGORY(s->category)) && !filter_count(s->category)) mark_item(-1);
}

// Suggest only a matching, readable source. Never switch profiles or trees silently.
static bool suggest_folder(const char *root,int category){
    const char *names[]={"app","home","av_contents","home","addcont","home"};
    if(category<0 || category>=DATABASES)return false;
    char path[PATH_CAP];
    if(snprintf(path,sizeof path,"%s/%s",root,names[category])>=sizeof path)return false;
    DIR *d=open_folder(path);
    if(!d)return false;
    closedir(d);browse(root);
    if(strcmp(explorer.cwd,root))return false;
    strcpy(explorer.message,"Найдена папка категории. OPTIONS / F9  Выбрать этот источник");
    return true;
}
static void suggest_source(int category){
    if(suggest_folder("/data/PS4IMPORT/user",category) || suggest_folder("/data/user",category))return;
    char root[PATH_CAP];
    for(int i=0;i<8;i++){
        snprintf(root,sizeof root,"/mnt/usb%d/user",i);
        if(suggest_folder(root,category))return;
        snprintf(root,sizeof root,"/mnt/usb%d/PS4IMPORT/user",i);
        if(suggest_folder(root,category))return;
    }
    DIR *dir=open_folder("/data/PS4IMPORT");
    if(!dir)return;
    struct dirent *entry;
    while((entry=readdir(dir))){
        if(entry->d_name[0]=='.')continue;
        snprintf(root,sizeof root,"/data/PS4IMPORT/%s/user",entry->d_name);
        if(suggest_folder(root,category)){closedir(dir);return;}
    }
    closedir(dir);
    browse("/data/PS4IMPORT");
}

static void import_menu(UiState *s){
    discover_imports();
    s->import_picker=true;s->import_row=0;s->ftp_view=false;
    for(int i=0;i<imports.count;i++)
        if(!strcmp(imports.paths[i],user_source()))s->import_row=i;
}
static int transfer_pad=-1;
static bool transfer_progress(uint64_t done,uint64_t total){
    static time_t last;
    OrbisPadData data={0};
    if(transfer_pad>=0 && !scePadReadState(transfer_pad,&data) && data.connected &&
       (data.buttons&ORBIS_PAD_BUTTON_CIRCLE))return false;
    if(keyboard>=0 && (keyboard_poll(1)&ORBIS_PAD_BUTTON_CIRCLE))return false;
    time_t now=time(NULL);
    if(!done || now!=last){
        UiState *s=ui_get_state();
        snprintf(s->status,sizeof s->status,"FTP   %.1f / %.1f МБ    Круг или Esc   Отмена",done/1048576.0,total/1048576.0);
        ui_render();
        last=now;
    }
    return true;
}
static void choose_categories(UiState *s,uint32_t buttons){
    if(s->import_picker){
        int n=imports.count;
        if(buttons & ORBIS_PAD_BUTTON_SQUARE){
            s->ftp_view=false;
            snprintf(s->status,sizeof s->status,"FTP 127.0.0.1:2121   /   Проверка папки импорта...");
            ui_render();
            discover_imports();
            char result[160];
            bool ok=ftp_import_list(result,sizeof result);
            s->ftp_view=ok;s->ftp_row=0;s->import_row=0;
            if(!ok)snprintf(s->status,sizeof s->status,"%s",result);
            log_msg("%s",result);
            return;
        }
        if(s->ftp_view){
            if(buttons & ORBIS_PAD_BUTTON_CIRCLE)import_menu(s);
            else if((buttons & ORBIS_PAD_BUTTON_CROSS) && ftp_listing.count){
                snprintf(s->status,sizeof s->status,"FTP   Подготовка копии...");
                ui_render();
                ftp_copy(s->ftp_row,s->status,sizeof s->status,transfer_progress);
                log_msg("%s",s->status);
            }
            else if((buttons & ORBIS_PAD_BUTTON_UP) && s->ftp_row>0)s->ftp_row--;
            else if((buttons & ORBIS_PAD_BUTTON_DOWN) && s->ftp_row+1<ftp_listing.count)s->ftp_row++;
            else if(buttons & ORBIS_PAD_BUTTON_RIGHT){
                s->ftp_view=s->import_picker=false;s->source_picker=true;
                browse(IMPORT_ROOT);
            }
            return;
        }
        if(buttons & ORBIS_PAD_BUTTON_CIRCLE)s->import_picker=false;
        else if(buttons & ORBIS_PAD_BUTTON_R1)import_menu(s);
        else if(buttons & ORBIS_PAD_BUTTON_RIGHT){
            s->import_picker=false;s->source_picker=true;
            browse("/");
            if(!imports.error)browse(IMPORT_ROOT);
        }else if(n){
            if(buttons&ORBIS_PAD_BUTTON_UP)s->import_row=(s->import_row+n-1)%n;
            else if(buttons&ORBIS_PAD_BUTTON_DOWN)s->import_row=(s->import_row+1)%n;
            else if(buttons&ORBIS_PAD_BUTTON_CROSS){
                if(!use_import(s->import_row)){
                    import_menu(s);snprintf(s->status,sizeof s->status,"Папка недоступна. Список обновлён");return;
                }
                s->import_picker=false;s->category=0;s->mask&=CATEGORY(EXTRA);
            }
        }
        return;
    }
    if(!s->reviewing && !s->picking && (buttons&ORBIS_PAD_BUTTON_L1)){
        s->category=EXTRA;
        browse("/");
        if(!explorer.open)snprintf(s->status,sizeof s->status,"Нет доступа к корню");
        return;
    }
    if(!s->reviewing && !s->picking && (buttons&ORBIS_PAD_BUTTON_R1)){import_menu(s);return;}
    if(s->picking){
        int n=s->item_rows;
        if(buttons & (ORBIS_PAD_BUTTON_CIRCLE|ORBIS_PAD_BUTTON_LEFT)) s->picking=false;
        else if(buttons & ORBIS_PAD_BUTTON_RIGHT){
            s->source_picker=true;
            browse("/");
            if(source_missing())suggest_source(s->category);
        }
        else if(!n && (buttons & ORBIS_PAD_BUTTON_TRIANGLE)) open_list(s);
        else if(!n && (buttons & ORBIS_PAD_BUTTON_CROSS)){
            s->picking=false;
            browse("/");
        }
        else if(n>0){
            if(buttons & ORBIS_PAD_BUTTON_UP) s->row=(s->row+n-1)%n;
            else if(buttons & ORBIS_PAD_BUTTON_DOWN) s->row=(s->row+1)%n;
            else if(buttons & ORBIS_PAD_BUTTON_SQUARE) mark_item(-1);
            else if(buttons & ORBIS_PAD_BUTTON_CROSS){
                if(item_info_only(s->row)) snprintf(s->status,sizeof s->status,"Есть только описание. Данные не найдены");
                else mark_item(s->row);
            }
            else if(buttons & (ORBIS_PAD_BUTTON_OPTIONS|ORBIS_PAD_BUTTON_TRIANGLE)){
                int chosen=apply_items();
                if(chosen<0){snprintf(s->status,sizeof s->status,"Не хватает памяти");return;}
                if(chosen) s->mask|=CATEGORY(s->category);
                else s->mask&=~CATEGORY(s->category);
                s->picking=false;
            }
        }
        return;
    }

    if(buttons & ORBIS_PAD_BUTTON_CIRCLE){
        if(s->reviewing){s->reviewing=false;s->category=0;}
        else s->choosing=false;
        return;
    }
    if(s->reviewing){
        if((buttons&ORBIS_PAD_BUTTON_RIGHT) && view.count){
            s->preview=true;s->archived=false;s->preview_ok=true;s->cursor=0;
            return;
        }
        if(!(buttons & (ORBIS_PAD_BUTTON_CROSS|ORBIS_PAD_BUTTON_OPTIONS))) return;
        if(!(s->mask & ~s->unavailable)){
            s->reviewing=false;
            s->category=EXTRA;
            s->mask=CATEGORY(EXTRA);
            browse("/data");
            if(!explorer.open) browse("/");
            return;
        }
        if(s->unavailable){
            s->mask &= ~s->unavailable;
            review_categories(s);
            return;
        }
        run_backup(s,s->mask==CATEGORY(EXTRA),false);
        return;
    }
    if(buttons&ORBIS_PAD_BUTTON_UP) s->category=(s->category+CATEGORY_COUNT)%(CATEGORY_COUNT+1);
    else if(buttons&ORBIS_PAD_BUTTON_DOWN) s->category=(s->category+1)%(CATEGORY_COUNT+1);
    else if(buttons&ORBIS_PAD_BUTTON_SQUARE) {
        clear_filters();
        unsigned all=ALL_CATEGORIES & ~(explorer.picked ? 0u : CATEGORY(EXTRA));
        if(strcmp(user_source(),"/user"))all&=~CATEGORY(DATABASES);
        s->mask=s->mask==all ? 0:all;
    } else if(buttons&ORBIS_PAD_BUTTON_TRIANGLE){clear_filters(); s->mask=QUICK_SET;}
    else if((buttons&ORBIS_PAD_BUTTON_OPTIONS) ||
            (s->category==CATEGORY_COUNT && (buttons&ORBIS_PAD_BUTTON_CROSS))){
        review_categories(s);
    } else if(s->category<CATEGORY_COUNT && (buttons&(ORBIS_PAD_BUTTON_CROSS|ORBIS_PAD_BUTTON_RIGHT))){
        if(s->category==EXTRA){
            browse("/");
            return;
        }
        open_list(s);
    } else if(s->category<CATEGORY_COUNT && (buttons&ORBIS_PAD_BUTTON_LEFT)){
        if(s->category==EXTRA && !explorer.picked) browse("/");
        else s->mask^=CATEGORY(s->category);
    }
}

static bool stock_cancel_held;
static bool stock_progress(const char *part,uint64_t done,uint64_t total){
    OrbisPadData data={0};
    if(transfer_pad>=0 && !scePadReadState(transfer_pad,&data) && data.connected &&
       (data.buttons&ORBIS_PAD_BUTTON_CIRCLE)){stock_cancel_held=true;return false;}
    if(keyboard>=0 && (keyboard_poll(1)&ORBIS_PAD_BUTTON_CIRCLE))return false;
    UiState *s=ui_get_state();
    if(!done || done==total || done-s->bytes_done>=8*1024*1024 || strcmp(part,s->current_item))
        ui_set_progress(NULL,part,done,total);
    return true;
}
static void read_stock(UiState *s,bool single){
    StockSummary *st=&s->stock;
    const char *what=single?view.rows[s->cursor].path:"Все части";
    s->busy=true;s->failed=false;s->status[0]=0;
    bool ok=stock_read(st,single?s->cursor:-1,stock_progress);
    int err=errno;
    s->busy=false;
    if(ok){
        snprintf(s->status,sizeof s->status,"%s прочитаны. SHA-256",what);
        if(single)snprintf(s->status,sizeof s->status,"%s прочитан. SHA-256",what);
        log_msg("%s / SHA-256",what);
        log_msg("%.32s",st->digest);
        log_msg("%s",st->digest+32);
    }else{
        s->failed=true;
        if(err==ECANCELED)snprintf(s->status,sizeof s->status,"Чтение отменено");
        else if(err==EINVAL)snprintf(s->status,sizeof s->status,"Набор неполный. Квадрат / F2 читает одну часть");
        else snprintf(s->status,sizeof s->status,"Ошибка чтения %s: %s (%d). Обновите список",st->issue,error_name(err),err);
        log_msg("%s",s->status);
    }
}
static bool show_stock(UiState *s,const char *path){
    if(!stock_inspect(path,&s->stock)){
        int code=errno;
        const char *reason=code==EEXIST?"Две части с одним номером":
            code==ENOENT?"Нет archive.dat или нумерованных частей":
            code==EINVAL?"Выберите archive.dat или часть archive0001.dat":"Ошибка чтения .dat";
        snprintf(explorer.message,sizeof explorer.message,"%s (%d)",reason,code);
        log_msg("%s",explorer.message);
        return false;
    }
    s->stock_preview=true;s->cursor=s->stock.selected;explorer.open=false;
    s->failed=false;s->status[0]=0;
    log_msg("Частей %u, пропусков %u, ошибок %u",s->stock.parts,s->stock.missing,s->stock.unreadable);
    log_msg("Размер %llu Б, заголовок %llu Б",(unsigned long long)s->stock.bytes,(unsigned long long)s->stock.declared);
    return true;
}
static void restore_input(UiState *s,uint32_t key){
    Restore *r=&restore;
    if(r->page==R_BROWSE){
        archive_browser_key(key);
        ui_render();
        return;
    }
    if(key&ORBIS_PAD_BUTTON_CIRCLE){
        if(r->page==R_CONFIRM)r->page=R_FILES;
        else if(r->page==R_FILES || r->page==R_RESULT)restore_list(r->source,r->usb);
        else r->page=R_CLOSED;
    }else if(r->page==R_SLOTS){
        int count=s->usb_count+2;
        if(key&(ORBIS_PAD_BUTTON_LEFT|ORBIS_PAD_BUTTON_RIGHT|ORBIS_PAD_BUTTON_TRIANGLE)){
            int step=(key&ORBIS_PAD_BUTTON_LEFT)?-1:(key&ORBIS_PAD_BUTTON_RIGHT)?1:0;
            if(!step){refresh_usb(s);count=s->usb_count+2;}
            int next=(r->source+count+step)%count;
            restore_list(next,next>=2?s->usb_mounts[next-2]:"");
        }else if(key&(ORBIS_PAD_BUTTON_L1|ORBIS_PAD_BUTTON_R1)){
            r->target=(r->target+R_TARGETS+((key&ORBIS_PAD_BUTTON_L1)?-1:1))%R_TARGETS;
        }else if(r->slots){
            if(key&ORBIS_PAD_BUTTON_UP)r->slot=(r->slot+r->slots-1)%r->slots;
            if(key&ORBIS_PAD_BUTTON_DOWN)r->slot=(r->slot+1)%r->slots;
            if(key&ORBIS_PAD_BUTTON_SQUARE){
                archive_browser_open(stock_progress);
            }else if(key&ORBIS_PAD_BUTTON_CROSS){
                r->page=R_CHECK;
                ui_set_progress(NULL,"Чтение архива",0,0);
                r->page=restore_plan(stock_progress)?R_FILES:R_SLOTS;
            }
        }
    }else if(r->page==R_FILES){
        int step=(key&ORBIS_PAD_BUTTON_DOWN)?1:(key&ORBIS_PAD_BUTTON_UP)?-1:
                 (key&ORBIS_PAD_BUTTON_RIGHT)?7:(key&ORBIS_PAD_BUTTON_LEFT)?-7:0;
        r->cursor+=step;
        if(r->cursor<0)r->cursor=0;
        if(r->cursor>=r->count)r->cursor=r->count-1;
        if(key&ORBIS_PAD_BUTTON_CROSS)restore_select(r->cursor);
        else if(key&ORBIS_PAD_BUTTON_SQUARE)restore_select(r->chosen?-2:-1);
        else if((key&ORBIS_PAD_BUTTON_OPTIONS) && restore_review())r->page=R_CONFIRM;
    }else if(r->page==R_CONFIRM && (key&ORBIS_PAD_BUTTON_CROSS)){
        bool ok=restore_apply(stock_progress);
        r->failed=!ok;
        r->page=R_RESULT;
        log_msg("%s / %s",r->message,r->base);
    }else if(r->page==R_RESULT && (key&ORBIS_PAD_BUTTON_CROSS)){
        restore_list(r->source,r->usb);
    }
    ui_render();
}

static UpdateOffer staged;
static bool exit_for_update;
static void submit_update(UiState *state){
    state->update_confirm=false;
    state->busy=state->update_downloading=true;
    ui_set_progress(NULL,"Проверка перед установкой",0,0);
    int rc=update_pkg_install(&staged);
    state->busy=state->update_downloading=false;
    log_msg("AppInstUtil %s / %s / 0x%08X",staged.version,staged.path,(unsigned)rc);
    state->failed=rc!=0;
    if(rc){
        snprintf(state->status,sizeof state->status,
                 "Установка не запущена (0x%08X). См. журнал.",(unsigned)rc);
    }else{
        snprintf(state->status,sizeof state->status,"Запрос принят. Закрываем приложение.");
        exit_for_update=true;
    }
}

static void handle_input(UiState *state, uint32_t buttons) {
    if(restore.page!=R_CLOSED){ restore_input(state,buttons); return; }
    if(state->stock_preview){
        if(buttons & ORBIS_PAD_BUTTON_CIRCLE){
            state->stock_preview=false;
            state->status[0]=0;state->failed=false;
            browse(state->stock.folder);
            state->stock_browse=explorer.open;
        }else if(buttons & ORBIS_PAD_BUTTON_OPTIONS){
            if(!show_stock(state,state->stock.folder)){
                state->stock_preview=false;
                browse(state->stock.folder);
                state->stock_browse=explorer.open;
                snprintf(state->status,sizeof state->status,"Список недоступен. Проверьте USB");
                if(explorer.open)snprintf(explorer.message,sizeof explorer.message,"%s",state->status);
            }
        }else if(buttons & (ORBIS_PAD_BUTTON_CROSS|ORBIS_PAD_BUTTON_SQUARE)){
            read_stock(state,(buttons&ORBIS_PAD_BUTTON_SQUARE)!=0);
        }else if(view.count){
            int step=(buttons&ORBIS_PAD_BUTTON_DOWN)?1:(buttons&ORBIS_PAD_BUTTON_UP)?-1:
                     (buttons&ORBIS_PAD_BUTTON_RIGHT)?7:(buttons&ORBIS_PAD_BUTTON_LEFT)?-7:0;
            state->cursor+=step;
            if(state->cursor<0)state->cursor=0;
            if(state->cursor>=view.count)state->cursor=view.count-1;
        }
        ui_render();return;
    }
    if(state->preview){
        if(buttons & ORBIS_PAD_BUTTON_CIRCLE){
            state->preview=false;
            if(state->transfer_confirm || view.offer!=OFFER_NONE){
                state->status[0]=0;
                state->failed=false;
                view.offer=OFFER_NONE;
            }
            state->transfer_confirm=false;
            if(state->archived && !state->preview_ok) list_slots(state);
        }
        else if(buttons & (ORBIS_PAD_BUTTON_CROSS|ORBIS_PAD_BUTTON_OPTIONS)){
            if(state->archived && state->preview_ok && (state->transfer_confirm || view.offer!=OFFER_NONE) &&
               !(buttons & ORBIS_PAD_BUTTON_OPTIONS))return;
            if(!state->archived || (state->preview_ok && !state->usb_path[0])) state->preview=false;
            else if(state->preview_ok && state->usb_path[0] && !strcmp(state->usb_path,state->preview_usb)){
                if(view.offer!=OFFER_NONE){
                    if(!accept_transfer_offer(&state->secondary_archive))return;
                    state->transfer_confirm=false;
                }
                state->preview=false;
                transfer(state);
            }else{
                state->preview=false;
                state->transfer_confirm=false;
                list_slots(state);
                snprintf(state->status,sizeof state->status,"Проверьте накопитель и откройте копию повторно");
            }
        }else if(view.count){
            int step=(buttons&ORBIS_PAD_BUTTON_DOWN)?1:(buttons&ORBIS_PAD_BUTTON_UP)?-1:
                     (buttons&ORBIS_PAD_BUTTON_RIGHT)?8:(buttons&ORBIS_PAD_BUTTON_LEFT)?-8:0;
            state->cursor+=step;
            if(state->cursor<0) state->cursor=0;
            if(state->cursor>=view.count) state->cursor=view.count-1;
        }
        ui_render();
        return;
    }
    if (state->result_open) {
        if(state->backup_result==BACKUP_CONFIRM_SPACE && (buttons & ORBIS_PAD_BUTTON_OPTIONS)){
            run_backup(state,state->mask==CATEGORY(EXTRA),true);
            ui_render();
            return;
        }
        if((state->backup_result==BACKUP_NO_INPUT || state->backup_result==BACKUP_SELECT_SMALL) &&
           (buttons & ORBIS_PAD_BUTTON_CROSS)){
            state->result_open=false;
            state->choosing=true;
            state->mode=SELECTED;
            state->mask=CATEGORY(EXTRA);
            state->category=EXTRA;
            state->status[0]=0;
            browse("/data");
            if(!explorer.open) browse("/");
            ui_render();
            return;
        }
        if (buttons & ORBIS_PAD_BUTTON_SQUARE) {
            state->menu_index=JOURNAL;
        } else if (buttons & (ORBIS_PAD_BUTTON_CIRCLE | ORBIS_PAD_BUTTON_CROSS)) {
            state->choosing=state->failed;
            state->menu_index=CREATE;
        } else return;
        state->status[0]=0;
        state->result_open=false;
        ui_render();
        return;
    }
    state->status[0] = 0;
    if(state->stock_browse && explorer.open){
        if(buttons & ORBIS_PAD_BUTTON_TRIANGLE){
            explorer.open=false;state->stock_browse=false;
        }else if(buttons & ORBIS_PAD_BUTTON_OPTIONS ||
                 (buttons & ORBIS_PAD_BUTTON_CROSS && explorer.count &&
                  !explorer.items[explorer.row].dir)){
            const char *path=(buttons & ORBIS_PAD_BUTTON_OPTIONS)?explorer.cwd:explorer.items[explorer.row].path;
            show_stock(state,path);
        }else if(buttons & (ORBIS_PAD_BUTTON_CROSS|ORBIS_PAD_BUTTON_RIGHT)){
            browse_key(ORBIS_PAD_BUTTON_RIGHT);
        }else{
            uint32_t nav=buttons&(ORBIS_PAD_BUTTON_UP|ORBIS_PAD_BUTTON_DOWN|ORBIS_PAD_BUTTON_CIRCLE|ORBIS_PAD_BUTTON_R1);
            if(nav)browse_key(nav);
        }
        if(!explorer.open && !state->stock_preview)state->stock_browse=false;
        ui_render();return;
    }
    if(!state->choosing && !explorer.open && (state->menu_index==ARCHIVE || state->menu_index==IMPORT_USB) &&
       (buttons & ORBIS_PAD_BUTTON_OPTIONS)){
        state->secondary_archive=!state->secondary_archive;
        state->failed=false;
        state->preview_ok=false;
        list_slots(state);
        snprintf(state->status,sizeof state->status,"Локальный архив %s. Перенос не применяет игры и сохранения",
                 local_archive(state->secondary_archive));
        ui_render();return;
    }
    if(!state->choosing && !explorer.open && state->menu_index==IMPORT_USB &&
       (buttons & ORBIS_PAD_BUTTON_SQUARE)){
        if(!state->usb_path[0])snprintf(state->status,sizeof state->status,"Выберите USB и нажмите Квадрат / F2");
        else{
            char folder[128];
            snprintf(folder,sizeof folder,"%s/PS4/EXPORT/BACKUP",state->usb_path);
            browse(folder);
            if(!explorer.open)browse(state->usb_path);
            state->stock_browse=explorer.open;
        }
        ui_render();return;
    }
    if(!state->choosing && !explorer.open && (state->menu_index==ARCHIVE || state->menu_index==IMPORT_USB) &&
       (buttons & (ORBIS_PAD_BUTTON_L1|ORBIS_PAD_BUTTON_R1))){
        refresh_usb(state);
        select_usb(state,(buttons & ORBIS_PAD_BUTTON_L1)?-1:1);
        ui_render();return;
    }
    if(explorer.open && !phone_active() && (buttons&ORBIS_PAD_BUTTON_R1)){
        browse_key(ORBIS_PAD_BUTTON_R1);
    }else if(explorer.open && phone_active()){
        phone_key(buttons);
        if(!phone_active() && state->menu_index==PHONE && !state->choosing){
            explorer.open=false;
            snprintf(state->status,sizeof state->status,"%s",explorer.message[0]?explorer.message:"Телефон отключён");
        }
    }else if(explorer.open && !state->source_picker && !strcmp(explorer.cwd,"/") && (buttons & ORBIS_PAD_BUTTON_SQUARE)){
        phone_start();
    }else if(state->source_picker && explorer.open){
        if(buttons & ORBIS_PAD_BUTTON_OPTIONS){
            if(choose_source(explorer.cwd)){
                state->source_picker=false;
                explorer.open=false;
                state->mask&=CATEGORY(EXTRA);
                if(state->picking)open_list(state);
            }else snprintf(explorer.message,sizeof explorer.message,"Откройте папку с app, appmeta, home или addcont");
        }else if(buttons&ORBIS_PAD_BUTTON_TRIANGLE){
            state->source_picker=false;explorer.open=false;
        }else if(buttons&(ORBIS_PAD_BUTTON_UP|ORBIS_PAD_BUTTON_DOWN|ORBIS_PAD_BUTTON_CIRCLE))
            browse_key(buttons&(ORBIS_PAD_BUTTON_UP|ORBIS_PAD_BUTTON_DOWN|ORBIS_PAD_BUTTON_CIRCLE));
        else if(buttons&(ORBIS_PAD_BUTTON_CROSS|ORBIS_PAD_BUTTON_RIGHT)) browse_key(ORBIS_PAD_BUTTON_RIGHT);
        if(!explorer.open) state->source_picker=false;
    }else if(explorer.open && (buttons&ORBIS_PAD_BUTTON_RIGHT) && explorer.count && !explorer.items[explorer.row].dir){
        if(explorer.items[explorer.row].error)browse_key(ORBIS_PAD_BUTTON_CROSS);
        else phone_send(explorer.items[explorer.row].path);
    }else if (explorer.open) {
        if ((buttons & ORBIS_PAD_BUTTON_OPTIONS) && explorer.picked) {
            explorer.open = false;
            state->mask=state->choosing?(state->mask|CATEGORY(EXTRA)):CATEGORY(EXTRA);
            state->choosing=true;
            state->menu_index=CREATE;
            review_categories(state);
        } else {
            if((buttons & ORBIS_PAD_BUTTON_OPTIONS) && !explorer.picked){
                snprintf(explorer.message,sizeof explorer.message,"Сначала отметьте файл или папку: Влево + X / Пробел");
                return;
            }
            browse_key(buttons);
            if (!explorer.open && (explorer.picked || state->choosing)) {
                if(!state->choosing) state->mask=0;
                state->menu_index=CREATE;
                state->choosing=true;
                state->reviewing=false;
                state->category=EXTRA;
                if(explorer.picked) state->mask|=CATEGORY(EXTRA);
                else state->mask&=~CATEGORY(EXTRA);
            }
        }
    } else if (state->choosing) {
        choose_categories(state,buttons);
    } else if(state->menu_index==RESTORE && (buttons & ORBIS_PAD_BUTTON_CROSS)){
        refresh_usb(state);
        restore_list(0,"");
        if(!restore.slots)restore_list(1,"");
        for(int i=0;!restore.slots && i<state->usb_count;i++)restore_list(i+2,state->usb_mounts[i]);
    } else if(state->menu_index==UPDATE && (buttons & (ORBIS_PAD_BUTTON_CROSS|ORBIS_PAD_BUTTON_TRIANGLE))){
        state->busy=true;
        state->update_downloading=true;
        state->update_confirm=false;
        state->status[0]=0;
        state->failed=false;
        ui_set_progress("Обновление","Подключение к GitHub",0,0);
        int rc=update_pkg_download(&staged,(buttons&ORBIS_PAD_BUTTON_TRIANGLE)!=0);
        state->busy=false;
        state->update_downloading=false;
        if(rc<0){
            state->failed=true;
            if((unsigned)rc==0x80431073)
                snprintf(state->status,sizeof state->status,"HTTPS: заголовок ответа слишком велик (0x%08X)",(unsigned)rc);
            else if((unsigned)rc==0x8095f00c)
                snprintf(state->status,sizeof state->status,"HTTPS: сертификат не доверен (0x%08X)",(unsigned)rc);
            else if(rc==-19)
                snprintf(state->status,sizeof state->status,"Набор CA недоступен. Проверьте /app0/ca-bundle.pem");
            else if(rc==-14)
                snprintf(state->status,sizeof state->status,"Нет доступа на запись PKG: /data/pkg, /data/nexHEN/pkgs, USB");
            else if(rc==-15 || rc==-16)
                snprintf(state->status,sizeof state->status,"Проверка PKG не пройдена (%d)",rc);
            else if(rc==-5 || rc==-3)
                snprintf(state->status,sizeof state->status,"Размер PKG не совпадает с релизом (%d)",rc);
            else if(rc==-4 || rc==-17)
                snprintf(state->status,sizeof state->status,"Ошибка записи PKG (%d)",rc);
            else snprintf(state->status,sizeof state->status,"Обновление: ошибка 0x%08X. См. журнал",(unsigned)rc);
            log_msg("Загрузка PKG с GitHub: 0x%08X (%d)",(unsigned)rc,rc);
            state->update_confirm=false;
            notify_ps4("%s",state->status);
        }else if(rc==2){
            state->update_confirm=false;
            snprintf(state->status,sizeof state->status,"Уже установлена последняя версия");
            notify_ps4("Уже установлена последняя версия");
        }else if(staged.patch){
            submit_update(state);
        }else{
            state->update_confirm=true;
            snprintf(state->status,sizeof state->status,"Полный PKG %s проверен. OPTIONS / F9 для установки.",staged.version);
        }
    } else if(state->menu_index==UPDATE && state->update_confirm && (buttons & ORBIS_PAD_BUTTON_OPTIONS)){
        submit_update(state);
    } else if (buttons & ORBIS_PAD_BUTTON_CIRCLE) {
        state->update_confirm=false;
        state->menu_index=CREATE;
        list_slots(state);
    } else if (state->menu_index == PHONE && (buttons & ORBIS_PAD_BUTTON_CROSS)) {
        browse("/");
        if(explorer.open)phone_start();
        if(!phone_active()){
            explorer.open=false;
            snprintf(state->status,sizeof state->status,"%s",explorer.message[0]?explorer.message:"Телефон недоступен");
        }
    } else if (buttons & ORBIS_PAD_BUTTON_TRIANGLE) {
        refresh(state);
    } else if (buttons & (ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN)) {
        int step = (buttons & ORBIS_PAD_BUTTON_UP) ? -1 : 1;
        state->status[0]=0;
        state->failed=false;
        state->menu_index = (state->menu_index + MAX_MENU_ITEMS + step) % MAX_MENU_ITEMS;
        state->update_confirm=false;
        list_slots(state);
    } else if (buttons & ORBIS_PAD_BUTTON_SQUARE) {
        state->menu_index = JOURNAL;
    } else if ((state->menu_index == ARCHIVE || state->menu_index == IMPORT_USB) && state->backup_slot_count &&
               (buttons & (ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT))) {
        int step = (buttons & ORBIS_PAD_BUTTON_LEFT) ? -1 : 1;
        int count = state->backup_slot_count;
        state->selected_slot = (state->selected_slot + count + step) % count;
    } else if (buttons & ORBIS_PAD_BUTTON_CROSS) {
        if (state->menu_index == CREATE) {
            state->choosing=true;
            state->reviewing=false;
            state->category=0;
            clear_filters();
            state->mask=explorer.picked ? CATEGORY(EXTRA) : 0;
            state->picking=false;
            state->import_picker=false;
        }
        else if ((state->menu_index == ARCHIVE || state->menu_index == IMPORT_USB) && state->backup_slot_count){
            state->cursor=0;
            state->busy=true;
            ui_set_progress(NULL,"Проверка архива и SHA-256",0,0);
            state->archived=true;
            state->transfer_confirm=false;
            state->status[0]=0;
            snprintf(state->preview_usb,sizeof state->preview_usb,"%s",state->usb_path);
            state->preview_ok=view_archive(state->usb_path,state->backup_slots[state->selected_slot],state->menu_index==IMPORT_USB,state->secondary_archive);
            state->busy=false;
            state->preview=true;
        }
        else refresh(state);
    }
    ui_render();
}

int main(void) {
    if (!ui_init()) {
        notify_ps4("PS4 Custom Backup 01.41: VideoOut initialization failed");
        return 1;
    }
    UiState *state = ui_get_state();
    log_msg("Интерфейс запущен: 01.41");
    /* Run before UserService, Pad and source scanning. UI is ready for diagnostics. */
    ui_render();
    int trust_result = update_trust_prepare();
    int access_result = system_access_init();
    bool startup_log = prepare_storage();
    if (startup_log) log_init(BACKUP_DIR);
    log_msg("ps4-libjbc: %s (%d)", system_access_message(access_result), access_result);
    log_msg("HTTPS CA: %s (%d)",trust_result>0?"загружены":"недоступны",trust_result);
    const char *probe_paths[] = {"/user", "/user/app", "/user/home", "/system_data/priv/mms"};
    for (unsigned i = 0; i < sizeof(probe_paths)/sizeof(probe_paths[0]); ++i) {
        errno = 0;
        DIR *dir = opendir(probe_paths[i]);
        int error = dir ? 0 : errno;
        if (dir) closedir(dir);
        if (i == 0) state->system_readable = error == 0;
        log_msg("Доступ %s: %s (%d)", probe_paths[i], error ? error_name(error) : "OK", error);
    }
    if (startup_log) log_close();
    if (state->system_readable) notify_ps4("Jailbroken!");
    int user_init = sceUserServiceInitialize(NULL);
    int pad_init = scePadInit();
    if (user_init < 0) log_msg("UserService: 0x%08X", (unsigned)user_init);
    if (pad_init < 0) log_msg("PadInit: 0x%08X", (unsigned)pad_init);
    keyboard_init();
    int pad = open_pad(state);
    if (pad < 0) log_msg("PadOpen: 0x%08X", (unsigned)pad);
    state->pad_missing = pad < 0;
    refresh(state);
    discover_imports();
    ui_render();

    unsigned ticks = 0;
    uint32_t previous = 0;
    for (;;) {
        transfer_pad=pad;
        uint32_t key=keyboard_poll(ticks);
        OrbisPadData data = {0};
        if (pad >= 0 && scePadReadState(pad, &data) == 0 && data.connected) {
            if (state->pad_missing) {
                state->pad_missing = false;
                ui_render();
            }
            uint32_t pressed = data.buttons & ~previous;
            if(stock_cancel_held){
                pressed&=~ORBIS_PAD_BUTTON_CIRCLE;
                stock_cancel_held=(data.buttons&ORBIS_PAD_BUTTON_CIRCLE)!=0;
            }
            previous = data.buttons;

            if (explorer.open && (pressed & ORBIS_PAD_BUTTON_CROSS))
                pressed |= data.buttons & ORBIS_PAD_BUTTON_LEFT;
            if (pressed) { key=0; state->keyboard=false; handle_input(state, pressed); }
        } else {
            previous = 0;
            if (!state->pad_missing) {
                state->pad_missing = true;
                ui_render();
            }
            if (ticks % 120 == 119) {
                if (pad >= 0) scePadClose(pad);
                pad = open_pad(state);
            }
        }
        if(key){ state->keyboard=true; handle_input(state,key); }
        if(exit_for_update)break;
        if (++ticks % 180 == 0) {
            if (refresh_usb(state)) {
                if(restore.page!=R_CLOSED && restore.page!=R_RESULT && restore.source>=2){
                    restore_list(0,"");
                    strcpy(restore.message,"USB изменился. Выберите источник заново.");
                }
                if(state->preview && state->archived){
                    state->preview_ok=false;
                    state->transfer_confirm=false;
                    view.offer=OFFER_NONE;
                }
                if(restore.page==R_CLOSED && !state->stock_browse && !state->stock_preview &&
                   (state->usb_backup || !state->writable))scan_drive(state);
                else if ((state->menu_index == ARCHIVE || state->menu_index==IMPORT_USB) && !state->preview) list_slots(state);
                if (!state->result_open && !state->stock_preview) state->status[0] = 0;
                if(state->stock_preview){
                    state->stock.digest[0]=0;state->failed=true;
                    snprintf(state->status,sizeof state->status,"USB изменился. OPTIONS / F9 обновит список");
                }
                log_msg("USB: %s", state->usb_path[0] ? state->usb_path : "отключён");
                ui_render();
            }
        }
        sceKernelUsleep(16000);
    }

    // All work in this loop is synchronous. Leave the staged PKG for the OS.
    log_close();
    if(keyboard>=0)sceKeyboardClose(keyboard);
    if(pad>=0)scePadClose(pad);
    if(user_init==0)sceUserServiceTerminate();
    sceKernelUsleep(350000);
    ui_shutdown();
    return 0;
}
