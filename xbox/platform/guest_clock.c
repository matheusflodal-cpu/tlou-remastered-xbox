/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Packaged clock adapter for runtime_kernel.c's contracts. No clock scaling.
 * The loader initializes the epoch before relocation and guest thread creation. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_clock.h"
#include "clock_calibration.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef TLOU_UWP
#include <windows.h>
#include <intrin.h>
#else
#include <sched.h>
#include <x86intrin.h>
#endif
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#include "guest_errno.inc"
#include "guest_usage.inc"
#include "guest_timezone.inc"
#include "guest_calendar.inc"
#include "guest_rtc_now.inc"
#include "guest_rtc_text.inc"

static uint64_t epoch_ns, cycles_per_second;
#ifdef TLOU_UWP
static uint64_t qpc_hz;
#endif

static uint64_t monotonic_ns(void) {
#ifdef TLOU_UWP
    LARGE_INTEGER t;
    if (!QueryPerformanceCounter(&t) || !qpc_hz) abort();
    return tlou_clock_ticks_ns((uint64_t)t.QuadPart,qpc_hz);
#else
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)) abort();
    return (uint64_t)t.tv_sec*1000000000+(uint64_t)t.tv_nsec;
#endif
}
static int sleep_ns(uint64_t ns) {
    /* Exercise the same whole-millisecond rounding on Linux and Xbox.
     * Recheck elapsed time in case the host timer wakes early. */
    if (!ns) return 0;
    uint64_t start=monotonic_ns();
    while (ns) {
        uint64_t part=ns>UINT64_C(60000000000) ? UINT64_C(60000000000) : ns;
        uint32_t ms=(uint32_t)((part+999999)/1000000);
#ifdef TLOU_UWP
        Sleep(ms);
#else
        struct timespec req={.tv_sec=ms/1000,.tv_nsec=(long)(ms%1000)*1000000L};
        if (nanosleep(&req,NULL) && errno!=EINTR) return errno;
#endif
        uint64_t now=monotonic_ns();
        if (now<start) return EIO;
        uint64_t elapsed=now-start;
        if (elapsed>=ns) break;
        ns-=elapsed;
        start=now;
    }
    return 0;
}
#include "guest_sleep.inc"

static ABI uint64_t read_tsc(void) {
    _mm_lfence();
    uint64_t ticks=__rdtsc();
    _mm_lfence();
    return ticks;
}
static ABI uint64_t tsc_frequency(void) { return cycles_per_second; }
static ABI uint64_t process_time(void) { return (monotonic_ns()-epoch_ns)/1000; }

/* As in the PC runtime's native-TSC mode, direct RDTSC and imported reads
 * need the same rate. Use three samples and discard isolated preemption
 * outliers. Leave the pair unbound if no two estimates agree within 2%. */
uint64_t tlou_boot_clock_start(void) {
#ifdef TLOU_UWP
    LARGE_INTEGER f;
    if (!QueryPerformanceFrequency(&f) || f.QuadPart<=0 ||
        (uint64_t)f.QuadPart>UINT64_MAX/1000000000) abort();
    qpc_hz=(uint64_t)f.QuadPart;
#endif
    uint64_t samples[3]={0};
    for (unsigned i=0;i<3;++i) {
        uint64_t start=monotonic_ns();
        uint64_t before=read_tsc();
        if (sleep_ns(10000000)) continue;
        uint64_t after=read_tsc();
        uint64_t elapsed=monotonic_ns()-start;
        if (after<=before || elapsed<1000000) continue;
        double hz=(double)(after-before)*1e9/(double)elapsed;
        if (hz>=1e6 && hz<=1e11) samples[i]=(uint64_t)(hz+0.5);
    }
    cycles_per_second=tlou_clock_select_hz(samples);
    epoch_ns=monotonic_ns();
    return cycles_per_second;
}

/* CPU consumption excludes sleep. Keep process/thread clocks distinct
 * from the monotonic elapsed-time clock used for startup deadlines. */
