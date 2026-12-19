#pragma once
#include <stddef.h>
// Returns a candidate path only after checking PKG magic and this app's content ID.
int update_pkg_find(char *out,size_t cap);
int update_pkg_install(const char *path);
// Fetch the latest GitHub release, verify its published SHA-256, then stage it.
// 1: staged, 0: already staged, 2: current version, negative: error. Does not install.
int update_pkg_download(char *out,size_t cap);
// Cache the packaged CA roots before libjbc can change the /app0 view.
int update_trust_prepare(void);

#ifndef UPDATE_DIR1
#define UPDATE_DIR1 "/data/pkg"
#endif
#ifndef UPDATE_DIR2
#define UPDATE_DIR2 "/data/nexHEN/pkgs"
#endif
