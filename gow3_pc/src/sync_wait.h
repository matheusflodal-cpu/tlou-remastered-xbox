/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Wait with the caller's registry mutex held. Deadlines are absolute UTC.
 * Return host errno here, translating to guest errors at the ABI boundary. */
#ifndef TLOU_SYNC_WAIT_H
#define TLOU_SYNC_WAIT_H
#include "rwlock_rp.h"
#include <time.h>
#include <stdint.h>
static inline int host_queue_init(RpWaitCondition *q) {
#ifdef TLOU_UWP
    InitializeConditionVariable(q);
    return 0;
#else
    return pthread_cond_init(q,NULL);
#endif
}
static inline void host_queue_destroy(RpWaitCondition *q) {
#ifndef TLOU_UWP
    if (pthread_cond_destroy(q)) abort();
#else
    (void)q; /* CONDITION_VARIABLE has no release operation. */
#endif
}
static inline void host_wake_one(RpWaitCondition *q) {
#ifdef TLOU_UWP
    WakeConditionVariable(q);
#else
    pthread_cond_signal(q);
#endif
}
static inline int host_queue_wait(RpWaitCondition *q,RpWaitMutex *guard,const struct timespec *end) {
    if (!end) { rp_wait_sleep(q,guard); return 0; }
#ifdef TLOU_UWP
    for (;;) {
        struct timespec now;
        if (timespec_get(&now,TIME_UTC)!=TIME_UTC) return EINVAL;
        if (end->tv_sec<now.tv_sec ||
            (end->tv_sec==now.tv_sec && end->tv_nsec<=now.tv_nsec)) return ETIMEDOUT;
        /* Bound the subtraction before conversion for very distant deadlines. */
        DWORD ms=60000;
        if (end->tv_sec-now.tv_sec<60) {
            int64_t ns=(end->tv_sec-now.tv_sec)*INT64_C(1000000000)+end->tv_nsec-now.tv_nsec;
            ms=(DWORD)((ns+999999)/1000000);
        }
        if (SleepConditionVariableSRW(q,guard,ms,0)) return 0;
        if (GetLastError()!=ERROR_TIMEOUT) return EINVAL;
    }
#else
    return pthread_cond_timedwait(q,guard,end);
#endif
}
#endif
