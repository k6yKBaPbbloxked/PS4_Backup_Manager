// USB Still Image, MTP initiator. Outbound writes require explicit confirmation.
#include "phone.h"
#include "explorer.h"
#include "fs_utils.h"
#include "ui_fb.h"
#include "logger.h"
#include <orbis/Pad.h>
#include <sched.h>
#ifndef PHONE_TEST
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#define E explorer
#ifndef PHONE_TEST
#define IMPORT "/data/PS4IMPORT"
#else
#define IMPORT "inbox"
#endif
#define BLOCK 65536
#define MTP_MAX_OBJECT ((uint64_t)UINT32_MAX-12u)
static struct {
    int (*Init)(void);
    void (*Exit)(void);
    int64_t (*GetDeviceList)(void ***);
    void (*FreeDeviceList)(void **,int);
    int (*Open)(void *,void **);
    void (*Close)(void *);
    int (*GetDeviceDescriptor)(void *,void *);
    int (*GetConfiguration)(void *,int *);
    int (*ControlTransfer)(void *,uint8_t,uint8_t,uint16_t,uint16_t,uint8_t *,uint16_t,unsigned);
    int (*ClaimInterface)(void *,int);
    int (*ReleaseInterface)(void *,int);
    int (*BulkTransfer)(void *,uint8_t,void *,int,int *,unsigned);
} usb;
static void *dev;
static int module=-1, iface=-1, failure;
static bool initialized,session;
static uint8_t payload[BLOCK];
static uint8_t in,out,buf[BLOCK] __attribute__((aligned(64)));
static uint32_t seq,store,parents[32],ids[PICK_MAX],sizes[PICK_MAX],handles[PICK_MAX];
static int depth,confirm=-1;
static char folder[PATH_CAP],sending[PATH_CAP];
static char active_dest[128];
static bool approved,complete_list,comparing;
static unsigned packet;
static unsigned u16(const uint8_t *p){return p[0]+256u*p[1];}
static uint32_t u32(const uint8_t *p){return u16(p)|(u16(p+2)<<16);}
static void put(uint8_t *p,uint32_t v){for(int i=0;i<4;i++)p[i]=v>>(8*i);}
static bool endpoints(const uint8_t *p,int n){
    int candidate=-1;
    in=out=0;
    for(int i=0;i+2<=n;i+=p[i]){
        int len=p[i];
        if(len<2 || len>n-i)return false;
        const uint8_t *q=p+i;
        if(q[1]==4){
            candidate=len>=9 && !q[3] && q[5]==6 && q[6]==1 && q[7]==1 ? q[2]:-1;
            in=out=0;
        }else if(candidate>=0 && q[1]==5 && len>=7 && (q[3]&3)==2 && (q[2]&15)){
            if(q[2]&128) in=q[2];else {out=q[2];packet=u16(q+4)&2047;}
            if(in && out){iface=candidate;return true;}
        }
    }
    return false;
}
#ifdef PHONE_TEST
static bool connect_usb(void){return false;}
#else
static bool connect_usb(void){
    if(module<0 && (sceSysmoduleIsLoaded(ORBIS_SYSMODULE_USBD)==0 ||
                    sceSysmoduleLoadModule(ORBIS_SYSMODULE_USBD)==0)){
        OrbisKernelModule mods[256];
        memset(mods,0xff,sizeof mods);
        size_t used=0;
        if(!sceKernelGetModuleList(mods,256,&used) && used<=256){
            for(size_t i=0;i<used;i++){
                OrbisKernelModuleInfo info={0};
                info.size=sizeof info;
                if((int)mods[i]<0 || sceKernelGetModuleInfo(mods[i],&info))continue;
                info.name[sizeof info.name-1]=0;
                const char *name=strrchr(info.name,'/');
                name=name?name+1:info.name;
                if(!strcmp(name,"libSceUsbd") || !strcmp(name,"libSceUsbd.sprx")){
                    module=mods[i];break;
                }
            }
        }
    }
    if(module<0) module=(int)sceKernelLoadStartModule("/system/common/lib/libSceUsbd.sprx",0,NULL,0,NULL,NULL);
    if(module<0){failure=module;return false;}
#define BIND(x) if(sceKernelDlsym(module,"sceUsbd"#x,(void **)&usb.x)<0 || !usb.x){failure=-2;return false;}
    BIND(Init) BIND(Exit) BIND(GetDeviceList) BIND(FreeDeviceList) BIND(Open) BIND(Close)
    BIND(GetDeviceDescriptor) BIND(GetConfiguration) BIND(ControlTransfer)
    BIND(ClaimInterface) BIND(ReleaseInterface) BIND(BulkTransfer)
#undef BIND
    failure=usb.Init();
    if(failure<0)return false;
    initialized=true;
    void **list=NULL;
    int64_t count=usb.GetDeviceList(&list);
    failure=count<0?(int)count:-3;
    if(!list)return false;
    for(int j=0;j<count && j<128 && !dev;j++){
        uint8_t desc[18]={0};
        void *h=NULL;
        if(usb.GetDeviceDescriptor(list[j],desc)<0 || desc[4]==9 || usb.Open(list[j],&h)<0 || !h)continue;
        int cfg=0;
        if(usb.GetConfiguration(h,&cfg)==0 && cfg>0){
            for(int i=0;i<desc[17] && i<8;i++){
                if(usb.ControlTransfer(h,128,6,0x200+i,0,buf,9,1000)!=9 || buf[5]!=cfg)continue;
                int n=u16(buf+2);
                if(n<9 || n>16384 || usb.ControlTransfer(h,128,6,0x200+i,0,buf,n,1500)!=n || !endpoints(buf,n))continue;
                failure=usb.ClaimInterface(h,iface);
                if(!failure)dev=h;
                break;
            }
        }
        if(!dev)usb.Close(h);
    }
    usb.FreeDeviceList(list,1);
    return dev!=NULL;
}
#endif
static int bulk(uint8_t ep,int len){
    int got=0;
    failure=usb.BulkTransfer(dev,ep,buf,len,&got,4000);
    if(failure || got<0 || got>len)return -1;
    return got;
}
static int receive(void){
    int n=bulk(in,BLOCK);
    if(!n)n=bulk(in,BLOCK);
    return n;
}
// All control datasets must fit in one buffer. File data can span USB transfers.
static int64_t request(unsigned op,int argc,uint32_t a,uint32_t b,uint32_t c,bool data,int fd,uint64_t expected){
    uint32_t id=seq++;
    int len=12+4*argc;
    put(buf,len);put(buf+4,1|(op<<16));put(buf+8,id);
    put(buf+12,a);put(buf+16,b);put(buf+20,c);
    if(bulk(out,len)!=len)return -1;
    int n=receive();uint64_t size=0;
    if(n<12 || u32(buf+8)!=id)return -1;
    if(u16(buf+4)==2 && data){
        uint32_t total=u32(buf);
        if(u16(buf+6)!=op || total<(unsigned)n)return -1;
        size=total-12;
        if(fd<0){
            if(total>BLOCK)return -1;
            memcpy(payload,buf+12,n-12);
            int have=n-12;
            while(have<size){
                n=receive();
                if(n<=0 || n>size-have)return -1;
                memcpy(payload+have,buf,n);
                have+=n;
            }
        }else{
            if(size!=expected)return -1;
            int off=12;uint64_t done=0,last_progress=0;
            for(;;){
                int k=n-off;
                if(k<0 || (uint64_t)k>size-done)return -1;
                if(comparing){
                    if(read(fd,payload,k)!=k || memcmp(payload,buf+off,k))return -1;
                }else{
                    int wrote=0;
                    while(wrote<k){ssize_t w=write(fd,buf+off+wrote,k-wrote);if(w<=0)return -1;wrote+=w;}
                }
                done+=k;
                if(done==size)break;
                off=0;n=receive();if(n<=0)return -1;
                if(done/(4u*1024*1024)>last_progress){
                    last_progress=done/(4u*1024*1024);
                    snprintf(E.message,sizeof E.message,"MTP: %.1f / %.1f МиБ → %s",
                             done/1048576.0,size/1048576.0,active_dest);
                    ui_set_progress("MTP",E.items[E.row].path,done,size);
                }
            }
        }
        n=receive();
    }else if(data && u16(buf+6)==0x2001)return -1;
    if(n<12 || u32(buf)!=(unsigned)n || u16(buf+4)!=3 || u32(buf+8)!=id)return -1;
    if(u16(buf+6)!=0x2001){failure=u16(buf+6);return -1;}
    return size;
}
static void disconnect(void){
    if(dev){
        if(session)request(0x1003,0,0,0,0,false,-1,0);
        usb.ReleaseInterface(dev,iface);usb.Close(dev);
    }
    if(initialized)usb.Exit();
    sending[0]=0;approved=false;initialized=session=false;dev=NULL;confirm=-1;
}
static void stop_error(void){
    int code=failure?failure:-4;
    session=false;
    disconnect();browse("/");
    snprintf(E.message,sizeof E.message,"MTP (%d)  Разблокируйте телефон и выберите передачу файлов",code);
    log_msg("%s",E.message);
}
static bool filename(const uint8_t *p,int n,char *dst){
    if(n<3 || !p[0] || 1+2*p[0]>n || u16(p+2*p[0]-1))return false;
    int k=0;
    for(int i=1;i<p[0];i++){
        unsigned v=u16(p+2*i-1);
        if(v<32 || v==47 || v==92 || v==127 || (v>=0xd800 && v<=0xdfff))return false;
        if(v<128)dst[k++]=v;
        else{
            if(v>=2048){dst[k++]=224|(v>>12);dst[k++]=128|((v>>6)&63);}
            else dst[k++]=192|(v>>6);
            dst[k++]=128|(v&63);
        }
        if(k>255)return false;
    }
    dst[k]=0;
    return k && strcmp(dst,".") && strcmp(dst,"..");
}
static bool listing(void){
    approved=false;complete_list=false;confirm=-1;E.count=E.row=0;E.mark=false;
    snprintf(E.cwd,sizeof E.cwd,"MTP%.880s",folder);
    strcpy(E.message,"Чтение телефона...");ui_render();
    int n=depth?request(0x1007,3,store,0,parents[depth],true,-1,0):request(0x1004,0,0,0,0,true,-1,0);
    if(n<4 || u32(payload)>(unsigned)(n-4)/4)return false;
    unsigned count=u32(payload),limit=count>PICK_MAX?PICK_MAX:count;
    for(unsigned i=0;i<limit;i++)handles[i]=u32(payload+4+i*4);
    for(unsigned i=0;i<limit;i++){
        Item *it=&E.items[E.count];
        if(!depth){
            it->dir=true;
            snprintf(it->path,sizeof it->path,"/Память %u (%08X)",i+1,handles[i]);
        }else{
            n=request(0x1008,1,handles[i],0,0,true,-1,0);
            if(n<53)return false;
            if(u32(payload)!=store || !filename(payload+52,n-52,it->path+1))continue;
            it->path[0]='/';it->dir=u16(payload+4)==0x3001;
            sizes[E.count]=u32(payload+8);
        }
        ids[E.count++]=handles[i];
        if(i%64==63){snprintf(E.message,sizeof E.message,"Чтение MTP  %u / %u",i+1,limit);ui_render();}
    }
    complete_list=count==(unsigned)E.count;
    strcpy(E.message,!depth && !count?"Разблокируйте телефон и выберите передачу файлов":count!=E.count?"Часть имён пропущена или превышен лимит 2048":"X  Открыть папку или выбрать файл для импорта");
    if(sending[0] && count==E.count && (depth || count))
        snprintf(E.message,sizeof E.message,"На телефон   %.120s",strrchr(sending,'/')+1);
    return true;
}
bool phone_active(void){return session;}
void phone_start(void){
    strcpy(E.message,"Подключение MTP...");ui_render();
    seq=0;depth=0;folder[0]=0;
    if(!connect_usb() || request(0x1002,1,1,0,0,false,-1,0)<0){stop_error();return;}
    session=true;
    if(!listing())stop_error();
}
static void take_file(void){
    int r=E.row;
    confirm=-1;
    char path[PATH_CAP],partial[PATH_CAP],base[128];
    snprintf(base,sizeof base,"%s",IMPORT);
    if(sizes[r]==UINT32_MAX || (uint64_t)sizes[r]>MTP_MAX_OBJECT){
        strcpy(E.message,"MTP: размер не определён или превышает предел одного объекта");return;
    }
retry_path:
    if(snprintf(path,sizeof path,"%s%s%s",base,folder,E.items[r].path)>=(int)sizeof path ||
       snprintf(partial,sizeof partial,"%s.partial",path)>=(int)sizeof partial){
        strcpy(E.message,"Слишком длинный путь");return;
    }
    char *end=strrchr(path,'/');
    *end=0;
    if(mkdir_p(path,0755)){
#ifndef PHONE_TEST
        if(!strncmp(base,IMPORT,sizeof(IMPORT)-1) && ui_get_state()->usb_path[0]){
            snprintf(base,sizeof base,"%s/PS4IMPORT/phone",ui_get_state()->usb_path);
            goto retry_path;
        }
#endif
        snprintf(E.message,sizeof E.message,"Папка импорта закрыта (%d). Выберите доступный USB",errno);return;
    }
    uint64_t space=get_free_space(path);
    if(!errno && space<(uint64_t)sizes[r]+1048576ULL){strcpy(E.message,"Недостаточно места для MTP");return;}
    *end='/';
    struct stat existing;
    if(readable_info(path,&existing)==0){strcpy(E.message,"Файл уже есть; оригинал сохранён");return;}
    if(errno!=ENOENT){snprintf(E.message,sizeof E.message,"Нет доступа к имени файла (%d)",errno);return;}
    int fd=open(partial,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0){
#ifndef PHONE_TEST
        if((errno==EACCES || errno==EPERM || errno==EROFS) &&
           !strcmp(base,IMPORT) && ui_get_state()->usb_path[0]){
            snprintf(base,sizeof base,"%s/PS4IMPORT/phone",ui_get_state()->usb_path);
            goto retry_path;
        }
#endif
        snprintf(E.message,sizeof E.message,"Временный файл занят или нет записи (%d)",errno);return;
    }
    snprintf(active_dest,sizeof active_dest,"%s",base);
    snprintf(E.message,sizeof E.message,"MTP → %.105s",base);ui_render();
    int64_t n=request(0x1009,1,ids[r],0,0,true,fd,sizes[r]);
    int bad=fsync(fd);if(close(fd))bad=-1;
    int conflict=readable_info(path,&existing)==0;
    int conflict_error=errno;
    if(n!=(int64_t)sizes[r] || bad || conflict || conflict_error!=ENOENT || rename(partial,path)){
        unlink(partial);stop_error();return;
    }
    disconnect();browse("/");
    *end=0;browse(path);
    if(strcmp(E.cwd,path)){strcpy(E.message,"MTP: файл получен. Откройте папку импорта");return;}
    for(int i=0;i<E.count;i++)if(!strcmp(strrchr(E.items[i].path,'/')+1,end+1))E.row=i;
    strcpy(E.message,"Файл получен. Откройте «Создать копию» для выбора файлов");
}
// ObjectInfo uses a one-byte character count followed by UTF-16LE including NUL.
static int wire_name(const char *name,uint8_t *dst){
    const unsigned char *p=(const unsigned char *)name;
    int count=0;
    while(*p){
        unsigned c=*p++;
        if(c>=128){
            if(c<194 || c>=240 || (*p&192)!=128)return -1;
            if(c<224)c=((c&31)<<6)|(*p++&63);
            else{
                c=((c&15)<<6)|(*p++&63);
                if((*p&192)!=128)return -1;
                c=(c<<6)|(*p++&63);
                if(c<2048 || (c>=0xd800 && c<=0xdfff))return -1;
            }
        }
        if(c<32 || c==127 || c=='/' || c==92 || count==254)return -1;
        dst[1+2*count]=c;dst[2+2*count]=c>>8;count++;
    }
    if(!count || !strcmp(name,".") || !strcmp(name,".."))return -1;
    dst[0]=count+1;dst[1+2*count]=dst[2+2*count]=0;
    return 3+2*count;
}
static bool send_data(unsigned code,int fd,uint32_t bytes,uint32_t *handle){
    uint32_t tx=seq++;
    int cmd=code==0x100c?20:12;
    put(buf,cmd);put(buf+4,1u|(code<<16));put(buf+8,tx);
    put(buf+12,store);put(buf+16,parents[depth]);
    if(bulk(out,cmd)!=cmd)return false;
    put(buf,bytes+12);put(buf+4,2u|(code<<16));put(buf+8,tx);
    uint32_t done=0;
    int offset=12;
    uint32_t last_progress=0;
    do{
        int k=bytes-done>BLOCK-offset?BLOCK-offset:(int)(bytes-done);
        if(fd<0)memcpy(buf+offset,payload+done,k);
        else if(read(fd,buf+offset,k)!=k)return false;
        int n=k+offset;
        if(bulk(out,n)!=n)return false;
        done+=k;offset=0;
        if(fd>=0 && done/(4u*1024*1024)>last_progress){
            last_progress=done/(4u*1024*1024);
            snprintf(E.message,sizeof E.message,"MTP → телефон: %.1f / %.1f МиБ",done/1048576.0,bytes/1048576.0);
            ui_render();
        }
    }while(done<bytes);
    if(packet && (bytes+12)%packet==0 && bulk(out,0)!=0)return false;
    int n=receive();
    if(n<12 || u32(buf)!=(unsigned)n || u16(buf+4)!=3 || u32(buf+8)!=tx)return false;
    if(u16(buf+6)!=0x2001){failure=u16(buf+6);return false;}
    if(handle){
        if(n<24 || !u32(buf+20) || u32(buf+20)==UINT32_MAX)return false;
        *handle=u32(buf+20);
    }
    return true;
}
bool phone_sending(void){return sending[0]!=0;}
static bool name_free(const char *name){
    if(!complete_list)return false;
    for(int i=0;i<E.count;i++)if(!strcasecmp(E.items[i].path+1,name))return false;
    return true;
}
static void upload_file(void){
    const char *name=strrchr(sending,'/')+1;
    if(!name_free(name)){strcpy(E.message,"Имя занято или список неполный. Выберите другую папку");return;}
    if(!approved){
        approved=true;
        snprintf(E.message,sizeof E.message,"OPTIONS / F9 ещё раз  Отправить %.90s    Круг  Отмена",name);
        return;
    }
    approved=false;
    // Refresh the destination immediately before committing.
    if(!listing()){stop_error();return;}
    if(!name_free(name)){strcpy(E.message,"Имя занято или список неполный");return;}
    int fd=open(sending,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    struct stat st;
    if(fd<0 || file_info(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<0 || (uint64_t)st.st_size>MTP_MAX_OBJECT){
        if(fd>=0)close(fd);
        strcpy(E.message,"Нужен доступный файл до предела объекта MTP (4 ГиБ)");return;
    }
    memset(payload,0,600);
    int len=wire_name(name,payload+52);
    if(len<0){close(fd);strcpy(E.message,"Имя не поддерживается MTP");return;}
    put(payload,store);put(payload+4,0x3000);put(payload+8,st.st_size);
    put(payload+38,depth==1?0:parents[depth]);
    strcpy(E.message,"Передача на телефон и сверка содержимого...");ui_render();
    uint32_t handle=0;
    bool ok=send_data(0x100c,-1,55+len,&handle) && send_data(0x100d,fd,st.st_size,NULL);
    if(ok && lseek(fd,0,SEEK_SET)==0){
        comparing=true;
        ok=request(0x1009,1,handle,0,0,true,fd,st.st_size)==st.st_size;
        comparing=false;
    }else ok=false;
    close(fd);
    if(!ok){
        int code=failure;session=false;disconnect();browse("/");
        snprintf(E.message,sizeof E.message,"MTP (%d)  Передача не подтверждена. Проверьте файл на телефоне",code);
        return;
    }
    disconnect();browse("/");
    strcpy(E.message,"Отправлено на телефон. Содержимое сверено с оригиналом");
}
void phone_send(const char *path){
    if(!path || !strrchr(path,'/') || strlen(path)>=sizeof sending)return;
    strcpy(sending,path);phone_start();
}

void phone_key(uint32_t key){
    if(sending[0] && depth && (key&ORBIS_PAD_BUTTON_OPTIONS)){upload_file();return;}
    if(approved && (key&ORBIS_PAD_BUTTON_CIRCLE)){approved=false;strcpy(E.message,"Отправка отменена");return;}
    approved=false;
    if(key&ORBIS_PAD_BUTTON_TRIANGLE){disconnect();browse("/");return;}
    if(key&ORBIS_PAD_BUTTON_CIRCLE){
        if(confirm>=0){confirm=-1;strcpy(E.message,"Импорт отменён");return;}
        if(!depth){disconnect();browse("/");return;}
        *strrchr(folder,'/')=0;depth--;
        if(!listing())stop_error();
        return;
    }
    if(!E.count)return;
    if(key&(ORBIS_PAD_BUTTON_UP|ORBIS_PAD_BUTTON_DOWN)){
        E.row=(E.row+((key&ORBIS_PAD_BUTTON_UP)?E.count-1:1))%E.count;
        confirm=-1;E.message[0]=0;return;
    }
    if(!(key&ORBIS_PAD_BUTTON_CROSS))return;
    int r=E.row;
    if(E.items[r].dir){
        if(depth==31 || strlen(folder)+strlen(E.items[r].path)>=sizeof folder-40){strcpy(E.message,"Путь слишком длинный");return;}
        if(!depth){store=ids[r];snprintf(folder,sizeof folder,"/%08X",store);parents[1]=UINT32_MAX;}
        else{strcat(folder,E.items[r].path);parents[depth+1]=ids[r];}
        depth++;
        if(!listing())stop_error();
    }else if(sending[0])strcpy(E.message,"Выберите папку назначения и нажмите OPTIONS / F9");
    else if(sizes[r]==UINT32_MAX)strcpy(E.message,"Телефон не сообщил размер файла; выберите другой файл");
    else if(confirm==r)take_file();
    else{
        confirm=r;
        snprintf(E.message,sizeof E.message,"X  Импорт MTP (%u байт), при отказе /data — USB    Круг  Отмена",sizes[r]);
    }
}
