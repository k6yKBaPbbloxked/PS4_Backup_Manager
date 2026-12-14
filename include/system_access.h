#ifndef SYSTEM_ACCESS_H
#define SYSTEM_ACCESS_H
enum {
    SYSTEM_ACCESS_OK = 0,
    SYSTEM_ACCESS_UNAVAILABLE = -1,
    SYSTEM_ACCESS_READ_FAILED = -2,
    SYSTEM_ACCESS_PREPARE_FAILED = -3,
    SYSTEM_ACCESS_APPLY_FAILED = -4,
    SYSTEM_ACCESS_VERIFY_FAILED = -5,
    SYSTEM_ACCESS_ROLLBACK_FAILED = -6
};
int system_access_init(void);
const char *system_access_message(int result);
#endif
