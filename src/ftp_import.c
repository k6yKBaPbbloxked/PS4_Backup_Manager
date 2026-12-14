#include "ftp_import.h"
#include "backup_engine.h"
#include "fs_utils.h"
#include <stdio.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <sys/time.h>
#include <sys/socket.h>
#ifdef PS4_NATIVE_FS
#include <orbis/Net.h>
#define finish sceNetSocketClose
#define rx sceNetRecv
#define tx sceNetSend
#else
#include <unistd.h>
#include <arpa/inet.h>
#define finish close
#define rx recv
#define tx send
#endif

static int local_socket(unsigned port){
    struct timeval t={.tv_sec=2};
#ifdef PS4_NATIVE_FS
    static bool started;
    if(!started){sceNetInit();started=true;}
    int fd=sceNetSocket("BackupImport",ORBIS_NET_AF_INET,ORBIS_NET_SOCK_STREAM,0);
    if(fd<0)return -1;
    OrbisNetSockaddr sa={.len=sizeof sa,.sa_family=ORBIS_NET_AF_INET};
    uint16_t p=sceNetHtons((uint16_t)port);
    memcpy(sa.sa_data,&p,2);
    sa.sa_data[2]=127;sa.sa_data[5]=1;
    if(!sceNetSetsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof t) &&
       !sceNetSetsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof t) &&
       !sceNetConnect(fd,&sa,sizeof sa))return fd;
#else
    int fd=socket(AF_INET,SOCK_STREAM,0);
    if(fd<0)return -1;
    struct sockaddr_in sa={.sin_family=AF_INET,.sin_port=htons(port),.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    if(!setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof t) &&
       !setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof t) &&
       !connect(fd,(struct sockaddr *)&sa,sizeof sa))return fd;
#endif
    finish(fd);return -1;
}

typedef struct {
    int fd;
    size_t pos,used;
    time_t limit;
    char data[1024],line[1024];
} Control;

static int response(Control *c,const char *command){
    if(command){
        size_t left=strlen(command);
        while(left){
            int n=tx(c->fd,command,left,MSG_NOSIGNAL);
            if(n<=0)return -1;
            command+=n;left-=n;
        }
    }
    int first=0;
    for(int row=0;row<64;row++){
        size_t len=0;
        for(;;){
            if(c->pos==c->used){
                if(time(NULL)>=c->limit)return -1;
                int n=rx(c->fd,c->data,sizeof c->data,0);
                if(n<=0)return -1;
                c->used=n;c->pos=0;
            }
            char ch=c->data[c->pos++];
            if(ch=='\n')break;
            if(!ch || len>=sizeof c->line-1)return -1;
            c->line[len++]=ch;
        }
        c->line[len]=0;
        if(len<4 || strspn(c->line,"0123456789")!=3){if(first)continue;return -1;}
        int code=atoi(c->line);
        if(!first)first=code;
        if(code==first && (c->line[3]==' ' || c->line[3]=='\r'))return code;
        if(!row && c->line[3]!='-')return -1;
    }
    return -1;
}
static unsigned passive_port(const char *s){
    const char *p=strchr(s,'(');
    if(!p)return 0;
    unsigned values[6];
    p++;
    for(int i=0;i<6;i++){
        size_t len=strspn(p,"0123456789");
        if(!len || len>3 || p[len]!=(i==5?')':','))return 0;
        values[i]=atoi(p);if(values[i]>255)return 0;
        p+=len+1;
    }
    // Never connect to a server-supplied host.
    unsigned port=values[4]*256+values[5];
    return port>=1024 && port!=2121 ? port:0;
}
FtpListing ftp_listing;

static void add_line(char *line,size_t len){
    if(len && line[len-1]=='\r')len--;
    if(!len)return;
    if(len>=sizeof ftp_listing.rows[0] || ftp_listing.count==FTP_ROWS){
        ftp_listing.partial=true;return;
    }
    for(size_t i=0;i<len;i++)
        if((unsigned char)line[i]<32 || line[i]==127){ftp_listing.partial=true;return;}
    line[len]=0;
    if(!strcmp(line,".") || !strcmp(line,".."))return;
    strcpy(ftp_listing.rows[ftp_listing.count++],line);
}

