#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define PATH_CAP 896
#define PICK_MAX 2048
typedef struct { char path[PATH_CAP]; bool dir; int error; uint64_t size; } Item;
typedef struct {
    bool open, mark, incomplete;
    char cwd[PATH_CAP], message[192];
    const char *hint;
    int row, count, picked;
    Item items[PICK_MAX];
    char paths[PICK_MAX][PATH_CAP];
} Explorer;
extern Explorer explorer;
void browse(const char *path);
void browse_key(uint32_t pressed);
bool marked(const char *path);
unsigned custom_file_count(void);
unsigned custom_entry_count(void);
bool custom_walk(const char *slot, uint64_t *bytes, uint64_t total);
void custom_json(FILE *out);
