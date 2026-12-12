/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Run with no concurrent workers while replacing the process TZ.
 * Explicit POSIX rules keep the regression independent of installed tzdata. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef NDEBUG
#error Assertions must be enabled
#endif
typedef int32_t (ABI *ToLocal)(int64_t,int64_t *,GuestTimesec *,uint64_t *);
typedef int32_t (ABI *ToUtc)(int64_t,int64_t,int64_t *,GuestTimezone *,int32_t *);
typedef int32_t (ABI *GetZone)(GuestTimezone *);
typedef int32_t (ABI *GetWall)(GuestTimeval *,GuestTimezone *);

static void set_zone(const char *rule) {
    assert(!(rule ? setenv("TZ",rule,1) : unsetenv("TZ")));
    tzset();
}

static void zone_roundtrip(ToLocal to_local,ToUtc to_utc,int64_t instant,
                           int32_t standard,int32_t summer) {
    struct { uint64_t left; GuestTimesec st; uint64_t right; } guard;
    memset(&guard,0xff,sizeof guard);
    uint64_t dst=UINT64_MAX;
    int64_t local=0,utc=0;
    assert(!to_local(instant,&local,&guard.st,&dst));
    assert(guard.left==UINT64_MAX && guard.right==UINT64_MAX);
    assert(guard.st.t==instant && guard.st.west_sec==(uint32_t)standard);
    assert(guard.st.dst_sec==(uint32_t)summer && dst==(uint64_t)summer);
    assert(local==instant+standard+summer);
    GuestTimezone tz;
    struct { int32_t seconds,guard; } part={-1,12345};
    assert(!to_utc(local,UINT32_MAX,&utc,&tz,&part.seconds));
    assert(utc==instant && tz.minuteswest==standard/60 && tz.dsttime==summer/60);
    assert(part.seconds==summer && part.guard==12345);
}

static void timezone_test(ToLocal to_local,ToUtc to_utc,GetZone get_zone,GetWall get_wall) {
    const char *env=getenv("TZ");
    char *saved=env ? strdup(env) : NULL;
    assert(!env || saved);
    const int64_t jan=1705320000,jul=1721044800;
    set_zone("UTC0");
    zone_roundtrip(to_local,to_utc,0,0,0);
    zone_roundtrip(to_local,to_utc,-1,0,0); /* Valid POSIX time, also mktime's error sentinel. */
    zone_roundtrip(to_local,to_utc,2214086400LL,0,0); /* Leap day after 2038. */
    assert(!to_local(jan,NULL,NULL,NULL));
    GuestTimezone zone;
    assert(!to_utc(jan,0,NULL,&zone,NULL) && !zone.minuteswest && !zone.dsttime);
    assert((uint32_t)get_zone(NULL)==0x80020016u);
    assert((uint32_t)to_utc(jan,0,NULL,NULL,NULL)==0x80020016u);

    set_zone("NPT-5:45");
    zone_roundtrip(to_local,to_utc,1704067199,20700,0); /* Cross into 2024. */
    assert(!get_zone(&zone) && zone.minuteswest==345 && !zone.dsttime);
    GuestTimeval now;
    assert(!get_wall(&now,&zone) && zone.minuteswest==345 && !zone.dsttime);
    assert(!get_wall(NULL,&zone) && zone.minuteswest==345 && !zone.dsttime);
    set_zone("BRT3");
    zone_roundtrip(to_local,to_utc,1704067200,-10800,0);
    assert(!get_wall(&now,&zone) && zone.minuteswest==-180 && !zone.dsttime);

    set_zone("EST5EDT,M3.2.0/2,M11.1.0/2");
    zone_roundtrip(to_local,to_utc,jan,-18000,0);
    zone_roundtrip(to_local,to_utc,jul,-18000,3600);
    zone_roundtrip(to_local,to_utc,1710053999,-18000,0);
    zone_roundtrip(to_local,to_utc,1710054000,-18000,3600);
    int64_t early,late,result;
    assert(!to_local(1730611800,&early,NULL,NULL));
    assert(!to_local(1730615400,&late,NULL,NULL));
    assert(early==1730597400 && late==early);
    assert(!to_utc(early,UINT32_MAX,&result,&zone,NULL) && result==1730615400);
    assert(zone.minuteswest==-300 && zone.dsttime==0);

    result=17;
    zone=(GuestTimezone){9,10};
    int32_t summer=11;
    assert((uint32_t)to_utc(1710037800,0,&result,&zone,&summer)==0x80020016u);
    assert((uint32_t)to_utc(INT64_MIN,0,&result,&zone,&summer)==0x80020054u);
    assert(result==17 && zone.minuteswest==9 && zone.dsttime==10 && summer==11);
    GuestTimesec info={12,13,14};
    uint64_t dst=15;
    assert((uint32_t)to_local(INT64_MAX,&result,&info,&dst)==0x80020054u);
    assert(result==17 && info.t==12 && info.west_sec==13 && info.dst_sec==14 && dst==15);

    set_zone("LHST-10:30LHDT-11,M10.1.0/2,M4.1.0/2");
    zone_roundtrip(to_local,to_utc,jan,37800,1800);
    zone_roundtrip(to_local,to_utc,jul,37800,0);
    /* Optional real zone history in addition to the self-contained rules. */
    if (!access("/usr/share/zoneinfo/America/Sao_Paulo",R_OK)) {
        set_zone(":/usr/share/zoneinfo/America/Sao_Paulo");
        zone_roundtrip(to_local,to_utc,1516017600,-10800,3600);
        zone_roundtrip(to_local,to_utc,1579089600,-10800,0);
    }
    if (!access("/usr/share/zoneinfo/Africa/Casablanca",R_OK)) {
        set_zone(":/usr/share/zoneinfo/Africa/Casablanca");
        zone_roundtrip(to_local,to_utc,1535803200,0,3600);
    }
    set_zone(saved);
    free(saved);
    puts("PASS: timezone ABI, UTC round trips, DST gap/fold, half-hour DST and bounds");
}
