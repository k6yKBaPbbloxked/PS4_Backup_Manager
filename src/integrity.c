#include <errno.h>
#include "integrity.h"
#include "ui_fb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rr(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
static void block(Sha256 *s,const unsigned char *p){
    static const uint32_t k[64]={
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64],a=s->h[0],b=s->h[1],c=s->h[2],d=s->h[3],e=s->h[4],f=s->h[5],g=s->h[6],h=s->h[7];
    for(int i=0;i<16;i++,p+=4) w[i]=((uint32_t)p[0]<<24)|(p[1]<<16)|(p[2]<<8)|p[3];
    for(int i=16;i<64;i++){
        uint32_t x=w[i-15],y=w[i-2];
        w[i]=w[i-16]+(rr(x,7)^rr(x,18)^(x>>3))+w[i-7]+(rr(y,17)^rr(y,19)^(y>>10));
    }
    for(int i=0;i<64;i++){
        uint32_t t=h+(rr(e,6)^rr(e,11)^rr(e,25))+((e&f)^(~e&g))+k[i]+w[i];
        uint32_t u=(rr(a,2)^rr(a,13)^rr(a,22))+((a&b)^(a&c)^(b&c));
        h=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;
    }
    s->h[0]+=a;s->h[1]+=b;s->h[2]+=c;s->h[3]+=d;
    s->h[4]+=e;s->h[5]+=f;s->h[6]+=g;s->h[7]+=h;
}
void sha_init(Sha256 *s){
    *s=(Sha256){.h={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}};
}
void sha_add(Sha256 *s,const void *data,size_t len){
    const unsigned char *p=data;
    while(len){
        size_t used=s->len%64,n=64-used;
        if(n>len)n=len;
        if(n==64)block(s,p);
        else{memcpy(s->buf+used,p,n);if(used+n==64)block(s,s->buf);}
        s->len+=n;p+=n;len-=n;
    }
}
void sha_end(Sha256 *s,unsigned char out[32]){
    unsigned char pad[72]={128};
    size_t n=64-((s->len+8)%64);
    for(int i=0;i<8;i++)pad[n+7-i]=(s->len*8)>>(8*i);
    sha_add(s,pad,n+8);
    for(int i=0;i<32;i++)out[i]=s->h[i/4]>>(24-8*(i%4));
}

// One SHA256(relative path || NUL || SHA256(bytes)) per physical file.
// Sort binary digests so directory enumeration order does not affect the result.
static unsigned char (*records)[32];
static size_t count,capacity,offset;
void tree_reset(void){free(records);records=NULL;count=capacity=offset=0;}
void tree_start(const char *root){tree_reset();offset=strlen(root)+1;}
bool tree_record(const char *path,Sha256 *file){
    if(!offset)return true;
    if(strlen(path)<=offset)return false;
    if(count==capacity){
        size_t more=capacity?capacity*2:128;
        if(more<=capacity || more>SIZE_MAX/32)return false;
        void *r=realloc(records,more*32);
        if(!r)return false;
        records=r;capacity=more;
    }
    unsigned char hash[32];
    sha_end(file,hash);
    sha_init(file);
    sha_add(file,path+offset,strlen(path+offset)+1);
    sha_add(file,hash,32);
    sha_end(file,records[count++]);
    return true;
}
bool tree_read(const char *path,uint64_t size,unsigned char *digest,
               bool (*progress)(const char *,uint64_t,uint64_t)){
    if(!offset)return true;
    static unsigned char buf[256*1024];
    FILE *f=fopen(path,"rb");
    if(!f)return false;
    Sha256 s;sha_init(&s);
    size_t n;
    while((n=fread(buf,1,sizeof buf,f))){
        sha_add(&s,buf,n);
        if(progress && !progress("Проверка SHA-256",s.len,size)){fclose(f);errno=ECANCELED;return false;}
        if(!progress && s.len%(32u*1024*1024)==0)ui_set_progress(NULL,"Проверка SHA-256",s.len,size);
    }
    bool ok=!ferror(f) && s.len==size;
    if(digest && ok){Sha256 copy=s;sha_end(&copy,digest);}
    return fclose(f)==0 && ok && tree_record(path,&s);
}
static int compare(const void *a,const void *b){return memcmp(a,b,32);}
bool tree_end(char hex[65]){
    if(!count){tree_reset();return false;}
    qsort(records,count,32,compare);
    Sha256 s;unsigned char result[32];sha_init(&s);
    sha_add(&s,records,count*32);sha_end(&s,result);
    for(int i=0;i<32;i++)snprintf(hex+2*i,3,"%02x",result[i]);
    tree_reset();return true;
}
