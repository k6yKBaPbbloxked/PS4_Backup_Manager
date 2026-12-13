#include "system_access.h"
#include "jailbreak.h"
#include "kernelrw.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int mode, reads, prepares, sets;
static struct jbc_cred active, initial;
uintptr_t jbc_krw_get_td(void) {
    return mode == 1 ? 0x1234 : 0xffff800000001000ULL;
}
int jbc_get_cred(struct jbc_cred *cred) {
    ++reads;
    if ((mode == 2 && reads == 1) || (mode == 7 && reads == 2)) return -1;
    *cred = active;
    if ((mode == 5 || mode == 6) && reads == 2) cred->rdir = 123;
    return 0;
}
int jbc_jailbreak_cred(struct jbc_cred *cred) {
    ++prepares;
    if (mode == 3) return -1;
    memset(cred, 0, sizeof(*cred));
    cred->prison = 0xffff800000002000ULL;
    cred->cdir = cred->rdir = cred->jdir = 0xffff800000003000ULL;
    cred->sceProcCap = cred->sonyCred = UINT64_MAX;
    cred->sceProcType = 0x3801000000000013ULL;
    return 0;
}
int jbc_set_cred(const struct jbc_cred *cred) {
    ++sets;
    active = *cred; /* Even failed application may have changed credentials. */
    if (mode == 4 && sets == 1) return -1;
    if (mode == 6 && sets == 2) return -1;
    return 0;
}
int main(void) {
    int expected[] = {SYSTEM_ACCESS_OK, SYSTEM_ACCESS_UNAVAILABLE,
        SYSTEM_ACCESS_READ_FAILED, SYSTEM_ACCESS_PREPARE_FAILED,
        SYSTEM_ACCESS_APPLY_FAILED, SYSTEM_ACCESS_VERIFY_FAILED,
        SYSTEM_ACCESS_ROLLBACK_FAILED, SYSTEM_ACCESS_VERIFY_FAILED};
    for (mode = 0; mode < 8; ++mode) {
        memset(&initial, 0, sizeof(initial));
        initial.uid = 1000; initial.rdir = 42; initial.prison = 24;
        active = initial; reads = prepares = sets = 0;
        assert(system_access_init() == expected[mode]);
        if (mode == 0) { assert(sets == 1 && reads == 2); assert(active.uid == 0); }
        if (mode == 1) assert(reads == 0 && prepares == 0 && sets == 0);
        if (mode == 2) assert(prepares == 0 && sets == 0);
        if (mode == 3) assert(sets == 0);
        if (mode >= 4) { assert(sets == 2); assert(memcmp(&active, &initial, sizeof(active)) == 0); }
        assert(system_access_message(expected[mode])[0]);
    }
    puts("PASS: libjbc integration success, unavailable API, stage failures, verification and rollback");
}
