#include "archive_browser.h"
#include "restore.h"
#include <orbis/Pad.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

ArchiveBrowser archive_browser;
#define B archive_browser

static int by_path(const void *a,const void *b){
    return strcmp(((const ViewFile*)a)->path,((const ViewFile*)b)->path);
}
static int folders_first(const void *a,const void *b){
    const ArchiveEntry *x=a,*y=b;
    if(x->folder!=y->folder)return x->folder?-1:1;
    return x->first-y->first;
}

// The trailing slash is part of every prefix. Adjacent names like game/
// and game2/ must never mix. Only paths in the snapshot can be followed.
static void list_level(int focus){
    size_t base=strlen(B.prefix);
    B.count=B.cursor=0;
    for(int i=0;i<view.count;){
        const char *path=view.rows[i].path;
        if(strncmp(path,B.prefix,base)){i++;continue;}
        const char *slash=strchr(path+base,'/');
        size_t end=slash?(size_t)(slash-path):strlen(path);
        ArchiveEntry *item=&B.entries[B.count++];
        *item=(ArchiveEntry){.first=i,.folder=slash!=NULL,.length=end-base};
        do {
            item->files++;
            item->bytes+=view.rows[i++].bytes;
        } while(slash && i<view.count && !strncmp(view.rows[i].path,path,end+1));
    }
    qsort(B.entries,B.count,sizeof B.entries[0],folders_first);
    for(int i=0;i<B.count;i++)if(B.entries[i].first<=focus &&
        focus<B.entries[i].first+B.entries[i].files)B.cursor=i;
}

bool archive_browser_open(StockProgress progress){
    Restore *r=&restore;
    if(r->page!=R_SLOTS || r->slot<0 || r->slot>=r->slots)return false;
    r->page=R_CHECK;
    r->count=r->chosen=r->written=0;
    r->bytes=0;
    B.prefix[0]=0;B.detail=false;B.count=B.cursor=0;
    r->message[0]=0;r->failed=false;
    errno=0;
    if(!archive_index(r->usb,r->names[r->slot],r->source==1,progress)){
        r->page=R_SLOTS;
        r->failed=errno!=ECANCELED;
        strcpy(r->message,!r->failed?"Просмотр отменён":
            view.total>VIEW_LIMIT?"Архив содержит больше 4096 файлов. Просмотр недоступен.":
            "Не удалось проверить архив. Проверьте носитель и SHA-256.");
        return false;
    }
    qsort(view.rows,view.count,sizeof view.rows[0],by_path);
    list_level(-1);
    r->page=R_BROWSE;
    return true;
}
void archive_browser_key(uint32_t key){
    if(restore.page!=R_BROWSE || !B.count)return;
    const ArchiveEntry *item=&B.entries[B.cursor];
    if(key&(ORBIS_PAD_BUTTON_CIRCLE|ORBIS_PAD_BUTTON_LEFT)){
        if(B.detail){B.detail=false;return;}
        if(!B.prefix[0]){restore.page=R_SLOTS;return;}
        B.prefix[strlen(B.prefix)-1]=0;
        char *end=strrchr(B.prefix,'/');
        if(end)end[1]=0;else B.prefix[0]=0;
        list_level(item->first);
    }else if(B.detail){
        if(key&ORBIS_PAD_BUTTON_CROSS)B.detail=false;
    }else if(key&(ORBIS_PAD_BUTTON_CROSS|ORBIS_PAD_BUTTON_RIGHT)){
        if(!item->folder){B.detail=true;return;}
        size_t len=strlen(B.prefix)+item->length+1;
        if(len>=sizeof B.prefix)return;
        memcpy(B.prefix,view.rows[item->first].path,len);
        B.prefix[len]=0;
        list_level(-1);
    }else if(key&ORBIS_PAD_BUTTON_UP)B.cursor=(B.cursor+B.count-1)%B.count;
    else if(key&ORBIS_PAD_BUTTON_DOWN)B.cursor=(B.cursor+1)%B.count;
    else if(key&ORBIS_PAD_BUTTON_L1)B.cursor=B.cursor>=9?B.cursor-9:0;
    else if(key&ORBIS_PAD_BUTTON_R1)B.cursor=B.cursor+9<B.count?B.cursor+9:B.count-1;
}
