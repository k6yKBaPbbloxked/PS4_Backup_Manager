#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct { uint32_t h[8]; uint64_t len; unsigned char buf[64]; } Sha256;
void sha_init(Sha256 *s);
void sha_add(Sha256 *s,const void *data,size_t len);
void sha_end(Sha256 *s,unsigned char out[32]);
void tree_start(const char *root);
void tree_reset(void);
bool tree_record(const char *path,Sha256 *file);
bool tree_read(const char *path,uint64_t size,unsigned char *digest,
               bool (*progress)(const char *,uint64_t,uint64_t));
bool tree_end(char hex[65]);
