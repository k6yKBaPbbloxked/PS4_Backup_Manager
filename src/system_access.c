#include "system_access.h"
#include "jailbreak.h"
#include "kernelrw.h"

/* Keep libjbc's private FreeBSD typedefs out of application SDK headers. */
int system_access_init(void) {
    uintptr_t td = jbc_krw_get_td();
    /* Unsupported syscall 11 leaves a userspace function address in upstream
       kcall's output. Reject it before walking kernel structures. */
    if (td < 0xffff800000000000ULL || td >= 0xffffffff00000000ULL)
        return SYSTEM_ACCESS_UNAVAILABLE;
    struct jbc_cred original = {0}, elevated = {0}, actual = {0};
    if (jbc_get_cred(&original)) return SYSTEM_ACCESS_READ_FAILED;
    elevated = original;
    if (jbc_jailbreak_cred(&elevated)) return SYSTEM_ACCESS_PREPARE_FAILED;
    int result = SYSTEM_ACCESS_OK;
    if (jbc_set_cred(&elevated)) result = SYSTEM_ACCESS_APPLY_FAILED;
    else if (jbc_get_cred(&actual) || actual.uid != 0 || actual.ruid != 0 ||
             actual.svuid != 0 || actual.rgid != 0 || actual.svgid != 0 ||
             actual.prison != elevated.prison || actual.rdir != elevated.rdir ||
             actual.jdir != elevated.jdir || actual.cdir != elevated.cdir ||
             actual.sceProcCap != elevated.sceProcCap ||
             actual.sceProcType != elevated.sceProcType || actual.sonyCred != elevated.sonyCred)
        result = SYSTEM_ACCESS_VERIFY_FAILED;
    if (result && jbc_set_cred(&original)) return SYSTEM_ACCESS_ROLLBACK_FAILED;
    return result;
}

const char *system_access_message(int result) {
    switch (result) {
    case SYSTEM_ACCESS_OK: return "права применены и проверены";
    case SYSTEM_ACCESS_UNAVAILABLE: return "kernel API недоступен";
    case SYSTEM_ACCESS_READ_FAILED: return "ошибка чтения прав";
    case SYSTEM_ACCESS_PREPARE_FAILED: return "ошибка подготовки прав";
    case SYSTEM_ACCESS_APPLY_FAILED: return "ошибка применения прав; выполнен откат";
    case SYSTEM_ACCESS_VERIFY_FAILED: return "права не подтверждены; выполнен откат";
    case SYSTEM_ACCESS_ROLLBACK_FAILED: return "ошибка отката прав; перезапустите приложение";
    default: return "неизвестный результат";
    }
}
