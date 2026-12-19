#define PHONE_TEST
#include "../src/phone.c"
#include <assert.h>
Explorer explorer;
int file_info(int fd,struct stat *st){return fstat(fd,st);}
int readable_info(const char *path,struct stat *st){return stat(path,st);}
void ui_render(void){}
void ui_set_progress(const char *task,const char *item,uint64_t done,uint64_t total){}
void log_msg(const char *fmt,...){}
void browse(const char *name){strcpy(E.cwd,name);E.count=0;}
uint64_t get_free_space(const char *path){errno=0;return 128ULL*1024*1024;}
int mkdir_p(const char *name,int mode){return mkdir(name,mode)&&errno!=EEXIST?-1:0;}
static int phase,broken,uploads,corrupt,large;
static uint64_t large_left;
static uint32_t tx,cmd;
static int mock(void *unused,uint8_t ep,void *v,int n,int *got,unsigned timeout){
 uint8_t *p=v;
 if(ep==out && n>=12 && u16(p+4)==2){
    assert(u32(p+8)==tx && u16(p+6)==cmd && u32(p)==n);
    if(cmd==0x100c){assert(u32(p+12)==42 && u32(p+20)==3 && p[65]=='z');}
    else{assert(cmd==0x100d && n==15 && !memcmp(p+12,"abc",3));uploads++;}
    *got=n;return 0;
 }
 if(ep==out){tx=u32(p+8);cmd=u16(p+6);phase=0;*got=n;return 0;}
 memset(p,0,n);put(p+8,tx);
 if(large && cmd==0x1009){
    if(!phase++){
       large_left=33u*1024*1024;
       int chunk=BLOCK-12;
       put(p,large_left+12);put(p+4,2|(cmd<<16));memset(p+12,'q',chunk);
       large_left-=chunk;*got=BLOCK;return 0;
    }
    if(large_left){int chunk=large_left>BLOCK?BLOCK:(int)large_left;memset(p,'q',chunk);
       large_left-=chunk;*got=chunk;return 0;}
    put(p,12);put(p+4,3|(0x2001u<<16));*got=12;return 0;
 }
 if(cmd==0x100c || cmd==0x100d){
    *got=cmd==0x100c?24:12;put(p,*got);put(p+4,3|(0x2001u<<16));put(p+20,77);return 0;
 }
 if(!phase++ && cmd!=0x1003){
    put(p+4,2|(cmd<<16));
    if(cmd==0x1009){put(p,15);memcpy(p+12,corrupt?"xyz":"abc",3);*got=15;return 0;}
    if(cmd==0x1004 || cmd==0x1007){put(p,20);put(p+12,1);put(p+16,42);*got=20;return 0;}
    assert(cmd==0x1008);
    put(p,69);put(p+12,42);put(p+20,3);p[64]=2;p[65]='x';*got=69;return 0;
 }
 if(broken)return -6;
 put(p,12);put(p+4,3|(0x2001u<<16));*got=12;return 0;
}
static void release(void *d){}
static int unclaim(void *d,int i){return 0;}
int main(void){
 uint8_t cfg[]={9,4,0,0,2,6,1,1,0,7,5,129,2,0,2,0,7,5,2,2,0,2,0};
 assert(!endpoints(cfg,15));assert(endpoints(cfg,sizeof cfg));
 char dst[300];assert(!filename((uint8_t[]){3,46,0,46,0,0,0},7,dst));
 assert(filename((uint8_t[]){2,16,4,0,0},5,dst)&&!strcmp(dst,"А"));
 usb.BulkTransfer=mock;usb.Close=release;usb.ReleaseInterface=unclaim;
 dev=&usb;session=true;assert(listing()&&E.count==1);
 phone_key(ORBIS_PAD_BUTTON_CROSS);assert(E.count==1&&!strcmp(E.items[0].path,"/x"));
 assert(!mkdir("inbox",0700));
 phone_key(ORBIS_PAD_BUTTON_CROSS);assert(confirm==0 && access("inbox/0000002A/x",F_OK));
 phone_key(ORBIS_PAD_BUTTON_CROSS);assert(!session);
 char s[4]={0};int f=open("inbox/0000002A/x",O_RDONLY);assert(read(f,s,3)==3&&!strcmp(s,"abc"));close(f);
 dev=&usb;session=true;assert(listing());take_file();assert(session&&strstr(E.message,"уже"));
 broken=1;strcpy(E.items[0].path,"/y");take_file();assert(!session && access("inbox/0000002A/y",F_OK));
 uint8_t enc[520];
 assert(wire_name("Тест",enc)==11 && filename(enc,11,dst) && !strcmp(dst,"Тест"));
 assert(!mkdir("local",0700));assert(!link("inbox/0000002A/x","local/z"));
 broken=0;dev=&usb;session=true;assert(listing());
 strcpy(sending,"local/x");upload_file();assert(!approved && uploads==0);
 strcpy(sending,"local/z");upload_file();assert(approved && !uploads);
 phone_key(ORBIS_PAD_BUTTON_CIRCLE);assert(!approved && !uploads);
 upload_file();upload_file();assert(uploads==1 && !session && strstr(E.message,"сверено"));
 dev=&usb;session=true;assert(listing());corrupt=1;
 strcpy(sending,"local/z");upload_file();upload_file();
 assert(!session && uploads==2 && strstr(E.message,"не подтверждена"));
 large=1;broken=0;dev=&usb;session=true;depth=1;store=42;ids[0]=42;
 strcpy(folder,"/0000002A");strcpy(E.items[0].path,"/big.bin");E.row=0;sizes[0]=33u*1024*1024;
 take_file();assert(!session);
 struct stat info;assert(!stat("inbox/0000002A/big.bin",&info) && info.st_size==33u*1024*1024);
 assert(access("inbox/0000002A/big.bin.partial",F_OK));
 puts("PASS: streamed MTP import beyond 32 MiB, finalized without partial file");
 puts("PASS: MTP send, cancel, conflict, UTF-16, read-back and mismatched data");
 puts("PASS: mock USB MTP listing, confirmation, import, no overwrite, disconnect cleanup");
}