static int cpu_clock(int thread,GuestTimespec *out) {
#ifdef TLOU_UWP
    uint64_t user,system;
    int e=cpu_times(thread,&user,&system);
    if (e) return runtime_guest_errno(e);
    if (user>UINT64_MAX-system) return 84;
    *out=guest_cpu_timespec(user+system);
#else
    struct timespec t;
    if (clock_gettime(thread ? CLOCK_THREAD_CPUTIME_ID : CLOCK_PROCESS_CPUTIME_ID,&t))
        return runtime_guest_errno(errno);
    *out=(GuestTimespec){t.tv_sec,t.tv_nsec};
#endif
    return 0;
}
static int clock_read(uint32_t id,GuestTimespec *out) {
    if (!out) return 22;
    enum GuestClockKind kind=guest_clock_kind(id);
    if (kind==GUEST_INVALID) return 22;
    if (kind==GUEST_PROCESS_CPU || kind==GUEST_THREAD_CPU)
        return cpu_clock(kind==GUEST_THREAD_CPU,out);
    if (kind==GUEST_REALTIME || kind==GUEST_SECOND) {
        struct timespec t;
        if (timespec_get(&t,TIME_UTC)!=TIME_UTC) return 5;
        out->sec=t.tv_sec; out->nsec=kind==GUEST_SECOND ? 0 : t.tv_nsec;
    } else {
        uint64_t ns=monotonic_ns();
        if (kind==GUEST_ELAPSED) ns-=epoch_ns;
        out->sec=(int64_t)(ns/1000000000); out->nsec=(int64_t)(ns%1000000000);
    }
    return 0;
}
static ABI int32_t kernel_clock(uint32_t id,GuestTimespec *out) {
    int e=clock_read(id,out);
    return e ? ERR(e) : 0;
}
static ABI int32_t posix_clock(uint32_t id,GuestTimespec *out) {
    int e=clock_read(id,out);
    if (e) { *runtime_errno()=e; return -1; }
    return 0;
}
static ABI int32_t wall_time(GuestTimeval *out,GuestTimezone *zone) {
    GuestTimespec now;
    if (posix_clock(0,&now)) return -1;
    if (zone) {
        int e=guest_zone_at(now.sec,zone);
        if (e) return fail_posix(e);
    }
    if (out) { out->sec=now.sec; out->usec=now.nsec/1000; }
    return 0;
}
static ABI int32_t kernel_wall_time(GuestTimeval *out) {
    if (!out) return ERR(22);
    return wall_time(out,NULL) ? ERR(*runtime_errno()) : 0;
}
static ABI int32_t guest_yield(void) {
#ifdef TLOU_UWP
    SwitchToThread();
#else
    if (sched_yield()) return fail_posix(errno);
#endif
    return 0;
}
static ABI int32_t guest_pagesize(void) { return 16384; }

uintptr_t tlou_boot_clock_import(const char *name) {
    /* Exact scopes only. Both imported spellings of clock_gettime occur. */
    if (!strcmp(name,"ZPD1YOKI+Kw#libSceRtc")) return (uintptr_t)rtc_current_local;
    if (!strcmp(name,"18B2NS1y9UU#libSceRtc")) return (uintptr_t)rtc_current_tick;
    if (!strcmp(name,"eiuobaF-hK4#libSceRtc")) return (uintptr_t)rtc_rfc2822;
    if (!strcmp(name,"NxEI1KByvCI#libSceRtc")) return (uintptr_t)rtc_parse_date_time;
    if (!strcmp(name,"BtqmpTRXHgk#libSceRtc")) return (uintptr_t)rtc_get_time_t;
    if (!strcmp(name,"ueega6v3GUw#libSceRtc")) return (uintptr_t)rtc_set_tick;
    if (!strcmp(name,"07O525HgICs#libSceRtc")) return (uintptr_t)rtc_add_seconds;
    if (!strcmp(name,"-o5uEDpN+oY#libkernel")) return (uintptr_t)utc_to_localtime;
    if (!strcmp(name,"0NTHN1NKONI#libkernel")) return (uintptr_t)localtime_to_utc;
    if (!strcmp(name,"kOcnerypnQA#libkernel")) return (uintptr_t)kernel_gettimezone;
    if (!strcmp(name,"hHlZQUnlxSM#libkernel")) return (uintptr_t)guest_getrusage;
    if (!strcmp(name,"QBi7HCK03hw#libkernel")) return (uintptr_t)kernel_clock;
    if (!strcmp(name,"lLMT9vJAck0#libkernel") || !strcmp(name,"lLMT9vJAck0#libScePosix"))
        return (uintptr_t)posix_clock;
    if (!strcmp(name,"ejekcaNQNq0#libkernel")) return (uintptr_t)kernel_wall_time;
    if (!strcmp(name,"n88vx3C5nW8#libkernel")) return (uintptr_t)wall_time;
    if (!strcmp(name,"4J2sUJmuHZQ#libkernel")) return (uintptr_t)process_time;
    if (cycles_per_second && !strcmp(name,"1j3S3n-tTW4#libkernel")) return (uintptr_t)tsc_frequency;
    if (cycles_per_second && !strcmp(name,"-2IRUCO--PM#libkernel")) return (uintptr_t)read_tsc;
    if (!strcmp(name,"1jfXLRVzisc#libkernel")) return (uintptr_t)kernel_usleep;
    if (!strcmp(name,"QcteRwbsnV0#libScePosix")) return (uintptr_t)posix_usleep;
    if (!strcmp(name,"yS8U2TGCe1A#libkernel")) return (uintptr_t)posix_nanosleep;
    if (!strcmp(name,"6XG4B33N09g#libkernel")) return (uintptr_t)guest_yield;
    if (!strcmp(name,"k+AXqu2-eBc#libkernel")) return (uintptr_t)guest_pagesize;
    return 0;
}