static int login_import(Control *ctrl,const char **where){
    int code=-1;
    if(ctrl->fd<0)return code;
    *where="Приветствие";
    code=response(ctrl,NULL);
    if(code!=220)return code;
    *where="Анонимный вход";
    code=response(ctrl,"USER anonymous\r\n");
    if(code==331)code=response(ctrl,"PASS anonymous@localhost\r\n");
    if(code!=230)return code;
    *where=IMPORT_ROOT;
    code=response(ctrl,"CWD " IMPORT_ROOT "\r\n");
    if(code!=250)return code;
    return 0;
}
static int passive(Control *ctrl,const char **where){
    int code=-1;
    *where="PASV";
    code=response(ctrl,"PASV\r\n");
    if(code!=227)return -1;
    unsigned port=passive_port(ctrl->line);
    if(!port)return -1;
    *where="Канал данных";
    int data=local_socket(port);
    if(data<0){code=-1;return code;}
    return data;
}
bool ftp_import_list(char *status,size_t cap){
    memset(&ftp_listing,0,sizeof ftp_listing);
    DIR *dir=open_folder(IMPORT_ROOT);
    if(!dir){snprintf(status,cap,"Нет локального доступа к " IMPORT_ROOT);return false;}
    closedir(dir);
    Control c={.fd=local_socket(2121),.limit=time(NULL)+6};
    int data=-1,code=0;
    const char *stage="127.0.0.1:2121";
    bool ok=false;
    unsigned bytes=0;
    code=login_import(&c,&stage);
    if(code)goto done;
    for(int attempt=0;attempt<2;attempt++){
        data=passive(&c,&stage);
        if(data<0){code=-1;goto done;}
        stage="Чтение списка";
        code=response(&c,attempt?"LIST\r\n":"NLST\r\n");
        if(!attempt && (code==500 || code==502 || code==504)){
            finish(data);data=-1;continue;
        }
        if(code!=150 && code!=125)goto done;
        char block[4096],line[513];
        size_t used=0;
        ftp_listing.details=attempt!=0;
        for(;;){
            if(time(NULL)>=c.limit){code=-1;goto done;}
            int n=rx(data,block,sizeof block,0);
            if(n<0 || bytes+(unsigned)n>1024*1024){code=-1;goto done;}
            if(!n)break;
            bytes+=n;
            for(int i=0;i<n;i++){
                if(block[i]=='\n'){add_line(line,used);used=0;}
                else if(used<sizeof line)line[used++]=block[i];
            }
        }
        add_line(line,used);
        finish(data);data=-1;
        code=response(&c,NULL);
        ok=code==226 || code==250;
        break;
    }
done:
    if(data>=0)finish(data);
    if(c.fd>=0)finish(c.fd);
    if(!ok)ftp_listing.count=0;
    if(ok)snprintf(status,cap,"FTP   /   Строк: %d%s",ftp_listing.count,ftp_listing.partial?"   /   Список неполный":"");
    else if(code>0)snprintf(status,cap,"FTP   %s   /   Ответ %d",stage,code);
    else snprintf(status,cap,"FTP   %s   /   Нет ответа или ошибка сети",stage);
    return ok;
}

// Accept only a single name from the shared, locally readable exchange folder.
static const char *selected_file(int row){
    if(row<0 || row>=ftp_listing.count)return NULL;
    const char *name=ftp_listing.rows[row];
    if(ftp_listing.details){
        // UNIX LIST with permissions, link count, owner, group, size and date.
        if(*name!='-')return NULL;
        for(int i=0;i<8;i++){
            name=strchr(name,' ');
            if(!name)return NULL;
            while(*name==' ')name++;
        }
    }
    if(!strncmp(name,IMPORT_ROOT "/",sizeof IMPORT_ROOT))name+=sizeof IMPORT_ROOT;
    else if(!strncmp(name,"./",2))name+=2;
    if(!*name || *name=='.' || *name=='-' || strlen(name)>255 ||
       strpbrk(name,"/\\:*?[]\r\n") || strchr(name,255))return NULL;
    return name;
}

