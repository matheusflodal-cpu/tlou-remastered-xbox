/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shared by the PC kernel and packaged clock adapter. See shadPS4
 * src/core/libraries/kernel/time.{h,cpp} and rtc/rtc.cpp for the guest
 * field widths and signs. Despite their names, the two "west" fields
 * hold the standard offset EAST of UTC. Summer time is additive. */
_Static_assert(sizeof(time_t)==8,"64-bit host time required");
typedef struct { int32_t standard, summer; } ZoneSeconds;

static int civil_utc(int64_t seconds,struct tm *out) {
    time_t t=(time_t)seconds;
#ifdef _WIN32
    /* UCRT's 64-bit calendar range. Avoid invalid parameter handlers. */
    return seconds>=0 && seconds<=INT64_C(32535215999) && !gmtime_s(out,&t);
#else
    return gmtime_r(&t,out)!=NULL;
#endif
}

static int zone_at(int64_t utc,ZoneSeconds *out) {
    time_t t=(time_t)utc;
    struct tm universal,local;
    if (!civil_utc(utc,&universal) || !localtime_r(&t,&local)) return EOVERFLOW;
    /* Compare calendar fields instead of reinterpreting local time with
     * mktime, which would lose the offset during a repeated hour. */
    int days=local.tm_year==universal.tm_year ? local.tm_yday-universal.tm_yday :
             (local.tm_year>universal.tm_year ? 1 : -1);
    if (days < -1 || days > 1) return EOVERFLOW;
    int total=days*86400+(local.tm_hour-universal.tm_hour)*3600+
        (local.tm_min-universal.tm_min)*60+local.tm_sec-universal.tm_sec;
    int summer=0;
    if (local.tm_isdst>0) {
        /* Project the same wall time onto standard time. The seasonal
         * change can be 30 minutes, so do not assume one hour. */
        struct tm standard=local;
        standard.tm_isdst=0;
        errno=0;
        time_t projected=mktime(&standard);
        if (projected==(time_t)-1 && errno) return EOVERFLOW;
        double shift=difftime(projected,t);
        if (shift < -86400 || shift > 86400) return EOVERFLOW;
        summer=(int)shift;
#ifndef _WIN32
        /* A permanent base-offset change can make libc project onto a
         * future standard season with the same offset (Morocco, 2018).
         * Look for the preceding standard season in the host zone data. */
        if (!summer) {
            for (int days_back=7;days_back<=364;days_back+=7) {
                time_t earlier=t-(time_t)days_back*86400;
                struct tm past;
                if (!localtime_r(&earlier,&past)) break;
                if (!past.tm_isdst) {
                    summer=total-(int)past.tm_gmtoff;
                    break;
                }
            }
        }
#endif
    }
    *out=(ZoneSeconds){total-summer,summer};
    return 0;
}

static GuestTimezone zone_minutes(ZoneSeconds zone) {
    return (GuestTimezone){zone.standard/60,zone.summer/60};
}

int guest_zone_at(int64_t utc,GuestTimezone *out) {
    ZoneSeconds zone;
    int e=zone_at(utc,&zone);
    if (!e) *out=zone_minutes(zone);
    return e;
}

static ABI int32_t kernel_gettimezone(GuestTimezone *tz) {
    if (!tz) return ERR(22);
    time_t now=time(NULL);
    if (now==(time_t)-1) return ERR(5);
    int e=guest_zone_at(now,tz);
    return e ? ERR(runtime_guest_errno(e)) : 0;
}

static ABI int32_t utc_to_localtime(int64_t utc,int64_t *local,GuestTimesec *st,uint64_t *dst_sec) {
    ZoneSeconds zone;
    int e=zone_at(utc,&zone);
    if (e) return ERR(runtime_guest_errno(e));
    /* Successful civil conversion bounds the year to a host tm_year. */
    if (local) *local=utc+zone.standard+zone.summer;
    if (st) *st=(GuestTimesec){utc,(uint32_t)zone.standard,(uint32_t)zone.summer};
    if (dst_sec) *dst_sec=(uint64_t)zone.summer;
    return 0;
}

static ABI int32_t localtime_to_utc(int64_t local,int64_t reserved,int64_t *utc,
                                    GuestTimezone *tz,int32_t *dst_sec) {
    (void)reserved; /* No verified selector semantics in the PC ABI. */
    if (!tz) return ERR(22);
    struct tm wall;
    if (!civil_utc(local,&wall)) return ERR(84);
    /* Prefer standard time during a fold. Reject nonexistent wall times
     * instead of accepting mktime's silent normalization across a gap. */
    int error=EOVERFLOW;
    for (int dst=0;dst<=1;dst++) {
        struct tm input=wall;
        input.tm_isdst=dst;
        errno=0;
        time_t candidate=mktime(&input);
        if (candidate==(time_t)-1 && errno) continue;
        ZoneSeconds zone;
        if (zone_at(candidate,&zone)) continue;
        if (candidate+zone.standard+zone.summer!=local) {
            error=EINVAL;
            continue;
        }
        if (utc) *utc=candidate;
        *tz=zone_minutes(zone);
        if (dst_sec) *dst_sec=zone.summer;
        return 0;
    }
    return ERR(runtime_guest_errno(error));
}
