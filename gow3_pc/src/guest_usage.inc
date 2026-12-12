/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shared by desktop libkernel and the packaged clock adapter. The caller
 * provides runtime.h, guest_clock.h and the POSIX guest errno adapter. */
#ifndef _WIN32
#include <sys/resource.h>
#else
static uint64_t cpu_filetime(FILETIME t) {
    return ((uint64_t)t.dwHighDateTime<<32)|t.dwLowDateTime;
}
static int cpu_times(int thread,uint64_t *user,uint64_t *system) {
    FILETIME start,end,kernel,application;
    BOOL ok=thread ? GetThreadTimes(GetCurrentThread(),&start,&end,&kernel,&application)
                   : GetProcessTimes(GetCurrentProcess(),&start,&end,&kernel,&application);
    if (!ok) return EIO;
    *user=cpu_filetime(application);
    *system=cpu_filetime(kernel);
    return 0;
}
#endif

/* 0 = RUSAGE_SELF, 1 = guest RUSAGE_THREAD. Translate to host constants
 * explicitly. Never report zero CPU consumption on a failed host query. */
static ABI int32_t guest_getrusage(int who,GuestRusage *out) {
    if (!out || (who!=0 && who!=1)) return fail_posix(EINVAL);
    GuestRusage usage={0};
#ifdef _WIN32
    uint64_t user,system;
    int e=cpu_times(who,&user,&system);
    if (e) return fail_posix(e);
    usage.utime=guest_cpu_timeval(user);
    usage.stime=guest_cpu_timeval(system);
    /* Windows exposes only the two CPU durations via these APIs. */
#else
    struct rusage r;
    if (getrusage(who ? RUSAGE_THREAD : RUSAGE_SELF,&r)) return fail_posix(errno);
    usage.utime=(GuestTimeval){r.ru_utime.tv_sec,r.ru_utime.tv_usec};
    usage.stime=(GuestTimeval){r.ru_stime.tv_sec,r.ru_stime.tv_usec};
    const int64_t counters[14]={r.ru_maxrss,r.ru_ixrss,r.ru_idrss,r.ru_isrss,
        r.ru_minflt,r.ru_majflt,r.ru_nswap,r.ru_inblock,r.ru_oublock,r.ru_msgsnd,
        r.ru_msgrcv,r.ru_nsignals,r.ru_nvcsw,r.ru_nivcsw};
    memcpy(usage.rest,counters,sizeof counters);
#endif
    memcpy(out,&usage,sizeof usage);
    return 0;
}
