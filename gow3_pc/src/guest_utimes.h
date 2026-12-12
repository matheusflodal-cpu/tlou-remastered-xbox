/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TLOU_GUEST_UTIMES_H
#define TLOU_GUEST_UTIMES_H
#include "guest_clock.h"
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
_Static_assert(sizeof(GuestTimeval)==16 && offsetof(GuestTimeval,usec)==8,"guest timeval ABI");

/* Convert both times before writing either. FILETIME zero means "unchanged"
 * in SetFileTime, so never report success for that sentinel. */
static inline int guest_file_ticks(GuestTimeval v,int64_t *ticks) {
    const int64_t epoch=INT64_C(11644473600),scale=INT64_C(10000000);
    if (v.usec<0 || v.usec>=1000000) return EINVAL;
    if (v.sec < -epoch || v.sec > (INT64_MAX-v.usec*10)/scale-epoch) return EOVERFLOW;
    *ticks=(v.sec+epoch)*scale+v.usec*10;
    return *ticks ? 0 : EOVERFLOW;
}
typedef struct {
    int now;
    GuestTimeval pair[2];
    int64_t ticks[2];
} GuestFileTimes;
static inline int guest_file_times(const GuestTimeval *times,GuestFileTimes *out) {
    out->now=!times;
    if (!times) return 0;
    memcpy(out->pair,times,sizeof out->pair);
    for (int i=0;i<2;++i) {
        int e=guest_file_ticks(out->pair[i],&out->ticks[i]);
        if (e) return e;
    }
    return 0;
}
#ifdef _WIN32
#include <windows.h>
/* The caller maps GetLastError before releasing the checked file handle. */
static inline int guest_set_times(HANDLE h,const GuestFileTimes *times) {
    FILETIME ft[2];
    if (times->now) {
        GetSystemTimeAsFileTime(&ft[0]);
        ft[1]=ft[0];
    } else {
        for (int i=0;i<2;++i) {
            ft[i].dwLowDateTime=(DWORD)times->ticks[i];
            ft[i].dwHighDateTime=(DWORD)(times->ticks[i]>>32);
        }
    }
    return SetFileTime(h,NULL,&ft[0],&ft[1])!=0;
}
#else
static inline int guest_set_times(int fd,const GuestFileTimes *times) {
    if (times->now) return futimens(fd,NULL)==0;
    struct timespec ts[2];
    for (int i=0;i<2;++i) {
        ts[i].tv_sec=times->pair[i].sec;
        ts[i].tv_nsec=times->pair[i].usec*1000;
    }
    return futimens(fd,ts)==0;
}
#endif
#endif
