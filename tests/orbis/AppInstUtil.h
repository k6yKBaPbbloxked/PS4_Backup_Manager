#pragma once
#include <stdint.h>
int32_t sceAppInstUtilInitialize(void);
int32_t sceAppInstUtilTerminate(void);
int32_t sceAppInstUtilGetTitleIdFromPkg(const char*,char*,int32_t*);
int32_t sceAppInstUtilAppInstallPkg(const char*,void*);
