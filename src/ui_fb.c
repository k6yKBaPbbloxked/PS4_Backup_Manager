#include "archive_browser.h"
#include "restore.h"
#include "ftp_import.h"
#include "fs_utils.h"
#include "phone.h"
#include "backup_engine.h"
#include "explorer.h"
#include "ui_fb.h"
#include "glyphs.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#ifndef UI_PREVIEW
#include <orbis/VideoOut.h>
#include <sched.h>
#include <orbis/libkernel.h>
#endif

#define WIDTH 1920
#define HEIGHT 1080
#define WHITE 0xffffffffu
#define ICE 0xffc3e6ffu
#define AQUA 0xff73f2ffu
#define INK 0xff063d88u
#define LOG_ROWS 11

static UiState state;
static char history[LOG_ROWS][180];
static int rows;
static uint32_t backdrop[HEIGHT][WIDTH];
static uint32_t screen[HEIGHT][WIDTH];

static uint32_t mix(uint32_t a, uint32_t b, unsigned weight) {
    unsigned inv = 256 - weight;
    unsigned outer = ((a & 0xff00ff) * inv + (b & 0xff00ff) * weight) >> 8;
    unsigned green = ((a & 0xff00) * inv + (b & 0xff00) * weight) >> 8;
    return 0xff000000 | (outer & 0xff00ff) | (green & 0xff00);
}

static void background(void) {
    for (int x = 0; x < WIDTH; ++x) {
        double u = (double)x / WIDTH;
        double crest = 570 + 190 * sin(u * 5.2 + 0.6);
        for (int y = 0; y < HEIGHT; ++y) {
            double dx = (x - 1460) / 1150.0, dy = (y - 365) / 640.0;
            uint32_t base = mix(0xff001446, 0xff0864de, 242.0 / (1 + dx*dx + dy*dy));
            double dist = (y - crest) / 115;
            backdrop[y][x] = mix(base, 0xff039cff, 110.0 / (1 + dist*dist));
        }
        for (int k = 0; k < 64; ++k) {
            double v = k / 63.0;
            double pos = crest + 18*sin(u*8.0) + v*(65 + 142*sin(7*u+1.9)) + 45*v*v;
            int y = (int)pos;
            unsigned strength = k == 0 ? 150 : 16 + (63-k)/3;
            unsigned sub = strength * (pos-y);
            backdrop[y][x] = mix(backdrop[y][x], AQUA, strength-sub);
            backdrop[y+1][x] = mix(backdrop[y+1][x], AQUA, sub);
        }
    }
}

static void box(int x, int y, int w, int h, uint32_t color, int alpha) {
    for (int j = y; j < y+h; ++j)
        for (int i = x; i < x+w; ++i)
            screen[j][i] = mix(screen[j][i], color, alpha);
}

static void dot(int x, int y, int r, uint32_t color) {
    for (int j = -r; j <= r; ++j)
        for (int i = -r; i <= r; ++i)
            if (i*i+j*j <= r*r) screen[y+j][x+i] = color;
}

static void line(int x, int y, int a, int b, int r, uint32_t color) {
    int dx = a-x, dy = b-y;
    int steps = abs(dx) + abs(dy);
    if (!steps) return;
    for (int i=0; i<=steps; ++i)
        dot(x+dx*i/steps, y+dy*i/steps, r, color);
}

static void ring(int x, int y, int radius, int stroke, uint32_t color) {
    for (int j = -radius; j <= radius; ++j) {
        for (int i = -radius; i <= radius; ++i) {
            float opacity = radius - sqrtf((float)(i*i + j*j));
            if (opacity <= 0 || opacity >= stroke+1) continue;
            if (opacity > stroke) opacity = stroke+1-opacity;
            if (opacity > 1) opacity = 1;
            screen[y+j][x+i] = mix(screen[y+j][x+i], color, 255*opacity);
        }
    }
}

// ASCII and Cyrillic. Consume unsupported codepoints as a single placeholder.
static int next_glyph(const unsigned char **cursor) {
    unsigned c = *(*cursor)++;
    if (c >= 32 && c < 127) return c-32;
    if ((c == 208 || c == 209) && (**cursor & 192) == 128) {
        unsigned code = ((c & 31)<<6) | (*(*cursor)++ & 63);
        if (code >= 1040 && code <= 1103) return 95 + code-1040;
        if (code == 1025) return 159;
        if (code == 1105) return 160;
    }
    while ((**cursor & 192) == 128) ++*cursor;
    return '?' - 32;
}

static void label(int x, int baseline, int limit, int font, uint32_t color, const char *text) {
    const unsigned char *cursor = (const unsigned char *)text;
    while (*cursor) {
        const Glyph *g = &glyphs[font][next_glyph(&cursor)];
        if (x + g->advance > limit || x + g->left + g->width > limit) break;
        const unsigned char *mask = glyph_alpha + g->offset;
        for (int j=0; j<g->height; ++j) {
            uint32_t *p = &screen[baseline + g->top + j][x + g->left];
            for (int i=0; i<g->width; ++i, ++mask)
                if (*mask) p[i] = mix(p[i], color, *mask);
        }
        x += g->advance;
    }
}

static void layers(int x, int y, uint32_t c) {
    line(x-25,y-10,x,y-22,2,c);
    line(x,y-22,x+25,y-10,2,c);
    for (int i = -10; i <= 12; i+=11) {
        line(x-25,y+i,x,y+i+12,2,c);
        line(x,y+i+12,x+25,y+i,2,c);
    }
}

enum { BOLT_ICON = MAX_MENU_ITEMS };
static void icon(int index, int x, int y, uint32_t c) {
    switch (index) {
    case CREATE:
        layers(x,y,c);
        break;
    case BOLT_ICON:
        line(x+6,y-23,x-14,y+3,2,c);
        line(x-14,y+3,x+1,y+3,2,c);
        line(x+1,y+3,x-5,y+23,2,c);
        line(x-5,y+23,x+16,y-4,2,c);
        line(x+16,y-4,x+2,y-4,2,c);
        line(x+2,y-4,x+6,y-23,2,c);
        break;
    case PHONE:
        box(x-17,y-24,34,48,c,256);box(x-14,y-20,28,37,INK,256);dot(x,y+21,2,INK);
        break;
    case IMPORT_USB:
    case ARCHIVE:
        line(x-21,y-10,x+21,y-10,2,c);
        line(x-21,y-10,x-21,y+17,2,c);
        line(x+21,y-10,x+21,y+17,2,c);
        line(x-21,y+17,x+21,y+17,2,c);
        line(x-23,y-18,x+23,y-18,2,c);
        line(x-6,y-1,x+6,y-1,2,c);
        break;
    case UPDATE:
        line(x-20,y,x+19,y,2,c);line(x+19,y,x+10,y-9,2,c);
        line(x+19,y,x+10,y+9,2,c);
        break;
    case RESTORE:
        line(x-22,y-12,x+13,y-12,2,c);
        line(x-22,y-12,x-10,y-23,2,c);
        line(x-22,y-12,x-10,y-1,2,c);
        line(x+13,y-12,x+20,y-5,2,c);
        line(x+20,y-5,x+20,y+11,2,c);
        line(x+20,y+11,x+13,y+18,2,c);
        line(x+13,y+18,x-16,y+18,2,c);break;
    case JOURNAL:
        for (int j=-14;j<=14;j+=14) {
            dot(x-20,y+j,3,c);
            line(x-9,y+j,x+21,y+j,2,c);
        }
        break;
    }
}

static void drive_symbol(int x, int y) {
    ring(x,y,104,2,0xff64cfff);
    ring(x,y,94,2,0xff348cec);
    for (int i=0;i<2;++i) {
        int top=y-48+i*54;
        box(x-61,top,122,42,WHITE,256);
        box(x-57,top+4,114,34,INK,256);
        dot(x+39,top+21,6,AQUA);
        box(x-41,top+19,40,4,WHITE,256);
    }
}

