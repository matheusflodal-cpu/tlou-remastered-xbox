/* Explicit guest timeval layout; host pointers never escape this boundary. */
#define _DEFAULT_SOURCE
#include "runtime.h"
#include "guest_clock.h"
#include <errno.h>
#include <string.h>
#include <sys/time.h>

/* The early desktop lookup uses unscaled wall time. Use the same zone
 * conversion as the kernel and packaged implementations for that instant. */
static ABI int32_t guest_gettimeofday(GuestTimeval *value,GuestTimezone *zone) {
    struct timeval t;
    int e=gettimeofday(&t,NULL) ? errno : 0;
    if (!e && zone) e=guest_zone_at(t.tv_sec,zone);
    if (e) {
        *runtime_errno()=runtime_guest_errno(e);
        return -1;
    }
    if (value) *value=(GuestTimeval){t.tv_sec,t.tv_usec};
    return 0;
}
uintptr_t runtime_time_resolve(const char *name) {
    if (!strcmp(name,"n88vx3C5nW8#libkernel")) return (uintptr_t)guest_gettimeofday;
    return 0;
}
