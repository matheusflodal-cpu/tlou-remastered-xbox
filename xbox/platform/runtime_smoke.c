/* SPDX-License-Identifier: GPL-2.0-or-later */
/* First original loader component and cross-ABI tests linked into the UWP host.
 * All arguments and guest functions are synthetic; no game data is involved. */
#include "cpu_check.h"
#include "guest.h"
#include <stddef.h>

int tlou_probe_cpu(char *missing, size_t capacity) {
    return cpu_missing_features(cpu_feature_words(), missing, capacity);
}
static uint64_t host_callback(uint64_t a, uint64_t b, uint64_t c, uint64_t d,
                              uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h;
}
int tlou_probe_abi(void) {
    uint64_t (GUEST_ABI *volatile call_guest)(uint64_t,uint64_t,uint64_t,uint64_t,
                                             uint64_t,uint64_t,uint64_t,uint64_t)=guest_int;
    if (call_guest(1,2,3,4,5,6,7,8)!=204) return 1;
    if (guest_float(1,2,3,4,5,6,7,8,9,10)!=385.0) return 2;
    if (guest_callback(host_callback)!=137) return 3;
    return 0;
}

/* Exercise the original region-lock algorithm with a queued writer.
 * Keep the test bounded; static storage remains valid if a failing writer
 * does not exit before the timeout. No guest or proprietary data. */
#define TLOU_UWP 1
#include "rwlock_rp.h"
static RpLock region_test_lock = RP_LOCK_INITIALIZER;
static volatile LONG region_writer_entered;
static DWORD WINAPI region_writer(void *unused) {
    (void)unused;
    rp_write_lock(&region_test_lock);
    InterlockedExchange(&region_writer_entered, 1);
    rp_write_unlock(&region_test_lock);
    return 0;
}
int tlou_probe_region_lock(void) {
    rp_read_lock(&region_test_lock);
    HANDLE writer = CreateThread(NULL, 0, region_writer, NULL, 0, NULL);
    if (!writer) { rp_read_unlock(&region_test_lock); return 1; }
    ULONGLONG start = GetTickCount64();
    while (!__atomic_load_n(&region_test_lock.waiters, __ATOMIC_SEQ_CST) &&
           GetTickCount64() - start < 2000) Sleep(1);
    int result = 0;
    if (!__atomic_load_n(&region_test_lock.waiters, __ATOMIC_SEQ_CST)) result = 2;
    else if (rp_try_read_lock(&region_test_lock)) result = 3;
    else {
        if (InterlockedCompareExchange(&region_writer_entered, 0, 0)) result = 4;
        rp_read_unlock(&region_test_lock);
    }
    rp_read_unlock(&region_test_lock);
    if (WaitForSingleObjectEx(writer, 2000, FALSE) != WAIT_OBJECT_0 ||
        !InterlockedCompareExchange(&region_writer_entered, 0, 0)) result = 5;
    CloseHandle(writer);
    return result;
}