static void menu(void) {
    const char *names[] = {"Создать копию", "Восстановить копию", "Телефон MTP", "С PS4 на USB", "С USB на PS4", "Журнал", "Обновление"};
    const char *details[] = {"Категории и свои файлы", "Просмотр и выбор файлов",
                             "Передать файлы по USB с Android", "Скопировать архив на флешку", "Перенести архив без установки", "Последние события и ошибки", "Обновить через GitHub"};
    for (int i=0;i<MAX_MENU_ITEMS;++i){
        int y = 272+i*72;
        bool selected = i == state.menu_index;
        box(116,y,752,68,selected ? WHITE : 0xff00133f,selected ? 248 : 115);
        if (selected) box(116,y,8,68,AQUA,256);
        uint32_t color = selected ? INK : WHITE;
        icon(i,183,y+34,color);
        label(244,y+31,833,1,color,names[i]);
        label(244,y+57,833,0,selected ? 0xff315884 : ICE,details[i]);
        if (selected) {
            line(812,y+24,822,y+34,2,color);
            line(822,y+34,812,y+44,2,color);
        }
    }
}

static void panel(void) {
    char text[240];
    bool connected = state.writable;
    if (state.busy) {
        label(972,433,1800,2,WHITE,state.update_downloading?"Обновление":"Обработка данных");
        double fraction = state.bytes_total ? (double)state.bytes_done/state.bytes_total : 0;
        if (fraction > 1) fraction = 1;
        snprintf(text,sizeof(text),"%.0f%%     %.1f МБ",fraction*100,state.bytes_done/1048576.0);
        label(972,503,1800,1,WHITE,text);
        box(972,540,806,12,INK,200);
        box(972,540,(int)(806*fraction),12,AQUA,256);
        label(972,620,1800,0,WHITE,state.current_item);
        return;
    }
    if (state.menu_index == UPDATE) {
        label(975,394,1790,2,WHITE,"Обновление");
        label(975,471,1790,1,AQUA,"X / Enter  Обновить");
        label(975,540,1790,0,WHITE,"Подходящий патч установится автоматически.");
        label(975,588,1790,0,WHITE,"Если система примет запрос, приложение");
        label(975,630,1790,0,WHITE,"закроется. Дождитесь конца установки.");
        label(975,715,1790,0,AQUA,"Треугольник / F5  Полный PKG");
        label(975,765,1790,0,ICE,"Для полного пакета нужно подтверждение.");
        return;
    }
    if (state.menu_index == PHONE) {
        label(975,387,1790,2,WHITE,"Телефон через USB MTP");
        label(975,472,1790,0,WHITE,"Разблокируйте Android и включите «Передача файлов»");
        label(975,542,1790,0,WHITE,"X / Enter  Подключить и открыть телефон");
        label(975,612,1790,0,ICE,"Выберите файл; повторное X подтвердит приём");
        label(975,682,1790,0,ICE,"При EACCES в /data используется выбранный USB");
        return;
    }
    if (state.menu_index == RESTORE) {
        label(975,387,1790,2,WHITE,"Восстановление");
        label(975,476,1790,0,AQUA,"X / Enter  Выбрать копию");
        label(975,548,1790,0,WHITE,"Квадрат / F2 в списке откроет просмотр.");
        label(975,610,1790,0,ICE,"Выберите файлы и место восстановления.");
        label(975,692,1790,0,ICE,"Перед записью проверьте список конфликтов.");
        return;
    }
    if (state.menu_index == JOURNAL) {
        box(930,292,874,575,0xff00133f,160);
        label(970,355,1770,1,WHITE,"Журнал сеанса");
        for (int i=0;i<rows;++i)
            label(970,410+40*i,1770,0,i==rows-1 ? AQUA : ICE,history[i]);
        return;
    }
    if(state.menu_index==ARCHIVE || state.menu_index==IMPORT_USB){
        snprintf(text,sizeof text,"PS4   %s     OPTIONS / F9   Сменить папку",local_archive(state.secondary_archive));
        label(957,321,1800,0,AQUA,text);
    }
    if ((state.menu_index == ARCHIVE || state.menu_index == IMPORT_USB) && state.backup_slot_count) {
        int n = state.selected_slot;
        snprintf(text,sizeof(text),"Копия %d из %d",n+1,state.backup_slot_count);
        label(987,460,1790,1,ICE,text);
        label(987,546,1790,2,WHITE,state.backup_slots[n]);
        label(987,619,1790,0,ICE,state.menu_index==IMPORT_USB?
              "L1 / R1 USB    Влево / вправо Копия    Квадрат / F2 Штатный .dat":
              "L1 / R1 USB    Влево / вправо Копия    X / Enter Просмотр");
        snprintf(text,sizeof text,"%s",state.menu_index==IMPORT_USB?
                 "Перенос архива. Игры и сохранения не применяются":"На USB в /PS4/EXPORT/BACKUP/");
        label(987,690,1790,0,AQUA,text);
        snprintf(text,sizeof text,"USB %d/%d: %s",state.usb_count?state.selected_usb+1:0,state.usb_count,
                 state.usb_path[0]?state.usb_path:"Подключите USB");
        label(987,742,1790,0,WHITE,text);
        return;
    }
    if(state.menu_index==ARCHIVE){
        if(state.slot_error)snprintf(text,sizeof text,"Открытие папки PS4   %s (%d)",error_name(state.slot_error),state.slot_error);
        else snprintf(text,sizeof text,"В папке нет готовых копий");
        label(985,512,1800,1,WHITE,text);
        snprintf(text,sizeof text,"USB %d/%d   %s",state.usb_count?state.selected_usb+1:0,state.usb_count,state.usb_path);
        label(985,625,1800,0,ICE,text);
        label(985,704,1800,0,ICE,"L1 / R1  Сменить USB     Треугольник / F5  Обновить");
        return;
    }
    drive_symbol(1370,442);
    if (state.menu_index == IMPORT_USB) {
        if(state.usb_path[0] && state.slot_error){
            snprintf(text,sizeof text,"Чтение папки USB   %s (%d)",error_name(state.slot_error),state.slot_error);
            label(1020,640,1800,1,WHITE,text);
        }else label(1020,640,1800,1,WHITE,state.usb_path[0] ? "Нет копий менеджера на USB" : "Подключите USB");
        if(state.stock_backup_count){
            snprintf(text,sizeof text,"Штатных копий PS4: %d (archive.dat)",state.stock_backup_count);
            label(1100,600,1800,0,AQUA,text);
        }
        snprintf(text,sizeof text,"USB %d/%d: %s",state.usb_count?state.selected_usb+1:0,state.usb_count,
                 state.usb_path[0]?state.usb_path:"-");
        label(1100,711,1800,0,ICE,text);
        label(1100,758,1800,0,ICE,"L1 / R1 USB    Квадрат / F2   Папка или .dat");
        return;
    }
    const char *title = !connected ? "Проверьте доступ" :
        state.usb_backup ? "Запись на USB" : "Локальный диск";
    int length = 0;
    const unsigned char *cursor = (const unsigned char *)title;
    while (*cursor) length += glyphs[2][next_glyph(&cursor)].advance;
    label(1370-length/2,640,1800,2,WHITE,title);
    if (!connected) {
        label(1138,704,1800,0,ICE,"Проверка /data/PS4BACKUP/");
        label(1199,748,1800,0,ICE,"Квадрат  /  Журнал");
    } else {
        snprintf(text,sizeof text,"%s",state.backup_store);
        label(1120,704,1800,0,ICE,text);
        if (state.disk_free_bytes) {
            snprintf(text,sizeof(text),"Свободно %.1f ГБ", state.disk_free_bytes/1073741824.0);
            label(1250,748,1800,0,ICE,text);
        }
    }
}

