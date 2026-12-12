/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "guest_clock.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef NDEBUG
#error Assertions must be enabled
#endif
typedef int32_t (ABI *RtcCurrent)(uint64_t *);
typedef int32_t (ABI *RtcLocal)(GuestRtcDateTime *);
static int64_t realtime_us(void) {
    struct timespec ts;
    assert(!clock_gettime(CLOCK_REALTIME,&ts));
    return ts.tv_sec*INT64_C(1000000)+ts.tv_nsec/1000;
}

/* Run before starting workers. Fixed POSIX rules supply offsets independent
 * of the host's default zone. All timestamps come from live host reads. */
static void rtc_live_test(uintptr_t (*resolve)(const char *)) {
    RtcCurrent current=(RtcCurrent)resolve("18B2NS1y9UU#libSceRtc");
    RtcLocal local=(RtcLocal)resolve("ZPD1YOKI+Kw#libSceRtc");
    assert(current && local);
    assert((uint32_t)current(NULL)==0x80b50002u);
    assert((uint32_t)local(NULL)==0x80b50002u);
    const char *old=getenv("TZ");
    char *saved=old ? strdup(old) : NULL;
    assert(!old || saved);
    const struct { const char *rule; int east; } zones[]={
        {"UTC0",0},{"BRT3",-10800},{"NPT-5:45",20700},{"LINT-14",50400}
    };
    const int64_t epoch=INT64_C(62135596800000000);
    for (unsigned i=0;i<sizeof zones/sizeof *zones;i++) {
        assert(!setenv("TZ",zones[i].rule,1));
        tzset();
        struct { uint64_t a,tick,b; GuestRtcDateTime date; uint64_t c; } result;
        memset(&result,0xff,sizeof result);
        int64_t first=realtime_us();
        assert(!current(&result.tick));
        int64_t middle=realtime_us();
        assert(!local(&result.date));
        int64_t last=realtime_us();
        assert(result.a==UINT64_MAX && result.b==UINT64_MAX && result.c==UINT64_MAX);
        assert(result.tick>=(uint64_t)(epoch+first) && result.tick<=(uint64_t)(epoch+middle));
        GuestRtcDateTime d=result.date;
        assert(d.microsecond<1000000);
        struct tm parts={.tm_year=d.year-1900,.tm_mon=d.month-1,.tm_mday=d.day,
                         .tm_hour=d.hour,.tm_min=d.minute,.tm_sec=d.second};
        int64_t observed=(timegm(&parts)-zones[i].east)*INT64_C(1000000)+d.microsecond;
        assert(middle<=observed && observed<=last);
    }
    assert(!(saved ? setenv("TZ",saved,1) : unsetenv("TZ")));
    free(saved);
    tzset();
    puts("PASS: live RTC imports 86 and 211 bracketed by host timestamps in four zones");
}
