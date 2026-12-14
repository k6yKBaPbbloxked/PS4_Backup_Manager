#pragma once
#include <stdbool.h>
#include <stddef.h>
// Check the shared import directory only. No path, host or credential inputs.
bool ftp_import_list(char *status,size_t cap);
#define FTP_ROWS 256
typedef struct {
    int count;
    bool partial,details;
    char rows[FTP_ROWS][512];
} FtpListing;
extern FtpListing ftp_listing;
#include <stdint.h>
typedef bool (*FtpProgress)(uint64_t done,uint64_t total);
bool ftp_copy(int row,char *status,size_t cap,FtpProgress progress);