static void footer(void) {
    int y = 988;
    box(116,936,1688,1,ICE,112);
    if (state.update_downloading) {
        double fraction = state.bytes_total ? (double)state.bytes_done/state.bytes_total : 0;
        if (fraction > 1) fraction = 1;
        box(116,949,1688,10,INK,220);
        box(116,949,(int)(1688*fraction),10,AQUA,256);
        char progress[192];
        if (state.bytes_total)
            snprintf(progress,sizeof progress,"Обновление: %.0f%%    %.1f / %.1f МБ    %s",
                     fraction*100,state.bytes_done/1048576.0,state.bytes_total/1048576.0,state.current_item);
        else snprintf(progress,sizeof progress,"Обновление: %s",state.current_item);
        label(116,1004,1800,0,WHITE,progress);
        return;
    }
    if (state.busy) {
        label(117,997,1790,0,WHITE,"Не выключайте консоль во время копирования");
        return;
    }
    if(state.menu_index==ARCHIVE || state.menu_index==IMPORT_USB){
        label(116,997,1800,0,WHITE,state.menu_index==IMPORT_USB?
              "X / Enter  Просмотр    OPTIONS / F9  Папка PS4    F2 / Квадрат  .dat    F5  Обновить    Круг / Esc  Назад":
              "X / Enter  Просмотр    OPTIONS / F9  Папка PS4    F2 / Квадрат  Журнал    F5  Обновить    Круг / Esc  Назад");
        return;
    }
    if (state.menu_index==UPDATE) {
        label(116,997,1800,0,WHITE,state.update_confirm ?
              "OPTIONS / F9  Установить    Круг / Esc  Отменить" :
              "X / Enter  Обновить    Треугольник / F5  Полный PKG    Квадрат / F2  Журнал    Круг / Esc  Назад");
        return;
    }
    if(state.keyboard){
        label(116,997,1800,0,WHITE,"Enter  Открыть   /   Esc  Назад   /   F3/F4  USB   /   F2  Журнал   /   F5  Обновить");
        return;
    }
    line(122,y-10,142,y+10,2,ICE);
    line(122,y+10,142,y-10,2,ICE);
    label(159,y+9,440,0,WHITE,(state.menu_index <= PHONE) ? "Открыть" :
          (state.menu_index == ARCHIVE || state.menu_index == IMPORT_USB) && state.backup_slot_count ? "Копировать" : "Обновить");
    line(401,y-13,387,y+11,2,AQUA);
    line(387,y+11,415,y+11,2,AQUA);
    line(415,y+11,401,y-13,2,AQUA);
    label(432,y+9,683,0,WHITE,"Обновить");
    uint32_t pink = 0xffffbce9;
    box(727,y-12,26,3,pink,256);
    box(727,y+10,26,3,pink,256);
    box(727,y-12,3,25,pink,256);
    box(750,y-12,3,25,pink,256);
    label(772,y+9,1090,0,WHITE,"Журнал");
    ring(1680,y,16,3,0xffffa7a5);
    label(1710,y+9,1815,0,WHITE,"Назад");
}

static void format_bytes(char *out,size_t cap,uint64_t n);
static void draw_explorer(void) {
    Explorer *e=&explorer;
    char info[160];
    label(116,227,1370,2,WHITE,state.stock_browse?"Поиск штатной копии PS4":
          state.source_picker?"Источник данных":phone_active()?"Телефон MTP":"Диск PS4");
    snprintf(info,sizeof info,"Выбрано: %d",e->picked);
    if(!state.source_picker && !state.stock_browse) label(1450,221,1800,1,AQUA,info);
    label(119,281,1400,0,ICE,e->cwd);
    if(!phone_active() && !state.source_picker && !state.stock_browse && e->count && !e->items[e->row].dir)
        label(1420,281,1800,0,AQUA,"Вправо  На телефон");
    int top=e->row/9*9;
    if(!e->count) label(150,397,1770,1,ICE,phone_active() || e->incomplete?"Нет доступных элементов":"Папка пуста");
    for(int r=0;r<9 && top+r<e->count;r++){
        Item *it=&e->items[top+r];
        bool here=top+r==e->row, checked=!state.stock_browse && !phone_active() && marked(it->path);
        int y=310+r*62;
        uint32_t color=here ? INK : WHITE;
        box(116,y,1688,57,here ? WHITE : 0xff00133f,here ? 250:120);
        if(!state.stock_browse && !state.source_picker && !phone_active()){
            box(116,y,78,57,here && e->mark ? AQUA : INK,here && e->mark ? 256:76);
            box(141,y+15,28,28,color,256);
            box(144,y+18,22,22,here ? (e->mark ? AQUA : WHITE) : INK,256);
            if(checked){
                line(147,y+28,153,y+34,2,here ? INK:AQUA);
                line(153,y+34,164,y+22,2,here ? INK:AQUA);
            }
        }
        if(it->dir){
            box(218,y+18,36,24,color,256);
            box(218,y+13,16,6,color,256);
        } else {
            box(224,y+13,24,31,color,256);
            box(228,y+17,16,23,here ? WHITE : INK,256);
        }
        label(285,y+39,1510,1,color,strrchr(it->path,'/')+1);
        char detail[64];
        if(!phone_active() && it->error)snprintf(detail,sizeof detail,"%s (%d)",error_name(it->error),it->error);
        else if(!state.stock_browse && here && e->mark)strcpy(detail,checked?"Убрать":"Добавить");
        else if(it->dir || phone_active())strcpy(detail,it->dir?"Папка":"Файл");
        else format_bytes(detail,sizeof detail,it->size);
        label(1540,y+37,1790,0,color,detail);
    }
    snprintf(info,sizeof info,"%d / %d",e->count ? e->row+1 : 0,e->count);
    label(1620,913,1800,0,ICE,info);
    if(phone_active()){
        label(116,913,1610,0,AQUA,e->message);
        if(phone_sending()){
            label(116,997,1800,0,WHITE,state.keyboard?"Enter  Папка    /    F9  Отправить сюда    /    Esc  Назад    /    F5  Выход":"X  Папка    /    OPTIONS  Отправить сюда    /    Круг  Назад    /    Треугольник  Выход");
            return;
        }
        label(116,997,1800,0,WHITE,state.keyboard?"Enter  Открыть или импортировать    /    Esc  Назад    /    F5  Отключить":"X  Открыть или импортировать    /    Круг  Назад    /    Треугольник  Отключить");
        return;
    }
    if(state.stock_browse){
        label(116,913,1610,0,AQUA,e->message[0]?e->message:
              "Откройте каталог копии или выберите любой archive*.dat");
        label(116,997,1800,0,WHITE,state.keyboard?
              "Enter  Открыть / Выбрать .dat    F9  Выбрать папку    Esc  Назад    F5  Выход":
              "X  Открыть / Выбрать .dat    OPTIONS  Выбрать папку    Круг  Назад    △  Выход");
        return;
    }
    if(state.source_picker){
        label(116,913,1610,0,AQUA, e->message[0] && (strcmp(e->cwd,"/") || strstr(e->message,"Открытие"))?e->message:
            !strcmp(e->cwd,"/")?"В корне подтверждение вернёт источник /user":"Откройте папку user. Выбор сбросит отметки категорий");
        label(116,997,1800,0,WHITE,state.keyboard?"Enter  Открыть   /   F9  Выбрать текущую папку   /   F5  Отмена":"X  Открыть   /   OPTIONS  Выбрать текущую папку   /   Треугольник  Отмена");
        return;
    }
    label(116,913,1610,0,AQUA,e->message[0] ? e->message : e->hint ? e->hint :
          e->count && !e->items[e->row].dir && !e->mark ? "Вправо  Отправить файл на телефон MTP   /   Влево + X  В копию" : state.keyboard ? "Enter  Открыть   /   Пробел  Отметить   /   Esc  Назад" :
          e->mark ? "X  Отметить   /   Вправо  Открыть папку" : "X  Открыть   /   Влево + X  Добавить или убрать");
    if(!strcmp(e->cwd,"/")){
        label(116,997,1800,0,WHITE,state.keyboard?"F4  Обновить   /   F2  Телефон MTP    /    Enter  Открыть    /    Esc  Назад":"R1  Обновить   /   Квадрат  Телефон MTP    /    X  Открыть    /    Круг  Назад");
        return;
    }
    box(116,936,1688,1,ICE,112);
    label(116,997,1800,0,WHITE,state.keyboard ? "F4  Обновить   /   Ctrl+A  Все    /    F5  Готово    /    F9  Просмотр выбранного    /    Esc  Назад" : "R1  Обновить   /   Квадрат  Все   /   Круг  Назад   /   Треугольник  Готово   /   OPTIONS  Просмотр");
}

