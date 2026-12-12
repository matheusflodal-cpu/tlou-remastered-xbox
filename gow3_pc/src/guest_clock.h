/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TLOU_GUEST_CLOCK_H
#define TLOU_GUEST_CLOCK_H
#include <stdint.h>
#include <stddef.h>
typedef struct { int64_t sec, nsec; } GuestTimespec;
typedef struct { int64_t sec, usec; } GuestTimeval;
typedef struct { int32_t minuteswest, dsttime; } GuestTimezone;
int guest_zone_at(int64_t utc,GuestTimezone *out);
typedef struct { int64_t t; uint32_t west_sec, dst_sec; } GuestTimesec;
_Static_assert(sizeof(GuestTimesec)==16 && offsetof(GuestTimesec,dst_sec)==12,"guest timesec ABI");
_Static_assert(sizeof(GuestTimezone)==8,"guest timezone ABI");
typedef struct { GuestTimeval utime, stime; int64_t rest[14]; } GuestRusage;
_Static_assert(sizeof(GuestRusage)==144 && offsetof(GuestRusage,rest)==32,"guest rusage ABI");

typedef struct { uint16_t year, month, day, hour, minute, second; uint32_t microsecond; } GuestRtcDateTime;
_Static_assert(sizeof(GuestRtcDateTime)==16 && offsetof(GuestRtcDateTime,microsecond)==12,"OrbisRtcDateTime layout");

/* Windows CPU durations are measured in 100 ns units. Split before
 * multiplying so even the largest FILETIME fits in the guest fields. */
static inline GuestTimespec guest_cpu_timespec(uint64_t ticks) {
    return (GuestTimespec){(int64_t)(ticks/10000000),(int64_t)(ticks%10000000)*100};
}
static inline GuestTimeval guest_cpu_timeval(uint64_t ticks) {
    return (GuestTimeval){(int64_t)(ticks/10000000),(int64_t)(ticks%10000000)/10};
}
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
