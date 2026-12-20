#include "backup_engine.h"
#include "fs_utils.h"
#include "integrity.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

// Keep original spelling for case-sensitive storage. The UI lists VIEW_LIMIT
// rows but the streaming reader uses the complete directory snapshot.
typedef struct {
    char name[20];
    uint64_t bytes;
    dev_t device;
    ino_t inode;
} Volume;
static Volume volumes[10000];
static char current_folder[896];
static int last;
static int part_index(const char *name){
    if(!strcasecmp(name,"archive.dat"))return 0;
    if(strncasecmp(name,"archive",7))return -1;
    const char *p=name+7;
    if(*p=='_')p++;
    size_t n=strspn(p,"0123456789");
    if(!n || n>4 || strcasecmp(p+n,".dat"))return -1;
    int index=0;
    for(size_t i=0;i<n;++i)index=index*10+p[i]-'0';
    return index?index:-1;
}

static int open_part(const Volume *v){
    char path[1024];
    if(snprintf(path,sizeof path,"%s/%s",current_folder,v->name)>=(int)sizeof path){
        errno=ENAMETOOLONG;return -1;
    }
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return -1;
    struct stat st;
    if(file_info(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<0 ||
       (uint64_t)st.st_size!=v->bytes || v->device!=st.st_dev || v->inode!=st.st_ino){
        close(fd);errno=EIO;return -1;
    }
    return fd;
}
static uint64_t le64(const unsigned char *p){
    uint64_t x=0;
    for(int i=7;i>=0;i--)x=(x<<8)|p[i];
    return x;
}
// Read only the public 48-byte descriptor. It is not an authenticity check.
static enum StockHeader inspect_header(StockSummary *s){
    if(!s->has_start)return STOCK_NO_START;
    unsigned char h[48];
    if(volumes[0].bytes<sizeof h)return STOCK_SHORT;
    int fd=open_part(&volumes[0]);
    size_t used=0;
    while(fd>=0 && used<sizeof h){
        ssize_t n=read(fd,h+used,sizeof h-used);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)break;
        used+=(size_t)n;
    }
    if(fd>=0)close(fd);
    if(used!=sizeof h){s->unreadable++;strcpy(s->issue,volumes[0].name);return STOCK_INVALID;}
    if(memcmp(h,"SCECAF\0\0",8) || le64(h+8)!=1 || le64(h+16)!=1)return STOCK_UNKNOWN;
    uint64_t count=le64(h+24),start=le64(h+32),size=le64(h+40);
    if(!count || count>(UINT64_MAX-80)/112 || start!=80+112*count || size<start)
        return STOCK_INVALID;
    s->segments=count;s->declared=size;
    return STOCK_CAF;
}

bool stock_inspect(const char *path,StockSummary *s){
    current_folder[0]=0;
    if(!path || !s || !*path){errno=EINVAL;return false;}
    if(strlen(path)>=sizeof s->folder){errno=ENAMETOOLONG;return false;}
    char folder[sizeof s->folder];
    strcpy(folder,path);
    struct stat st;
    int selected=-1;
    if(readable_info(folder,&st))return false;
    if(S_ISREG(st.st_mode)){
        char *name=strrchr(folder,'/');
        selected=part_index(name?name+1:folder);
        if(selected<0){errno=EINVAL;return false;}
        if(!name)strcpy(folder,".");
        else if(name==folder)name[1]=0;
        else *name=0;
    }else if(!S_ISDIR(st.st_mode)){errno=EINVAL;return false;}
    DIR *dir=open_folder(folder);
    if(!dir)return false;
    memset(volumes,0,sizeof volumes);
    memset(s,0,sizeof *s);
    strcpy(s->folder,folder);
    last=-1;
    int error=0;
    for(;;){
        errno=0;
        struct dirent *entry=readdir(dir);
        if(!entry){error=errno;break;}
        int index=part_index(entry->d_name);
        if(index<0)continue;
        Volume *v=&volumes[index];
        if(v->name[0]){error=EEXIST;break;}
        strcpy(v->name,entry->d_name);
        if(index>last)last=index;
        char full[1024];
        snprintf(full,sizeof full,"%s/%s",folder,v->name);
        if(readable_info(full,&st) || !S_ISREG(st.st_mode) || st.st_size<=0){
            if(!s->unreadable)strcpy(s->issue,v->name);
            s->unreadable++;
            continue;
        }
        v->bytes=(uint64_t)st.st_size;
        v->device=st.st_dev;v->inode=st.st_ino;
        if(v->bytes>UINT64_MAX-s->bytes){error=EOVERFLOW;break;}
        s->bytes+=v->bytes;
        s->parts++;
    }
    closedir(dir);
    if(error){errno=error;return false;}
    if(!s->parts){errno=s->unreadable?EIO:ENOENT;return false;}
    if(selected>=0 && !volumes[selected].bytes){errno=EIO;return false;}
    view_begin();
    for(int i=0;i<=last;i++){
        Volume *v=&volumes[i];
        if(!v->name[0]){
            if(!s->missing)s->first_missing=(unsigned)i;
            s->missing++;
        }
        if(!v->bytes)continue;
        if(i==selected && view.count<VIEW_LIMIT)s->selected=view.count;
        view_add("",v->name,v->bytes);
    }
    view.active=false;
    strcpy(current_folder,folder);
    s->has_start=volumes[0].bytes>0;
    s->header=inspect_header(s);
    return true;
}

static bool scan_part(Sha256 *sha,const Volume *v,uint64_t *done,uint64_t total,StockProgress progress){
    static unsigned char buf[256*1024];
    int fd=open_part(v);
    if(fd<0)return false;
    int error=0;
    uint64_t left=v->bytes;
    while(left){
        if(progress && !progress(v->name,*done,total)){error=ECANCELED;break;}
        size_t want=left>sizeof buf?sizeof buf:(size_t)left;
        ssize_t n=read(fd,buf,want);
        if(n<0 && errno==EINTR)continue;
        if(n<=0){error=n<0?errno:EIO;break;}
        sha_add(sha,buf,(size_t)n);
        *done+=(size_t)n;left-=(size_t)n;
    }
    if(!error && read(fd,buf,1)!=0)error=EIO;
    if(close(fd) && !error)error=EIO;
    if(error){errno=error;return false;}
    return true;
}

bool stock_read(StockSummary *s,int row,StockProgress progress){
    if(!s){errno=EINVAL;return false;}
    s->digest[0]=0;
    if(!current_folder[0] || strcmp(s->folder,current_folder) || row < -1 || row>=view.count){
        errno=EINVAL;return false;
    }
    int first=0,end=last;
    uint64_t total=s->bytes,done=0;
    if(row>=0){
        first=end=part_index(view.rows[row].path);
        if(first<0 || strcmp(view.rows[row].path,volumes[first].name)){errno=EINVAL;return false;}
        total=volumes[first].bytes;
    }else if(s->missing || s->unreadable || !s->has_start ||
             (s->header==STOCK_CAF && s->declared!=total)){
        errno=EINVAL;return false;
    }
    Sha256 sha;sha_init(&sha);
    for(int i=first;i<=end;i++){
        if(!scan_part(&sha,&volumes[i],&done,total,progress)){
            strcpy(s->issue,volumes[i].name);
            return false;
        }
    }
    if(!total || done!=total){errno=EIO;return false;}
    unsigned char hash[32];sha_end(&sha,hash);
    for(int i=0;i<32;i++)snprintf(s->digest+2*i,3,"%02x",hash[i]);
    if(progress)progress(volumes[end].name,done,total);
    return true;
}