static void format_bytes(char *out,size_t cap,uint64_t n){
    if(n>=1073741824ULL) snprintf(out,cap,"%.2f ГБ",n/1073741824.);
    else if(n>=1048576ULL) snprintf(out,cap,"%.1f МБ",n/1048576.);
    else if(n>=1024) snprintf(out,cap,"%.1f КБ",n/1024.);
    else snprintf(out,cap,"%llu Б",(unsigned long long)n);
}

#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_ASSERT(x) ((void)0)
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>
#include <sys/stat.h>

#define EDGE 52
typedef struct { char id[10],root[256]; bool loaded; uint32_t pixels[EDGE*EDGE]; } Thumb;
static Thumb covers[24];
static unsigned victim;
static bool load_cover(Thumb *t,const char *root){
    char file[512];
    if(*root) snprintf(file,sizeof file,"%s/user/appmeta/%s/icon0.png",root,t->id);
    else snprintf(file,sizeof file,"%s/appmeta/%s/icon0.png",user_source(),t->id);
    struct stat st;
    if(readable_info(file,&st) || !S_ISREG(st.st_mode) || st.st_size<33 || st.st_size>2097152) return false;
    FILE *f=fopen(file,"rb");
    if(!f) return false;
    int len=(int)st.st_size,w,h,c;
    unsigned char *buf=malloc(len);
    bool ok=buf && fread(buf,1,len,f)==(size_t)len;
    fclose(f);
    unsigned char *rgba=NULL;
    if(ok && stbi_info_from_memory(buf,len,&w,&h,&c) && w>0 && h>0 && w<=1024 && h<=1024)
        rgba=stbi_load_from_memory(buf,len,&w,&h,&c,4);
    free(buf);
    if(!rgba) return false;
    for(int y=0;y<EDGE;y++) for(int x=0;x<EDGE;x++){
        unsigned char *p=rgba+4*((y*h/EDGE)*w+x*w/EDGE);
        t->pixels[y*EDGE+x]=mix(INK,((unsigned)p[0]<<16)|(p[1]<<8)|p[2],p[3]+(p[3]==255));
    }
    stbi_image_free(rgba);
    return true;
}
static void cover(int x,int y,const char *key,const char *root){
    const char *id=NULL;
    for(const char *p=key;p && *p;){
        size_t n=strcspn(p,"/");
        if(n==9 && strspn(p,"ABCDEFGHIJKLMNOPQRSTUVWXYZ")==4 && strspn(p+4,"0123456789")==5){id=p;break;}
        p=p[n]?p+n+1:NULL;
    }
    const char *cache_key=*root?root:user_source();
    Thumb *t=NULL;
    if(id){
        for(int i=0;i<24;i++) if(!strncmp(covers[i].id,id,9) && !strcmp(covers[i].root,cache_key)){t=&covers[i];break;}
        if(!t){
            t=&covers[victim++%24];
            memcpy(t->id,id,9); t->id[9]=0;
            snprintf(t->root,sizeof t->root,"%s",cache_key);
            t->loaded=load_cover(t,root) || (*root && load_cover(t,""));
        }
    }
    if(t && t->loaded){
        for(int j=0;j<EDGE;j++) memcpy(&screen[y+j][x],t->pixels+j*EDGE,EDGE*sizeof(uint32_t));
    }else{
        box(x,y,EDGE,EDGE,0xff1054a7,256);
        box(x+10,y+16,31,23,ICE,256);
        box(x+10,y+12,14,6,ICE,256);
    }
}
static void draw_preview(void){
    char buf[256],sz[48];
    format_bytes(sz,sizeof sz,view.bytes);
    label(116,234,1200,2,WHITE,state.archived?"Предпросмотр архива":"Файлы будущей копии");
    snprintf(buf,sizeof buf,"%u файлов   /   %s",view.total,sz);
    label(1200,232,1800,1,AQUA,buf);
    int start=(state.cursor/8)*8;
    for(int i=start;i<view.count && i<start+8;i++){
        int y=267+(i-start)*72;
        bool on=i==state.cursor;
        ViewFile *f=&view.rows[i];
        box(116,y,1688,68,on?WHITE:0xff00133f,on?254:140);
        cover(133,y+8,f->path,view.root);
        const char *name=strrchr(f->path,'/');
        label(209,y+44,1470,0,on?INK:WHITE,f->path);
        format_bytes(sz,sizeof sz,f->bytes);
        label(1510,y+44,1780,0,on?INK:ICE,sz);
        if(on) label(116,879,1070,0,WHITE,name?name+1:f->path);
    }
    snprintf(buf,sizeof buf,"Страница %d / %d",view.count?start/8+1:0,(view.count+7)/8);
    label(1430,879,1800,0,ICE,buf);
    const char *hint=state.archived?"Перенос архива не применяет данные к системе":"Пути внутри архива. Вправо и влево меняют страницу";
    if(view.total>(unsigned)view.count) hint="Список сокращён. Итоговый размер учитывает все файлы";
    if(state.archived && state.preview_ok && state.menu_index==IMPORT_USB){
        snprintf(buf,sizeof buf,"Файлы на PS4: %u совпадают, %u отличаются, %u отсутствуют, %u не проверено. Это не сравнение архивов.",
                 view.duplicate,view.conflict,view.missing,view.unknown);
        hint=buf;
    }
    if(state.archived && view.legacy) hint="Архив V2 без исходной SHA-256. Полнота данных неизвестна";
    if(!state.preview_ok) hint="Сбой проверки архива. Перенос недоступен";
    if(state.archived && state.preview_ok && view.offer!=OFFER_NONE){
        label(116,926,1790,0,state.failed?0xffffda9f:AQUA,state.status);
        if(view.offer==OFFER_FOLDER)
            snprintf(buf,sizeof buf,"OPTIONS / F9  Перенести в %s     Круг / Esc  Отмена",
                     local_archive(!state.secondary_archive));
        else
            snprintf(buf,sizeof buf,"OPTIONS / F9  Сохранить под другим номером     Круг / Esc  Оставить как есть");
        label(116,997,1790,0,WHITE,buf);
        return;
    }
    if(state.transfer_confirm){
        label(116,926,1790,0,0xffffda9f,state.status);
        snprintf(buf,sizeof buf,"Диск может заполниться. OPTIONS / F9  Продолжить в %s     Круг / Esc  Отмена",
                 state.menu_index==IMPORT_USB?local_archive(state.secondary_archive):state.usb_path);
        label(116,997,1790,0,WHITE,buf);
        return;
    }
    label(116,926,1790,0,AQUA,hint);
    const char *action="К сводке";
    char destination[160];
    if(state.archived){
        snprintf(destination,sizeof destination,"Копировать в %s",state.menu_index==IMPORT_USB?
                 local_archive(state.secondary_archive):state.usb_path);
        action=state.usb_path[0]?destination:"Закрыть";
    }
    snprintf(buf,sizeof buf,"%s  %s     /     Вверх и вниз  Выбор     /     Влево и вправо  Страницы     /     %s  Назад",
             state.keyboard?"Enter":"X",state.preview_ok?action:"Закрыть",state.keyboard?"Esc":"Круг");
    label(116,997,1790,0,WHITE,buf);
}

