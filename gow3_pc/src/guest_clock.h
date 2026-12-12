/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TLOU_GUEST_CLOCK_H
#define TLOU_GUEST_CLOCK_H
#include <stdint.h>
typedef struct { int64_t sec, nsec; } GuestTimespec;
typedef struct { int64_t sec, usec; } GuestTimeval;
typedef struct { int32_t minuteswest, dsttime; } GuestTimezone;
enum GuestClockKind {
    GUEST_INVALID, GUEST_REALTIME, GUEST_MONOTONIC, GUEST_SECOND,
    GUEST_THREAD_CPU, GUEST_PROCESS_CPU, GUEST_ELAPSED
};
/* Guest IDs are not host clockid_t values. Network clocks follow the PC
 * runtime's offline monotonic clock policy. */
static inline enum GuestClockKind guest_clock_kind(uint32_t id) {
    switch (id) {
    case 0: case 9: case 10: return GUEST_REALTIME;
    case 4: case 11: case 12: case 5: case 7: case 8:
    case 16: case 17: case 18: case 19: return GUEST_MONOTONIC;
    case 13: return GUEST_SECOND;
    case 14: return GUEST_THREAD_CPU;
    case 2: return GUEST_PROCESS_CPU;
    case 15: return GUEST_ELAPSED;
    default: return GUEST_INVALID;
    }
}
/* Check before multiplying. A wrapped duration could incorrectly report
 * success on an unrepresentable request. */
static inline int guest_duration_ns(const GuestTimespec *rq,uint64_t *out) {
    if (!rq || rq->nsec<0 || rq->nsec>=1000000000 || rq->sec<0 ||
        (uint64_t)rq->sec>(UINT64_MAX-(uint64_t)rq->nsec)/1000000000) return 0;
    *out=(uint64_t)rq->sec*1000000000+(uint64_t)rq->nsec;
    return 1;
}
#endif