bool ftp_copy(int row,char *status,size_t cap,FtpProgress progress){
    const char *name=selected_file(row);
    if(!name){snprintf(status,cap,"Выберите обычный файл в папке обмена");return false;}
    char path[512],dir[128]={0},temp[160],cmd[280];
    snprintf(path,sizeof path,IMPORT_ROOT "/%s",name);
    struct stat st;
    int src=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    int dst=-1,data=-1,code=0;
    Control c={.fd=-1};
    bool ok=false,created=false,staged=false;
    const char *stage="Нужен локально доступный файл из папки обмена";
    if(src<0 || file_info(src,&st) || !S_ISREG(st.st_mode) || st.st_size<0)goto done;
    uint64_t total=st.st_size,done_bytes=0;
    uint64_t free_bytes=get_free_space(IMPORT_ROOT);
    if(!errno && free_bytes<total+(1ULL<<30)){stage="Недостаточно места с резервом 1 ГБ";goto done;}
    stage="Не удалось создать папку копии";
    for(unsigned i=1;i<=9999;i++){
        snprintf(dir,sizeof dir,IMPORT_ROOT "/FTP_%04u",i);
        if(!mkdir(dir,0700)){created=true;break;}
        if(errno!=EEXIST)goto done;
    }
    if(!created)goto done;
    snprintf(temp,sizeof temp,"%s/.partial",dir);
    snprintf(path,sizeof path,"%s/%s",dir,name);
    dst=open(temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(dst<0){stage="Не удалось создать временный файл";goto done;}
    staged=true;
    stage="Нет соединения с 127.0.0.1:2121";
    c.fd=local_socket(2121);c.limit=time(NULL)+8;
    code=login_import(&c,&stage);
    if(code)goto done;
    stage="Двоичный режим";
    code=response(&c,"TYPE I\r\n");
    if(code!=200)goto done;
    code=0;
    data=passive(&c,&stage);
    if(data<0)goto done;
    stage="Сервер не отдал файл";
    snprintf(cmd,sizeof cmd,"RETR %s\r\n",name);
    code=response(&c,cmd);
    if(code!=150 && code!=125)goto done;
    code=0;
    static unsigned char block[65536],local[65536];
    for(;;){
        if(progress && !progress(done_bytes,total)){stage="Отменено";goto done;}
        int n=rx(data,block,sizeof block,0);
        if(n<0){stage="Обрыв соединения";goto done;}
        if(!n)break;
        stage="Содержимое FTP и локального файла различается";
        if((uint64_t)n>total-done_bytes)goto done;
        for(int pos=0;pos<n;){
            ssize_t got=read(src,local+pos,n-pos);
            if(got<=0)goto done;
            pos+=got;
        }
        if(memcmp(local,block,n))goto done;
        stage="Ошибка записи на диск";
        for(int pos=0;pos<n;){
            ssize_t written=write(dst,block+pos,n-pos);
            if(written<=0)goto done;
            pos+=written;
        }
        done_bytes+=n;
    }
    finish(data);data=-1;
    stage="Размер не совпал";
    if(done_bytes!=total || read(src,local,1)!=0)goto done;
    c.limit=time(NULL)+4;
    stage="Сервер не подтвердил передачу";
    code=response(&c,NULL);
    if(code!=226 && code!=250)goto done;
    code=0;
    stage="Ошибка завершения записи";
    int err=close(dst);dst=-1;
    if(err || rename(temp,path))goto done;
    ok=true;
done:
    if(src>=0)close(src);
    if(dst>=0)close(dst);
    if(data>=0)finish(data);
    if(c.fd>=0)finish(c.fd);
    if(ok)snprintf(status,cap,"Копия проверена   /   %s/",dir);
    else{
        if(staged && unlink(temp))stage="Не удалось удалить временный файл .partial";
        if(created)rmdir(dir);
        if(code>0)snprintf(status,cap,"FTP   %s   /   %d",stage,code);
        else snprintf(status,cap,"FTP   %s",stage);
    }
    return ok;
}