static void draw_stock_preview(void){
    char buf[256],sz[48];
    format_bytes(sz,sizeof sz,state.stock.bytes);
    label(116,225,1200,2,WHITE,"Штатная копия PS4: части .dat");
    if(state.stock.header==STOCK_CAF)
        snprintf(buf,sizeof buf,"%u частей / %s / SCECAF v1 / сегментов %llu",state.stock.parts,sz,
                 (unsigned long long)state.stock.segments);
    else snprintf(buf,sizeof buf,"%u частей / %s / %s",state.stock.parts,sz,
                  state.stock.header==STOCK_NO_START?"Нет archive.dat":state.stock.header==STOCK_SHORT?
                  "Заголовок короче 48 байт":state.stock.header==STOCK_UNKNOWN?
                  "Неизвестный формат или версия":"Ошибка заголовка SCECAF");
    label(116,278,1790,1,AQUA,buf);
    label(116,327,1790,0,ICE,state.stock.folder);
    int start=state.cursor/7*7;
    for(int i=start;i<view.count && i<start+7;i++){
        ViewFile *f=&view.rows[i];
        int y=374+(i-start)*69;
        bool on=i==state.cursor;
        box(116,y,1688,63,on?WHITE:0xff00133f,on?254:140);
        label(157,y+42,1450,1,on?INK:WHITE,f->path);
        format_bytes(sz,sizeof sz,f->bytes);
        label(1510,y+42,1780,0,on?INK:ICE,sz);
    }
    if(state.busy){
        double fraction=state.bytes_total?(double)state.bytes_done/state.bytes_total:0;
        snprintf(buf,sizeof buf,"%s    %.1f%%     %.1f / %.1f МБ",state.current_item,fraction*100,
                 state.bytes_done/1048576.0,state.bytes_total/1048576.0);
        label(116,884,1790,0,WHITE,buf);
        box(116,912,1688,10,INK,220);
        box(116,912,(int)(1688*fraction),10,AQUA,256);
        label(116,997,1790,0,WHITE,"Круг / Esc  Отменить чтение");
        return;
    }
    snprintf(buf,sizeof buf,"Страница %d/%d    Показано %d из %u",
             view.count?start/7+1:0,(view.count+6)/7,view.count,view.total);
    label(116,879,1790,0,ICE,state.status[0]?state.status:buf);
    bool warn=true;
    if(state.stock.digest[0]){
        snprintf(buf,sizeof buf,"%s",state.stock.digest);
        warn=false;
    }else if(state.stock.missing || state.stock.unreadable){
        snprintf(buf,sizeof buf,"Пропусков %u, ошибок чтения %u. Первая проблема: %s",
                 state.stock.missing,state.stock.unreadable,
                 state.stock.missing?"нет части":state.stock.issue);
        if(state.stock.missing)snprintf(buf+strlen(buf),sizeof buf-strlen(buf)," %04u",state.stock.first_missing);
    }else if(state.stock.header==STOCK_CAF && state.stock.declared!=state.stock.bytes){
        snprintf(buf,sizeof buf,"Размеры не совпадают. Заголовок %llu Б, найдено %llu Б",
                 (unsigned long long)state.stock.declared,(unsigned long long)state.stock.bytes);
    }else{
        snprintf(buf,sizeof buf,"Чтение и SHA-256 без извлечения файлов. Восстановление не выполняется");
        warn=false;
    }
    label(116,925,1790,0,warn?0xffffce87:AQUA,buf);
    label(116,997,1790,0,WHITE,"X / Enter  Читать всё    Квадрат / F2  Читать часть    OPTIONS / F9  Обновить    Круг / Esc  Назад");
}

