#define TEST_NATIVE_STAT
#include "../src/fs_utils.c"
#include <assert.h>
int main(void){
    unsigned char record[120]={0};
    uint16_t mode=S_IFREG|0644, links=2;
    int64_t bytes=5368709123LL, blocks=42;
    memcpy(record+8,&mode,2);memcpy(record+10,&links,2);
    memcpy(record+72,&bytes,8);memcpy(record+80,&blocks,8);
    struct stat s;
    decode_ps4_stat(record,&s);
    assert(s.st_size==bytes && s.st_mode==mode);
    puts("PASS: PS4 stat fixture, 64-bit file size distinct from block count");
}
