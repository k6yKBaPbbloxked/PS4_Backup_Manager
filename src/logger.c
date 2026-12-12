#include "logger.h"
#include "ui_fb.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>

extern int sceKernelLoadStartModule(const char *name, size_t argc, const void *argv, unsigned int flags, void *opt, int *res);
extern int sceKernelDlsym(int handle, const char *symbol, void **addrp);

typedef int (*pfn_sceSysUtilSendSystemNotificationWithText)(int messageType, const char *message);
static pfn_sceSysUtilSendSystemNotificationWithText fn_Notify = NULL;
static int g_sysutil_checked = 0;

static FILE *g_log_file = NULL;

void notify_ps4(const char *fmt, ...) {
    if (!g_sysutil_checked) {
        g_sysutil_checked = 1;
        int mod = sceKernelLoadStartModule("/system/common/lib/libSceSysUtil.sprx", 0, NULL, 0, NULL, NULL);
        if (mod >= 0) {
            sceKernelDlsym(mod, "sceSysUtilSendSystemNotificationWithText", (void **)&fn_Notify);
        }
    }

    char buf[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    if (fn_Notify) {
        fn_Notify(222, buf);
    }
}

void log_init(const char *store) {
    char path[512];
    snprintf(path, sizeof(path), "%s/pkg_backup.log", store);
    g_log_file = fopen(path, "a");
    log_msg("Начало экспорта");
}

static char latest[1024];
const char *last_log(void) { return latest; }

void log_msg(const char *fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    snprintf(latest,sizeof latest,"%s",buf);
    printf("[PKG_BACKUP] %s\n", buf);
    ui_add_log(buf);

    if (g_log_file) {
        time_t now = time(NULL);
        struct tm *t = localtime(&now);
        fprintf(g_log_file, "[%04d-%02d-%02d %02d:%02d:%02d] %s\n",
                t ? (t->tm_year + 1900) : 2026,
                t ? (t->tm_mon + 1) : 1,
                t ? t->tm_mday : 1,
                t ? t->tm_hour : 0,
                t ? t->tm_min : 0,
                t ? t->tm_sec : 0,
                buf);
        fflush(g_log_file);
    }
}

void log_close(void) {
    if (g_log_file) {
        log_msg("Конец сеанса экспорта");
        fclose(g_log_file);
        g_log_file = NULL;
    }
}