static void draw_categories(void) {
    static const char *names[CATEGORY_COUNT]={
        "Игры и приложения","Сохранённые данные","Снимки и видеоклипы","Настройки",
        "Дополнения (DLC)","Трофеи","Базы приложений","Темы","Проводник (свои файлы)"
    };
    static const char *details[CATEGORY_COUNT]={
        "Игры, обновления и описания","Сохранения и их метаданные","Материалы галереи PS4",
        "Системные настройки и настройки профилей","Дополнения и их метаданные",
        "Доступные папки trophy","Справочные копии баз данных","Пакеты тем и файлы активной темы","Выбор через проводник"
    };
    bool review=state.reviewing;
    unsigned count=0;
    char buf[192],size[48];
    if(state.import_picker && state.ftp_view){
        label(116,242,1790,2,WHITE,"FTP    /    127.0.0.1:2121");
        label(116,302,1790,0,AQUA,ftp_listing.details?"/data/PS4IMPORT/    Подробный список LIST":"/data/PS4IMPORT/    Имена файлов и папок");
        int start=state.ftp_row/7*7;
        if(!ftp_listing.count)label(116,420,1780,1,WHITE,ftp_listing.partial?"Нет строк для отображения":"Сервер вернул пустой список");
        for(int i=start;i<ftp_listing.count && i<start+7;i++){
            int y=342+(i-start)*69;bool focus=i==state.ftp_row;
            box(116,y,1688,63,focus?WHITE:INK,focus?255:145);
            label(145,y+43,1780,0,focus?INK:WHITE,ftp_listing.rows[i]);
        }
        snprintf(buf,sizeof buf,"%d / %d%s    Копия файла в /data/PS4IMPORT/FTP_XXXX/",ftp_listing.count?state.ftp_row+1:0,ftp_listing.count,ftp_listing.partial?"   Список неполный":"");
        label(116,891,1790,0,ICE,state.status[0]?state.status:buf);
        label(116,997,1790,0,WHITE,state.keyboard?"Enter  Копировать   /   Вправо  Папка   /   F2  Обновить   /   Esc  Назад":"X  Копировать   /   Вправо  Папка   /   Квадрат  Обновить   /   Круг  Назад");
        return;
    }
    if(state.import_picker){
        label(116,242,1790,2,WHITE,"Импорт с диска PS4");
        label(116,302,1790,0,AQUA,"/data/PS4IMPORT/ или USB/PS4IMPORT/    Выберите источник");
        if(!imports.count){
            label(116,420,1780,1,WHITE,imports.error?"Нет доступа к папке импорта":"Данные для импорта не найдены");
            label(116,510,1780,0,ICE,"При EACCES: данные на USB/PS4IMPORT/user/ или выберите папку вправо");
            label(116,575,1780,1,AQUA,"/data/PS4IMPORT/user/home/<ID>/savedata/");
            label(116,676,1780,0,ICE,"Другие папки внутри user    app   patch   appmeta   addcont   av_contents");
            if(imports.error){
                snprintf(buf,sizeof buf,"%s (%d)",error_name(imports.error),imports.error);
                label(116,765,1790,0,WHITE,buf);
            }
        }
        int start=state.import_row/7*7;
        for(int i=start;i<imports.count && i<start+7;i++){
            int y=342+(i-start)*69;bool focus=i==state.import_row;
            box(116,y,1688,63,focus?WHITE:INK,focus?255:145);
            label(145,y+43,1780,1,focus?INK:WHITE,imports.paths[i]);
        }
        label(116,891,1790,0,ICE,state.status[0]?state.status:imports.partial?"Поиск неполный. Вправо для ручного выбора":"Оригиналы останутся на месте. Копирование начнётся после предпросмотра");
        label(116,997,1790,0,WHITE,state.keyboard?"Enter  Выбрать   /   F2  FTP   /   F4  Обновить   /   Вправо  Папка   /   Esc  Назад":"X  Выбрать   /   Квадрат  FTP   /   R1  Обновить   /   Вправо  Папка   /   Круг  Назад");
        return;
    }
    if(state.picking){
        int n=state.item_rows, start=(state.row/8)*8;
        label(116,242,1350,2,WHITE,names[state.category]);
        if(n<0){label(116,410,1780,1,AQUA,"Поиск данных...");return;}
        snprintf(buf,sizeof buf,"Отмечено  %d / %d",item_total(),n);
        label(1390,238,1800,1,AQUA,buf);
        if(!n){
            label(116,410,1780,1,WHITE,"Нет доступных данных в этой категории");
            label(116,477,1780,0,ICE,source_report());
            if(source_missing()){
                label(116,553,1780,0,AQUA,"Вправо  Выбрать доступную папку с app, home или addcont");
                label(116,618,1780,0,ICE,"X  Проводник     /     В корне нажмите Квадрат или F2 для телефона MTP");
                label(116,683,1780,0,ICE,"Импорт с телефона сохраняется в /data/PS4IMPORT");
            }else for(int j=0;j<4;j++) label(116,553+j*58,1780,0,AQUA,scan_message(j));
        }
        for(int i=start;i<n && i<start+8;i++){
            int y=281+(i-start)*76;
            bool focus=i==state.row;
            uint32_t ink=focus?INK:WHITE;
            box(116,y,1688,71,focus?WHITE:0xff00133f,focus?252:135);
            if(!item_info_only(i)) box(146,y+20,30,30,ink,256);
            if(!item_info_only(i)) box(149,y+23,24,24,focus?WHITE:INK,256);
            if(item_marked(i)){
                line(152,y+35,158,y+41,2,focus?INK:AQUA);
                line(158,y+41,170,y+28,2,focus?INK:AQUA);
            }
            const char *key=item_key(i),*title=item_title(i);
            bool patch=state.category==GAMES && !strncmp(key,"patch/",6);
            const char *id=patch?key+6:key;
            cover(201,y+9,key,"");
            label(274,y+46,1000,1,ink,*title?title:id);
            snprintf(buf,sizeof buf,"%s%s",item_info_only(i)?"Только описание  ":patch?"Обновление  ":state.category==GAMES?"Игра  ":"",id);
            if(*title || item_info_only(i) || state.category==GAMES) label(1030,y+44,1780,0,focus?INK:ICE,buf);
        }
        if(n){
            snprintf(buf,sizeof buf,"Страница %d / %d",start/8+1,(n+7)/8);
            label(116,924,600,0,ICE,buf);
        }
        label(630,924,1790,0,0xffffda9f,state.status[0]?state.status:n && item_partial()?(*scan_message(0)?scan_message(0):"Список неполный"):"");
        if(!n){
            label(116,835,1780,0,ICE,"Вправо  /  Выбрать доступную папку с данными. Это не меняет права доступа.");
            label(116,997,1800,0,WHITE,state.keyboard?"Enter  Проводник    /    Вправо  Источник    /    F5  Повторить    /    Esc  Назад":"X  Проводник    /    Вправо  Источник    /    Треугольник  Повторить    /    Круг  Назад");return;
        }
        label(116,997,1800,0,WHITE,state.keyboard?
              "Enter  Отметить    /    F2  Все или снять    /    Вправо  Источник    /    F9  Применить    /    Esc  Отмена":
              "X  Отметить    /    Квадрат  Все или снять    /    Вправо  Источник    /    OPTIONS  Применить    /    Круг  Отмена");
        return;
    }
    label(116,242,1790,2,WHITE,review ? "Предпросмотр копии" : "Создать резервную копию");
    for(int i=0;i<CATEGORY_COUNT;i++){
        int y=285+i*58;
        bool on=(state.mask&CATEGORY(i))!=0;
        bool missing=state.unavailable&CATEGORY(i);
        bool focus=state.category==i;
        if(on) count++;
        uint32_t ink=focus?INK:WHITE;
        box(116,y,1040,54,focus?WHITE:0xff00133f,focus?252:125);
        box(146,y+17,30,30,ink,256);
        box(149,y+20,24,24,focus?WHITE:INK,256);
        if(on){
            line(152,y+32,158,y+38,2,focus?INK:AQUA);
            line(158,y+38,170,y+25,2,focus?INK:AQUA);
        }
        label(209,y+39,856,1,ink,names[i]);
        buf[0]=0;
        if(review && on){
            if(state.calculating && i>=state.category) snprintf(buf,sizeof buf,"...");
            else if(missing) snprintf(buf,sizeof buf,"Нет данных");
            else if(state.partial_mask&CATEGORY(i)){
                format_bytes(size,sizeof size,state.sizes[i]);
                snprintf(buf,sizeof buf,"Часть   %s",size);
            }
            else {
                format_bytes(size,sizeof size,state.sizes[i]);
                snprintf(buf,sizeof buf,"%u шт.   %s",state.files[i],size);
            }
        } else if(!review && i==EXTRA) snprintf(buf,sizeof buf,"Путей: %d",explorer.picked);
        else if(!review && filter_count(i)) snprintf(buf,sizeof buf,"Выбор: %d",filter_count(i));
        label(858,y+38,1140,0,focus?INK:(missing && review?0xffffcf87:ICE),buf);
    }
    box(1200,285,604,547,0xff00133f,160);
    label(1240,353,1780,1,WHITE,review?"Итого":"Состав копии");
    snprintf(buf,sizeof buf,"Категорий выбрано: %u",count);
    label(1240,413,1780,0,ICE,buf);
    if(review) {
        format_bytes(size,sizeof size,state.sum);
        label(1240,491,1770,2,AQUA,state.calculating?"Подсчёт...":size);
    } else {
        label(1240,478,1770,0,AQUA,state.category<CATEGORY_COUNT?details[state.category]:"Проверить размер и доступность");
        if(state.category<CATEGORY_COUNT) label(1240,520,1780,0,ICE,state.category==EXTRA?"X / Enter   Проводник":state.keyboard?"Enter   Открыть список":"X   Открыть список");
    }
    box(1240,561,520,1,ICE,85);
    label(1240,616,1770,0,ICE,state.usb_backup?"Прямой экспорт на USB":"Локальный диск");
    label(1240,669,1770,1,WHITE,state.backup_store[0]?state.backup_store:BACKUP_DIR);
    format_bytes(size,sizeof size,state.disk_free_bytes);
    snprintf(buf,sizeof buf,"Свободно: %s",review ? (state.review_space_unknown?"нет данных":size) : (state.disk_free_bytes?size:"нет данных"));
    label(1240,726,1770,0,ICE,buf);
    label(1240,786,1780,0,ICE,review?"Размер указан без запаса 1 ГБ":user_source());
    if(!review)label(1240,818,1780,0,AQUA,state.keyboard?"F3   Проводник      F4   Импорт":"L1   Проводник      R1   Импорт");
    bool active=state.category==CATEGORY_COUNT;
    box(116,849,1040,64,active?WHITE:INK,active?254:210);
    const char *next=!review?"Далее":state.calculating?"Проверка...":
        !(state.mask & ~state.unavailable)?"Открыть проводник":state.unavailable?"Убрать недоступные категории":"Создать копию";
    label(158,892,1120,1,active?INK:WHITE,next);
    if(state.status[0]) label(1190,889,1805,0,0xffffda9f,state.status);
    box(116,936,1688,1,ICE,112);
    const char *help=state.keyboard ?
        "Enter  Открыть    /    F2  Все или снять    /    F5  Быстрая    /    Влево  Отметка    /    F9  Далее    /    Esc  Назад":
        "X  Открыть    /    Квадрат  Все или снять    /    Треугольник  Быстрая    /    Влево  Отметка    /    OPTIONS  Далее    /    Круг  Назад";
    if(review) help=state.keyboard?"Вправо  Файлы    /    Enter  Продолжить    /    Esc  Изменить выбор":"Вправо  Файлы    /    X  Продолжить    /    Круг  Изменить выбор";
    label(116,997,1800,0,WHITE,state.calculating?"Идёт проверка выбранных данных":help);
}

static void draw_archive_browser(void){
    const ArchiveBrowser *b=&archive_browser;
    char text[1200],size[48];
    label(116,226,1040,2,WHITE,"Содержимое копии");
    label(1060,222,1800,0,AQUA,view.legacy?
          "Только чтение    /    V2 без эталона SHA-256":
          "Только чтение    /    V3 проверена по SHA-256");
    snprintf(text,sizeof text,"%s  /  %s",restore.names[restore.slot],b->prefix);
    label(116,277,1800,0,ICE,text);
    if(b->detail){
        const ViewFile *f=&view.rows[b->entries[b->cursor].first];
        box(116,315,1688,510,0xff00133f,165);
        label(168,396,1760,1,WHITE,strrchr(f->path,'/')?strrchr(f->path,'/')+1:f->path);
        format_bytes(size,sizeof size,f->bytes);
        snprintf(text,sizeof text,"%s    /    %llu байт",size,(unsigned long long)f->bytes);
        label(168,476,1760,0,ICE,text);
        label(168,578,1760,0,AQUA,"SHA-256 файла");
        char digest[65];
        for(int i=0;i<32;i++)snprintf(digest+i*2,3,"%02x",(unsigned)f->hash[i]);
        label(168,710,1770,1,WHITE,digest+32);
        digest[32]=0;
        label(168,654,1770,1,WHITE,digest);
    }else{
        int start=b->cursor/9*9;
        for(int i=start;i<b->count && i<start+9;i++){
            const ArchiveEntry *e=&b->entries[i];
            int y=305+(i-start)*58;
            bool here=i==b->cursor;
            uint32_t ink=here?INK:WHITE;
            box(116,y,1688,54,here?WHITE:0xff00133f,here?250:125);
            if(e->folder){
                box(146,y+17,36,24,here?INK:AQUA,256);
                box(146,y+12,16,6,here?INK:AQUA,256);
                snprintf(text,sizeof text,"Файлов: %d",e->files);
                label(1280,y+35,1510,0,here?INK:ICE,text);
            }else{
                box(152,y+12,24,30,ink,256);
                box(156,y+16,16,22,here?WHITE:INK,256);
            }
            snprintf(text,sizeof text,"%.*s",(int)e->length,view.rows[e->first].path+strlen(b->prefix));
            label(215,y+38,1260,1,ink,text);
            format_bytes(size,sizeof size,e->bytes);
            label(1530,y+35,1790,0,here?INK:ICE,size);
        }
    }
    snprintf(text,sizeof text,"%d / %d",b->cursor+1,b->count);
    label(1560,891,1800,0,ICE,text);
    label(116,891,1510,0,ICE,"Запись и восстановление в этом режиме отключены.");
    box(116,936,1688,1,ICE,112);
    label(116,997,1800,0,WHITE,b->detail?"Круг / Esc   Назад":
          "X / Enter   Папка или свойства файла     L1 / R1 или F3 / F4   Страницы     Круг / Esc   Назад");
}

