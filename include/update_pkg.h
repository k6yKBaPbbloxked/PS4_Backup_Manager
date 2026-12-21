#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifndef UPDATE_DIR1
#define UPDATE_DIR1 "/data/pkg"
#endif
#ifndef UPDATE_DIR2
#define UPDATE_DIR2 "/data/nexHEN/pkgs"
#endif
#ifndef UPDATE_BASE
#define UPDATE_BASE "/user/app/CUSA99001/app.pkg"
#endif

typedef struct {
    char path[160], digest[65], base[65], version[6];
    uint64_t size;
    bool patch;
} UpdateOffer;

// Only install from an offer verified during this request.
int update_pkg_install(const UpdateOffer *offer);
// 1 downloaded, 0 already staged, 2 current, negative on failure.
int update_pkg_download(UpdateOffer *offer,bool force_full);
int update_trust_prepare(void);
bool update_matches(const char *path,uint64_t size,const char *digest);
bool update_base_matches(const char *digest);
bool update_identity(const char *path,const UpdateOffer *offer);
