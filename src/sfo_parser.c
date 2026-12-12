#include "sfo_parser.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;             // 0x46535000 ("\0PSF")
    uint32_t version;
    uint32_t key_table_offset;
    uint32_t data_table_offset;
    uint32_t entry_count;
} SfoHeader;

typedef struct {
    uint16_t key_offset;
    uint16_t format;            // 0x0204 = UTF-8
    uint32_t data_len;
    uint32_t data_max_len;
    uint32_t data_offset;
} SfoEntry;
#pragma pack(pop)

bool sfo_read_string(const char *sfo_path, const char *key, char *out_val, size_t max_len) {
    if (!out_val || max_len == 0) return false;

    FILE *f = fopen(sfo_path, "rb");
    if (!f) return false;

    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (file_size < (long)sizeof(SfoHeader) || file_size > 4 * 1024 * 1024) {
        fclose(f);
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)file_size);
    if (!buf) {
        fclose(f);
        return false;
    }

    if (fread(buf, 1, (size_t)file_size, f) != (size_t)file_size) {
        free(buf);
        fclose(f);
        return false;
    }
    fclose(f);

    SfoHeader *hdr = (SfoHeader *)buf;
    if (hdr->magic != 0x46535000) {
        free(buf);
        return false;
    }

    size_t entries_end = sizeof(SfoHeader) + (size_t)hdr->entry_count * sizeof(SfoEntry);
    if (entries_end > hdr->key_table_offset ||
        hdr->key_table_offset > hdr->data_table_offset ||
        hdr->data_table_offset > (size_t)file_size) {
        free(buf);
        return false;
    }

    SfoEntry *entries = (SfoEntry *)(buf + sizeof(SfoHeader));
    bool found = false;

    for (uint32_t i = 0; i < hdr->entry_count; i++) {
        size_t k_pos = (size_t)hdr->key_table_offset + entries[i].key_offset;
        size_t d_pos = (size_t)hdr->data_table_offset + entries[i].data_offset;
        if (k_pos >= hdr->data_table_offset || d_pos >= (size_t)file_size) continue;
        if (!memchr(buf + k_pos, '\0', hdr->data_table_offset - k_pos)) continue;

        const char *entry_key = (const char *)(buf + k_pos);
        if (strcmp(entry_key, key) == 0 && entries[i].format == 0x0204) {
            size_t copy_len = entries[i].data_len;
            if (copy_len > (size_t)file_size - d_pos) continue;
            if (copy_len >= max_len) {
                copy_len = max_len - 1;
            }
            memcpy(out_val, buf + d_pos, copy_len);
            out_val[copy_len] = '\0';
            found = true;
            break;
        }
    }

    free(buf);
    return found;
}
