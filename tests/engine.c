#include "backup_engine.h"
#include "explorer.h"
#include <orbis/Pad.h>
#include "fs_utils.h"
#include "ui_fb.h"
#include <errno.h>
#include <stdio.h>
#include <assert.h>
#include <string.h>
#include <sys/statfs.h>
#include <unistd.h>
#include <sys/stat.h>
void log_msg(const char *fmt, ...){}
void notify_ps4(const char *fmt, ...){}
void ui_set_progress(const char *a,const char*b,uint64_t d,uint64_t t){}
int unknown;
int __real_statfs(const char*,struct statfs*);
int __wrap_statfs(const char *p,struct statfs *s){
 if(unknown==2){s->f_bsize=4096;s->f_bavail=0;errno=0;return 0;}
 if(unknown){errno=EPERM;return -1;}return __real_statfs(p,s);
}
static void put(const char *path,const char *data){
 FILE*f=fopen(path,"wb");assert(f);fputs(data,f);fclose(f);
}
static uint64_t received;
static bool progress_dat(const char *name,uint64_t done,uint64_t total){
 assert(*name && done<=total && done>=received);received=done;return true;
}
static bool cancel_dat(const char *name,uint64_t done,uint64_t total){
 (void)name;(void)total;return done==0;
}
static void check_stock_reader(void){
 StockSummary s;
 assert(!mkdir("dat",0700));
 unsigned char header[192]="SCECAF";
 header[8]=header[16]=header[24]=1;
 header[32]=192;header[40]=200;
 put("dat/Archive0001.DAT","12345678");
 assert(stock_inspect("dat/Archive0001.DAT",&s) && s.missing==1 && !s.has_start);
 assert(!stock_read(&s,-1,NULL) && !s.digest[0]);
 FILE *fp=fopen("dat/ARCHIVE.DAT","wb");assert(fp);
 assert(fwrite(header,1,sizeof header,fp)==sizeof header);assert(!fclose(fp));
 assert(stock_inspect("dat/Archive0001.DAT",&s));
 assert(s.header==STOCK_CAF && s.declared==200 && s.segments==1 && s.bytes==200);
 assert(s.selected==1 && !strcmp(view.rows[1].path,"Archive0001.DAT"));
 assert(stock_read(&s,-1,progress_dat) && received==200);
 // Independent reference hashes of the test streams, calculated with Python hashlib.
 assert(!strcmp(s.digest,"1921a04c1659bcc4160aab39173e97b08a90ad3241ac7871e841c50471104a0a"));
 assert(stock_read(&s,1,NULL));
 assert(!strcmp(s.digest,"ef797c8118f02dfb649607dd5d3f8c7623048c9c063d532cc95c5ed7a898a64f"));
 assert(!stock_read(&s,-1,cancel_dat) && errno==ECANCELED && !s.digest[0]);
 assert(!unlink("dat/Archive0001.DAT"));
 assert(!stock_read(&s,-1,NULL) && !s.digest[0]);
 assert(stock_inspect(s.folder,&s) && s.declared>s.bytes && !stock_read(&s,-1,NULL));
 put("dat/archive_1.dat","12345678");
 assert(stock_inspect("dat",&s) && stock_read(&s,-1,NULL));
 put("dat/archive1.dat","ambiguous");
 assert(!stock_inspect("dat",&s) && errno==EEXIST);
 assert(!unlink("dat/archive1.dat"));
 put("dat/archive_1.dat","");
 assert(stock_inspect("dat",&s) && s.unreadable==1 && !stock_read(&s,-1,NULL));
 put("dat/ARCHIVE.DAT","unknown");
 assert(stock_inspect("dat",&s) && s.header==STOCK_SHORT && stock_read(&s,0,NULL));
 assert(!unlink("dat/archive_1.dat"));
 assert(!symlink("ARCHIVE.DAT","dat/archive0001.dat"));
 assert(stock_inspect("dat",&s) && s.unreadable==1 && !stock_read(&s,-1,NULL));
 puts("PASS: SCECAF descriptor, multipart and single-part SHA-256, cancellation, removed or missing tail, alias collision, short and empty parts");
}
int main(void){
 char root[256];assert(getcwd(root,sizeof root));assert(prepare_storage());
 char mounts[8][64];assert(!list_usb_mounts(mounts,8));
 assert(!mkdir("usb_mount3",0700) && !mkdir("usb_mount0",0700));
 assert(list_usb_mounts(mounts,8)==2 && !strcmp(mounts[0],"usb_mount0") && !strcmp(mounts[1],"usb_mount3"));
 char first[64];assert(find_usb_mount(first,sizeof first) && !strcmp(first,mounts[0]));
 assert(!probe_write(root));
 assert(!open_folder("missing") && errno==ENOENT);
 assert(!symlink(".","shortcut") && !open_folder("shortcut"));unlink("shortcut");
 char base[512];snprintf(base,sizeof base,"%s/disk",root);
 assert(!mkdir("disk",0700));
 browse(base);assert(explorer.open && !explorer.count && !explorer.incomplete);
 put("disk/файл","123456");
 browse_key(ORBIS_PAD_BUTTON_R1);assert(explorer.count==1 && explorer.items[0].size==6);
 assert(!mkdir("disk/sub",0700));assert(!symlink("sub","disk/link"));
 browse_key(ORBIS_PAD_BUTTON_R1);
 assert(explorer.count==2 && explorer.row==1 && explorer.items[0].dir);
 browse_key(ORBIS_PAD_BUTTON_UP);browse_key(ORBIS_PAD_BUTTON_CROSS);
 assert(!explorer.count && strstr(explorer.cwd,"/sub"));
 browse_key(ORBIS_PAD_BUTTON_CIRCLE);assert(explorer.row==0 && explorer.count==2);
 assert(!rmdir("disk/sub"));browse_key(ORBIS_PAD_BUTTON_CROSS);
 assert(!strcmp(explorer.cwd,base) && strstr(explorer.message,"ENOENT"));
 browse_key(ORBIS_PAD_BUTTON_R1);assert(explorer.count==1 && !explorer.items[0].dir);
 puts("PASS: empty folder, single file, refresh, UTF-8, symlink, parent, vanished folder");
 BackupOptions o=backup_options(CATEGORY(GAMES));
 assert(!mkdir_p("user/appmeta/CUSA00123",0700));put("user/appmeta/CUSA00123/icon0.png","meta");
 assert(choose_source(root));assert(list_items(GAMES)==1);
 assert(item_info_only(0));assert(backup_create(BACKUP_DIR,&o)<0);
 assert(!mkdir_p("user/app/CUSA00123",0700));put("user/app/CUSA00123/app.pkg","abcdef");
 assert(list_items(GAMES)==1); assert(apply_items()==1);
 uint64_t bytes;unsigned files;assert(!category_size(GAMES,&bytes,&files) && bytes==10 && files==2);
 unknown=1;assert(backup_create(BACKUP_DIR,&o)==BACKUP_CONFIRM_SPACE);
 o.confirm_small=true;assert(!backup_create(BACKUP_DIR,&o));unknown=0;
 char slots[8][64],f[1024];assert(scan_backups(BACKUP_DIR,slots,8)==1);
 snprintf(f,sizeof f,"%s/%s/user/app/CUSA00123/app.pkg",BACKUP_DIR,slots[0]);
 // A same-name output is preserved even if a caller misses the collision.
 put("existing","keep");
 assert(copy_file_split_aware(f,"existing",false,NULL,0)<0 && get_file_size("existing")==4);
 assert(!mkdir("usb",0700));assert(view_archive("",slots[0],false,false));
 char msg[160];
 put(f,"ABCDEF");assert(!view_archive("",slots[0],false,false));
 assert(transfer_slot("usb",slots[0],false,false,false,msg)==TRANSFER_ERROR);
 assert(!unlink(f));assert(!view_archive("",slots[0],false,false));
 put(f,"abcdef");assert(view_archive("",slots[0],false,false));
 assert(transfer_slot("usb",slots[0],false,false,false,msg)==TRANSFER_DONE);
 assert(transfer_slot("usb",slots[0],false,false,false,msg)==TRANSFER_DUPLICATE);
 assert(view_archive("usb",slots[0],true,false));
 unknown=1;
 assert(transfer_slot("usb",slots[0],true,false,false,msg)==TRANSFER_DUPLICATE);
 put(f,"ABCDEF");
 assert(transfer_slot("usb",slots[0],true,false,false,msg)==TRANSFER_ERROR);
 FILE *check=fopen(f,"rb");assert(check && fgetc(check)=='A');fclose(check);
 put(f,"abcdef");
 assert(!mkdir(SECONDARY_ARCHIVE,0700));
 assert(view_archive("usb",slots[0],true,false));
 bool secondary=false;
 assert(!accept_transfer_offer(&secondary)); // a new review clears earlier offers
 if(geteuid()!=0){
   assert(!chmod(BACKUP_DIR,0000) && !chmod(SECONDARY_ARCHIVE,0000));
   assert(transfer_slot("usb",slots[0],true,false,false,msg)==TRANSFER_ERROR);
   assert(view.offer==OFFER_NONE && strstr(msg,"Обе папки"));
   assert(!chmod(SECONDARY_ARCHIVE,0700));
   assert(transfer_slot("usb",slots[0],true,false,false,msg)==TRANSFER_ERROR);
   assert(strstr(msg,"EACCES") && strstr(msg,BACKUP_DIR) && view.offer==OFFER_FOLDER);
   assert(!scan_backups(SECONDARY_ARCHIVE,(char[2][64]){{0}},2));
   assert(accept_transfer_offer(&secondary) && secondary && !accept_transfer_offer(&secondary));
   assert(transfer_slot("usb",slots[0],true,secondary,false,msg)==TRANSFER_CONFIRM);
   assert(!chmod(SECONDARY_ARCHIVE,0000) && !chmod(BACKUP_DIR,0700));
   assert(transfer_slot("usb",slots[0],true,secondary,true,msg)==TRANSFER_ERROR);
   assert(strstr(msg,"EACCES") && strstr(msg,SECONDARY_ARCHIVE) && view.offer==OFFER_NONE);
   assert(!chmod(SECONDARY_ARCHIVE,0700));
   puts("PASS: EACCES offers alternate once, both denied, space confirmation independent");
 }
 assert(view_archive("usb",slots[0],true,true));
 char alt[1024];snprintf(alt,sizeof alt,"%s/%s",SECONDARY_ARCHIVE,slots[0]);
 assert(transfer_slot("usb",slots[0],true,false,false,msg)==TRANSFER_ERROR);
 assert(transfer_slot("usb",slots[0],true,true,false,msg)==TRANSFER_CONFIRM && !path_exists(alt));
 unknown=2;
 assert(transfer_slot("usb",slots[0],true,true,true,msg)==TRANSFER_ERROR && !path_exists(alt));
 unknown=1;
 char source_file[512];snprintf(source_file,sizeof source_file,"usb/PS4/EXPORT/BACKUP/%s/user/app/CUSA00123/app.pkg",slots[0]);
 put(source_file,"ABCDEF");
 assert(transfer_slot("usb",slots[0],true,true,true,msg)==TRANSFER_ERROR && !path_exists(alt));
 put(source_file,"abcdef");
 if(geteuid()!=0){
   secondary=false;
   assert(view_archive("usb",slots[0],true,false));
   assert(!chmod(BACKUP_DIR,0000));
   assert(transfer_slot("usb",slots[0],true,false,false,msg)==TRANSFER_ERROR);
   assert(view.offer==OFFER_FOLDER && accept_transfer_offer(&secondary) && secondary);
   assert(transfer_slot("usb",slots[0],true,secondary,false,msg)==TRANSFER_CONFIRM && !path_exists(alt));
 }
 assert(transfer_slot("usb",slots[0],true,true,true,msg)==TRANSFER_DONE);
 if(geteuid()!=0)assert(!chmod(BACKUP_DIR,0700));
 unknown=0;
 assert(view_archive("",slots[0],false,true));
 assert(transfer_slot("usb",slots[0],false,true,false,msg)==TRANSFER_DUPLICATE);
 assert(view_archive("usb",slots[0],true,true));
 assert(transfer_slot("usb",slots[0],true,true,false,msg)==TRANSFER_DUPLICATE);
 assert(view.offer==OFFER_SEPARATE && strstr(msg,"SHA-256") && strstr(msg,slots[0]));
 secondary=true;
 assert(accept_transfer_offer(&secondary) && secondary);
 unknown=1;
 assert(transfer_slot("usb",slots[0],true,true,false,msg)==TRANSFER_CONFIRM);
 char other[1100];snprintf(other,sizeof other,"%s/%.14s%s",SECONDARY_ARCHIVE,slots[0],!strcmp(slots[0]+14,"00")?"01":"00");
 assert(!path_exists(other));
 assert(!mkdir(other,0700));
 assert(transfer_slot("usb",slots[0],true,true,true,msg)==TRANSFER_ERROR);
 assert(!rmdir(other)); // no files written to a slot claimed during the prompt
 unknown=0;
 assert(view_archive("usb",slots[0],true,true));
 assert(transfer_slot("usb",slots[0],true,true,false,msg)==TRANSFER_DUPLICATE);
 assert(accept_transfer_offer(&secondary));
 assert(transfer_slot("usb",slots[0],true,true,false,msg)==TRANSFER_DONE);
 assert(strstr(msg,other) && view_archive("",strrchr(other,'/')+1,false,true));
 char found[4][64];
 assert(scan_backups(SECONDARY_ARCHIVE,found,4)==2);
 assert(view_archive("usb",slots[0],true,true));
 char m[1100];snprintf(m,sizeof m,"%s/manifest.json",alt);
 assert(!unlink(m));
 assert(transfer_slot("usb",slots[0],true,true,false,msg)==TRANSFER_ERROR && !path_exists(m));
 assert(view.offer==OFFER_SEPARATE && accept_transfer_offer(&secondary));
 assert(transfer_slot("usb",slots[0],true,true,false,msg)==TRANSFER_DONE && !path_exists(m));
 assert(scan_backups(SECONDARY_ARCHIVE,found,4)==2);
 assert(view_archive("",slots[0],false,false));
 assert(transfer_slot("usb",slots[0],false,false,false,msg)==TRANSFER_DUPLICATE);
 secondary=false;
 assert(accept_transfer_offer(&secondary));
 assert(transfer_slot("usb",slots[0],false,false,false,msg)==TRANSFER_DONE);
 assert(usb_slots("usb",found,4)==2);
 assert(view_archive("usb",strrchr(other,'/')+1,true,false));
 puts("PASS: keep both on PS4 and USB, SHA-256, incomplete destination preserved, occupied number after prompt");
 puts("PASS: same-console USB round trip, duplicate, conflict, EACCES, alternate folder, changed source, unknown vs zero space, incomplete folder");
 assert(!unlink("user/app/CUSA00123/app.pkg"));assert(backup_create(BACKUP_DIR,&o)<0);
 assert(!mkdir_p("user/home/01/savedata_meta/CUSA00123",0700));put("user/home/01/savedata_meta/CUSA00123/icon","meta");
 o=backup_options(CATEGORY(SAVES));assert(backup_create(BACKUP_DIR,&o)<0);
 assert(!mkdir_p("user/home/01/savedata/CUSA00123",0700));put("user/home/01/savedata/CUSA00123/data","abc");
 assert(!backup_create(BACKUP_DIR,&o));
 assert(!mkdir_p("user/addcont_meta/CUSA00123/item",0700));put("user/addcont_meta/CUSA00123/item/info","info");
 o=backup_options(CATEGORY(DLC));assert(backup_create(BACKUP_DIR,&o)<0);
 assert(!mkdir_p("user/addcont/CUSA00123/item",0700));put("user/addcont/CUSA00123/item/content","abc");
 assert(!backup_create(BACKUP_DIR,&o));
 FILE *big=fopen("user/addcont/CUSA00123/item/content","wb");assert(big);
 assert(!ftruncate(fileno(big),9000000));assert(!fclose(big));
 assert(!backup_create(BACKUP_DIR,&o));
 assert(scan_backups(BACKUP_DIR,slots,8)==4);
 assert(view_archive("",slots[0],false,false));
 assert(transfer_slot("usb",slots[0],false,false,false,msg)==TRANSFER_DONE);
 assert(view_archive("usb",slots[0],true,false));
 assert(transfer_slot("usb",slots[0],true,false,false,msg)==TRANSFER_DUPLICATE);
 assert(!mkdir_p("usb/PS4/EXPORT/BACKUP/20000101_0101_00",0700));
 assert(!mkdir_p("usb/PS4/EXPORT/BACKUP/201503180030_00",0700));
 put("usb/PS4/EXPORT/BACKUP/201503180030_00/archive.dat","SCECAF");
 assert(stock_backup_count("usb")==1);
 put("usb/PS4/EXPORT/BACKUP/201503180030_00/archive0001.dat","first part");
 put("usb/PS4/EXPORT/BACKUP/201503180030_00/archive0003.dat","third part");
 check_stock_reader();
 StockSummary stock;
 assert(stock_inspect("usb/PS4/EXPORT/BACKUP/201503180030_00/archive0003.dat",&stock));
 assert(stock.parts==3 && stock.missing==1 && stock.unreadable==0 && stock.has_start);
 assert(stock.bytes==6+10+10 && view.count==3 && view.total==3);
 assert(!strcmp(view.rows[0].path,"archive.dat") && !strcmp(view.rows[2].path,"archive0003.dat"));
 assert(stock_inspect(stock.folder,&stock) && stock.parts==3 && stock.missing==1);
 assert(!stock_inspect("usb/PS4/EXPORT/BACKUP/20000101_0101_00",&stock));
 put("usb/PS4/EXPORT/BACKUP/20000101_0101_00/manifest.json","{\n  \"format\": \"PS4_NON_DESTRUCTIVE_BACKUP_V2\",\n  \"titles\": []\n}\n");
 put("usb/PS4/EXPORT/BACKUP/20000101_0101_00/test","old format");
 assert(view_archive("usb","20000101_0101_00",true,false) && view.legacy);
 assert(transfer_slot("usb","20000101_0101_00",true,false,false,msg)==TRANSFER_DONE);
 discover_imports();assert(!imports.error && !imports.count && !path_exists(IMPORT_ROOT));
 assert(!mkdir_p("usb_import0/PS4IMPORT/user/app/CUSA00444",0700));
 put("usb_import0/PS4IMPORT/user/app/CUSA00444/app.pkg","usb game");
 discover_imports();assert(!imports.error && imports.count==1);
 assert(use_import(0) && !strcmp(user_source(),"usb_import0/PS4IMPORT/user"));
 assert(!rename("usb_import0/PS4IMPORT", "usb_moved"));
 assert(!mkdir_p(IMPORT_ROOT "/DCIM/phone/user/home/02/savedata/CUSA00222",0700));
 put(IMPORT_ROOT "/DCIM/phone/user/home/02/savedata/CUSA00222/data","save");
 assert(!mkdir_p(IMPORT_ROOT "/DCIM/phone/user/app/CUSA00222",0700));
 put(IMPORT_ROOT "/DCIM/phone/user/app/CUSA00222/app.pkg","game");
 assert(!mkdir_p(IMPORT_ROOT "/DCIM/phone/user/addcont/CUSA00222/A",0700));
 put(IMPORT_ROOT "/DCIM/phone/user/addcont/CUSA00222/A/file","dlc");
 assert(!mkdir_p(IMPORT_ROOT "/other/app/CUSA00999",0700));
 put(IMPORT_ROOT "/other/app/CUSA00999/app.pkg","exclude");
 assert(!symlink("other",IMPORT_ROOT "/alias"));
 discover_imports();assert(imports.count==2 && !use_import(2));
 assert(use_import(0) && !strcmp(user_source(),IMPORT_ROOT "/DCIM/phone/user"));
 assert(list_items(GAMES)==1 && list_items(SAVES)==1 && list_items(DLC)==1);
 assert(!rename(IMPORT_ROOT "/other",IMPORT_ROOT "/gone") && !use_import(1));
 assert(!strcmp(user_source(),IMPORT_ROOT "/DCIM/phone/user"));
 o=backup_options(CATEGORY(GAMES)|CATEGORY(SAVES)|CATEGORY(DLC));
 assert(!backup_create(BACKUP_DIR,&o));
 assert(get_file_size(IMPORT_ROOT "/DCIM/phone/user/app/CUSA00222/app.pkg")==4);
 puts("PASS: discover imports, choose one of two, recheck vanished source, export games/saves/DLC");
 puts("PASS: missing payload, changed bytes, deleted file, USB, duplicate slot, unknown space, saves, DLC, split");
 // Installed system themes are selected by PKG header, not title text.
 char theme_dir[512];snprintf(theme_dir,sizeof theme_dir,"%s/addcont/CUSA00222/THEME",user_source());
 assert(!mkdir_p(theme_dir,0700));
 char theme_pkg[640];snprintf(theme_pkg,sizeof theme_pkg,"%s/ac.pkg",theme_dir);
 unsigned char header[0x9c]={0};memcpy(header,"\177CNT",4);header[0x77]=0x1b;header[0x9b]=2;
 FILE *theme=fopen(theme_pkg,"wb");assert(theme);assert(fwrite(header,1,sizeof header,theme)==sizeof header);assert(!fclose(theme));
 assert(list_items(THEMES)==1 && apply_items()==1);
 assert(!category_size(THEMES,&bytes,&files) && bytes==sizeof header && files==1);
 assert(list_items(DLC)==1); // The theme must not appear as ordinary DLC.
 o=backup_options(CATEGORY(THEMES)|CATEGORY(DLC));assert(!backup_create(BACKUP_DIR,&o));
 assert(scan_backups(BACKUP_DIR,slots,8)==7);
 assert(view_archive("",slots[0],false,false));
 char settings[512];snprintf(settings,sizeof settings,"%s/settings",user_source());
 assert(!mkdir_p(settings,0700));strcat(settings,"/system.eap");put(settings,"settings");
 assert(list_items(PREFERENCES)==1 && apply_items()==1);
 o=backup_options(CATEGORY(PREFERENCES));assert(!backup_create(BACKUP_DIR,&o));
 // A marked folder must yield a complete archive, including an empty file.
 assert(!mkdir_p("disk/tree/sub",0700));put("disk/tree/sub/value","backup");put("disk/tree/empty","");
 browse(base);browse_key(ORBIS_PAD_BUTTON_SQUARE);
 assert(explorer.picked>0);
 o=backup_options(CATEGORY(EXTRA));assert(!backup_create(BACKUP_DIR,&o));
 assert(scan_backups(BACKUP_DIR,slots,8)==8);
 assert(view_archive("",slots[0],false,false));
 assert(transfer_slot("usb",slots[0],false,false,false,msg)==TRANSFER_DONE);
 assert(view_archive("usb",slots[0],true,false));
 assert(view.duplicate>=2 && view.conflict==0);
 put("disk/tree/sub/value","changed");
 assert(view_archive("usb",slots[0],true,false) && view.conflict>=1);
 assert(!unlink("disk/tree/sub/value"));
 assert(view_archive("usb",slots[0],true,false) && view.missing>=1);
 put("disk/tree/sub/value","backup");
 assert(prepare_storage_at("direct/PS4/EXPORT/BACKUP"));
 o=backup_options(CATEGORY(EXTRA));
 assert(!backup_create("direct/PS4/EXPORT/BACKUP",&o));
 assert(scan_backups("direct/PS4/EXPORT/BACKUP",slots,8)==1);
 char exported[512];snprintf(exported,sizeof exported,"direct/PS4/EXPORT/BACKUP/%s/manifest.json",slots[0]);
 assert(path_exists(exported));
 puts("PASS: theme PKG classification, DLC separation, settings and explorer folder backup");

}