static void draw_restore(void){
    if(restore.page==R_BROWSE){draw_archive_browser();return;}
    Restore *r=&restore;
    char text[400];
    const char *help="Круг / Esc  Назад";
    const char *targets[]={"/data/PS4RESTORE","/user/PS4RESTORE","Исходные папки"};
    const char *labels[]={"Новый","Совпадает","Сохранить обе","Только отдельно","Недоступен"};
    label(116,230,1360,2,WHITE,"Восстановить копию");
    if(r->page==R_SLOTS){
        snprintf(text,sizeof text,"Источник    %s",r->source<2?local_archive(r->source==1):r->usb);
        label(116,294,1790,0,AQUA,text);
        int start=r->slot/8*8;
        box(116,326,720,510,0xff00133f,165);
        if(!r->slots)label(152,437,815,1,ICE,"Нет доступных копий");
        for(int i=start;i<r->slots && i<start+8;i++){
            int y=334+(i-start)*62;
            bool here=i==r->slot;
            if(here)box(126,y,700,58,WHITE,245);
            label(165,y+41,800,1,here?INK:WHITE,r->names[i]);
        }
        label(905,368,1790,0,ICE,"Куда восстановить    L1 / R1   или   F3 / F4");
        label(905,436,1790,1,WHITE,targets[r->target]);
        if(r->target==R_ORIGINAL){
            label(905,509,1795,0,AQUA,"Сохранения существующих профилей,");
            label(905,552,1795,0,AQUA,"медиа и файлы из /data/PS4IMPORT.");
            label(905,619,1795,0,ICE,"Остальное доступно в отдельной папке.");
        }else{
            label(905,510,1795,0,AQUA,"Отдельная папка с именем копии.");
            label(905,566,1795,0,ICE,"Сохраняется структура файлов.");
        }
        label(905,709,1795,0,WHITE,"Существующие файлы останутся на месте.");
        label(905,767,1795,0,ICE,"Восстановление только из V3, без установки игр.");
        label(905,821,1795,0,AQUA,"Квадрат / F2   Просмотр без восстановления");
        if(r->slots){
            snprintf(text,sizeof text,"%d / %d",r->slot+1,r->slots);
            label(1525,225,1795,0,AQUA,text);
        }
        help="Влево / Вправо  Источник     X / Enter  Выбрать     Квадрат / F2  Просмотр     Треугольник / F5  Обновить     Круг / Esc  Назад";
    }else if(r->page==R_CHECK || r->page==R_WRITE){
        double ratio=state.bytes_total?(double)state.bytes_done/state.bytes_total:0;
        if(ratio>1)ratio=1;
        label(116,430,1800,1,WHITE,state.current_item);
        box(116,513,1688,15,INK,200);
        box(116,513,(int)(1688*ratio),15,AQUA,256);
        snprintf(text,sizeof text,"%.1f / %.1f МиБ",state.bytes_done/1048576.,state.bytes_total/1048576.);
        label(116,630,1780,1,ICE,text);
        help="Круг / Esc  Отменить     Не отключайте носитель";
    }else if(r->page==R_FILES){
        snprintf(text,sizeof text,"Выбрано %d из %d    /    %.2f МиБ    /    Совпало %d    /    Конфликтов %d    /    Недоступно %d",
                 r->chosen,r->count,r->bytes/1048576.,r->duplicates,r->conflicts,r->blocked);
        label(116,295,1790,0,AQUA,text);
        int start=r->cursor/7*7;
        for(int i=start;i<r->count && i<start+7;i++){
            RestoreFile *f=&r->files[i];
            int y=323+(i-start)*58;
            bool here=i==r->cursor;
            uint32_t c=here?INK:WHITE;
            box(116,y,1688,55,here?WHITE:0xff00133f,here?248:150);
            label(137,y+37,207,0,c,f->pick?"[X]":"[ ]");
            label(213,y+37,1375,0,c,view.rows[f->first].path);
            label(1400,y+37,1797,0,here?INK:AQUA,
                  f->status==R_CONFLICT && !f->pick?"Конфликт":labels[f->status]);
        }
        RestoreFile *f=&r->files[r->cursor];
        snprintf(text,sizeof text,"Файл %d / %d     %.2f МиБ     Частей %d",r->cursor+1,r->count,f->bytes/1048576.,f->parts);
        label(116,775,1800,0,ICE,text);
        label(116,823,1800,0,WHITE,f->status==R_LOCKED?"Выберите отдельную папку, чтобы извлечь этот файл.":f->target);
        help="X / Enter  Отметить     Квадрат / F2  Снять все или выбрать новые     OPTIONS / F9  Далее     Круг / Esc  Назад";
    }else if(r->page==R_CONFIRM){
        int both=0;
        for(int i=0;i<r->count;i++)if(r->files[i].pick && r->files[i].status==R_CONFLICT)both++;
        box(116,301,1688,530,0xff00133f,165);
        label(165,381,1750,1,WHITE,"Подтвердите восстановление");
        label(165,463,1750,0,ICE,view.root);
        label(165,518,1750,0,AQUA,r->base);
        snprintf(text,sizeof text,"Файлов %d   /   %.2f МиБ   /   Сохранить обе версии %d   /   Пропустить %d",
                 r->chosen,r->bytes/1048576.,both,r->count-r->chosen);
        label(165,593,1750,0,WHITE,text);
        label(165,665,1750,0,ICE,r->target==R_ORIGINAL?
              "Закройте игры. Файлы добавятся в исходные папки без перезаписи.":
              "Без перезаписи, регистрации игр или изменения системных баз.");
        label(165,747,1750,0,0xffffce87,r->unknown?"Свободное место неизвестно. Продолжить?":
              r->target==R_ORIGINAL?"Используйте только свою копию. Игры могут не увидеть добавленные файлы.":"Файлы будут извлечены в отдельную папку.");
        help="X / Enter  Восстановить     Круг / Esc  Изменить выбор";
    }else if(r->page==R_RESULT){
        label(116,395,1790,2,r->failed?0xffffce87:AQUA,r->failed?"Восстановление остановлено":"Файлы восстановлены");
        label(116,510,1780,0,WHITE,r->message);
        label(116,603,1780,0,ICE,r->base);
        label(116,716,1780,0,ICE,"Исходный архив и ранее существовавшие файлы сохранены.");
        help="X / Enter  К списку копий     Круг / Esc  Назад";
    }
    if(r->page==R_FILES || r->page==R_SLOTS)
        label(116,891,1800,0,r->failed?0xffffce87:ICE,r->message[0]?r->message:
              r->page==R_FILES?"При конфликте X оставит обе версии. Совпадающие файлы пропускаются.":"Файлы проверяются до начала записи.");
    box(116,936,1688,1,ICE,112);
    label(116,997,1800,0,WHITE,help);
}

static void compose(void) {
    memcpy(screen,backdrop,sizeof(screen));
    layers(143,102,AQUA);
    label(200,114,965,1,WHITE,"PS4 Custom Backup");
    label(542,112,800,0,ICE,"01.41");
    if (state.active_user_name[0]) label(1020,112,1430,0,ICE,state.active_user_name);
    bool connected = state.usb_path[0] != 0;
    dot(1517,103,7,connected ? 0xff5dffd7 : 0xffffcd83);
    label(1540,112,1810,0,WHITE,connected ? "USB подключён" : "USB не найден");
    if(restore.page!=R_CLOSED){ box(116,153,1688,1,ICE,112);draw_restore();return; }
    box(116,153,1688,1,ICE,112);
    if(state.stock_preview){ draw_stock_preview(); return; }
    if(state.preview){ draw_preview(); return; }
    if(explorer.open){ draw_explorer(); return; }
    if(state.result_open && (state.backup_result==BACKUP_NO_INPUT ||
                             state.backup_result==BACKUP_SELECT_SMALL ||
                             state.backup_result==BACKUP_CONFIRM_SPACE)){
        bool confirm=state.backup_result==BACKUP_CONFIRM_SPACE;
        bool empty=state.backup_result==BACKUP_NO_INPUT;
        box(116,298,1688,486,0xff00133f,165);
        label(175,420,1730,2,confirm ? 0xffffce87:AQUA,empty ?
            "Выберите данные для копии":"Свободное место неизвестно");
        label(176,510,1740,1,WHITE,state.status);
        label(176,604,1740,0,ICE,confirm ?
            "Свободное место неизвестно. Большой архив может заполнить диск." :
            "Откройте /data и отметьте файлы. Содержимое папки бэкапов исключено.");
        label(176,686,1740,0,ICE,confirm ?
            state.usb_backup?"Создать копию на USB? Проверьте свободное место сами.":
            "Создать копию в /data/PS4BACKUP/? Проверьте свободное место сами." :
            state.keyboard ? "Пробел  Отметить     /     F9  Копировать" : "Влево + X  Отметить     /     OPTIONS  Копировать");
        box(116,936,1688,1,ICE,112);
        label(116,997,1800,0,WHITE,confirm ?
            (state.keyboard ? "F9  Подтвердить      /      Esc  Отмена" : "OPTIONS  Подтвердить      /      Круг  Отмена") :
            (state.keyboard ? "Enter  Выбрать файлы      /      Esc  Назад      /      F2  Журнал" :
                              "X  Выбрать файлы      /      Круг  Назад      /      Квадрат  Журнал"));
        return;
    }
    if(state.result_open){
        box(116,298,1688,486,0xff00133f,165);
        label(175,420,1730,2,(state.failed || state.partial) ? 0xffffce87:AQUA,
              state.failed ? "Копия не создана":state.partial ? "Копия неполная":"Копия создана");
        label(176,524,1740,1,WHITE,state.status);
        label(176,634,1740,0,ICE,state.failed ?
              "Проверьте журнал. Выберите отдельный файл в проводнике." :
              state.partial ? "Не все файлы доступны. Подробности в журнале." : state.usb_backup?"Копия уже на USB. Проверьте её в меню С USB на PS4.":"Для переноса на флешку откройте С PS4 на USB.");
        label(176,711,1740,0,ICE,state.backup_store[0]?state.backup_store:BACKUP_DIR);
        box(116,936,1688,1,ICE,112);
        label(116,997,1790,0,WHITE,state.keyboard ? "Enter  Продолжить      /      Esc  Назад      /      F2  Журнал" : "X  Продолжить       /       Круг  Назад       /       Квадрат  Журнал");
        return;
    }
    if(state.choosing){ draw_categories(); return; }
    label(114,231,1790,2,WHITE,"Резервное копирование");
    menu();
    label(122,829,470,0,state.db_readable?AQUA:ICE,state.db_readable?"app.db: чтение есть":"app.db: нет чтения");
    label(491,829,875,0,state.system_readable?AQUA:ICE,state.system_readable?"/user: чтение есть":"/user: нет доступа");
    panel();
    if(state.update_downloading){ footer(); return; }
    if(state.menu_index==UPDATE && !state.status[0]) label(116,915,1788,0,AQUA,state.update_confirm?"OPTIONS / F9 - установить    Круг / Esc - отменить":"Проверяем версию, совместимость и SHA-256 перед установкой.");
    else if (state.pad_missing && !state.keyboard && !state.status[0]) label(116,915,1788,0,0xffffd6a0,"Используйте клавиатуру или DualShock 4");
    else if (state.status[0]) label(116,915,1788,0,state.failed ? 0xffffd6a0 : AQUA,state.status);
    else if (!state.busy && state.menu_index == CREATE) {
        char summary[160];
        snprintf(summary,sizeof summary,"В списке категорий   L1 / F3   Свои файлы     /     Добавлено путей: %d",explorer.picked);
        label(116,915,1788,0,AQUA,summary);
    }
    footer();
}

UiState *ui_get_state(void) { return &state; }

void ui_add_log(const char *line_text) {
    if (rows == LOG_ROWS) {
        memmove(history,history+1,(LOG_ROWS-1)*sizeof(history[0]));
        --rows;
    }
    snprintf(history[rows++],sizeof(history[0]),"%s",line_text);
}

void ui_set_progress(const char *task, const char *item, uint64_t done, uint64_t total) {
    (void)task;
    if (item) snprintf(state.current_item,sizeof(state.current_item),"%s",item);
    state.bytes_done = done;
    state.bytes_total = total;
    ui_render();
}

#ifndef UI_PREVIEW
static int video = -1;
static void *buffers[2];
static int current;
static int64_t frame;
static off_t physical;
static bool allocated;
#define ALIGNMENT (2u * 1024u * 1024u)
#define STRIDE ((sizeof(screen) + ALIGNMENT - 1) & ~(size_t)(ALIGNMENT - 1))

static bool present(void) {
    if (frame) {
        OrbisVideoOutFlipStatus status = {0};
        for (int i=0; i<250; ++i) {
            if (sceVideoOutGetFlipStatus(video,&status) < 0) return false;
            if (status.flipArg == frame) break;
            sceKernelUsleep(1000);
        }
        if (status.flipArg != frame) return false;
    }
    memcpy(buffers[current],screen,sizeof(screen));
    if (sceVideoOutSubmitFlip(video,current,ORBIS_VIDEO_OUT_FLIP_VSYNC,frame+1) < 0) return false;
    ++frame;
    current ^= 1;
    return true;
}

void ui_shutdown(void) {
    if (video >= 0) sceVideoOutClose(video);
    video = -1;
    if (buffers[0]) sceKernelMunmap(buffers[0],2*STRIDE);
    buffers[0] = buffers[1] = NULL;
    if (allocated) sceKernelReleaseDirectMemory(physical,2*STRIDE);
    allocated = false;
}

bool ui_init(void) {
    video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN,ORBIS_VIDEO_OUT_BUS_MAIN,0,NULL);
    if (video < 0) return false;
    if (sceKernelAllocateDirectMemory(0,sceKernelGetDirectMemorySize(),2*STRIDE,
                                      ALIGNMENT,3,&physical) < 0) goto fail;
    allocated = true;
    if (sceKernelMapDirectMemory(&buffers[0],2*STRIDE,0x33,0,physical,ALIGNMENT) < 0) goto fail;
    buffers[1] = (uint8_t *)buffers[0]+STRIDE;
    OrbisVideoOutBufferAttribute attr = {0};
    sceVideoOutSetBufferAttribute(&attr,0x80000000,ORBIS_VIDEO_OUT_TILING_MODE_LINEAR,
                                  ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9,WIDTH,HEIGHT,WIDTH);
    if (sceVideoOutRegisterBuffers(video,0,buffers,2,&attr) < 0) goto fail;
    background();
    compose();
    if (present()) return true;
fail:
    ui_shutdown();
    return false;
}
void ui_render(void) {
    if (video < 0) return;
    compose();
    if (!present()) ui_add_log("VideoOut: ошибка обновления кадра");
}
#endif
