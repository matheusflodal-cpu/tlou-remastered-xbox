/* libSceRtc: calendar time. A tick is one microsecond since 0001-01-01 00:00
 * (proleptic Gregorian), the PS4 convention; the host clock supplies "now"
 * and the host time zone supplies local time. */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "guest_clock.h"
#include "guest_calendar.inc"

#include "guest_rtc_now.inc"

/* Offset of local time from UTC at the given UTC tick, in microseconds. */
static int64_t local_offset(uint64_t utc) {
    time_t seconds=(time_t)((int64_t)(utc-UNIX_EPOCH_TICKS)/1000000);
#ifdef _WIN32
    return (int64_t)compat_utc_offset(seconds)*1000000;
#else
    struct tm local;
    localtime_r(&seconds,&local);
    return (int64_t)local.tm_gmtoff*1000000;
#endif
}

static ABI int32_t rtc_current_clock(DateTime *t, int32_t minutes) {
    if (!t) return ERR_INVALID_POINTER;
    uint64_t utc;
    int32_t e=rtc_current_tick(&utc);
    if (e) return e;
    int64_t local=(int64_t)utc+(int64_t)minutes*60000000;
    if ((uint64_t)local>=RTC_LIMIT) return RTC_INVALID_VALUE;
    from_tick((uint64_t)local,t);
    return 0;
}
static ABI int32_t rtc_utc_to_local(const uint64_t *utc, uint64_t *local) {
    if (!utc || !local) return ERR_INVALID_POINTER;
    *local=(uint64_t)((int64_t)*utc+local_offset(*utc)); return 0;
}
static ABI int32_t rtc_local_to_utc(const uint64_t *local, uint64_t *utc) {
    if (!local || !utc) return ERR_INVALID_POINTER;
    *utc=(uint64_t)((int64_t)*local-local_offset(*local)); return 0;
}
static ABI int32_t rtc_day_of_week(int32_t year, int32_t month, int32_t day) {
    if (year<1 || year>9999) return ERR_INVALID_YEAR;
    if (month<1 || month>12) return ERR_INVALID_MONTH;
    if (day<1 || day>days_in_month(year,month)) return ERR_INVALID_DAY;
    return (int32_t)((days_from_civil(year,month,day)+1)%7); /* 0001-01-01 was a Monday */
}
static ABI int32_t rtc_get_tick(const DateTime *t, uint64_t *tick) {
    if (!t || !tick) return ERR_INVALID_POINTER;
    int32_t e=validate(t);
    if (e) return e;
    *tick=to_tick(t); return 0;
}
static ABI uint32_t rtc_tick_resolution(void) { return 1000000; }
static ABI int32_t rtc_set_time_t(DateTime *t, int64_t seconds) {
    if (!t) return ERR_INVALID_POINTER;
    if (seconds<0) return (int32_t)0x80B50003; /* INVALID_VALUE */
    from_tick(UNIX_EPOCH_TICKS+(uint64_t)seconds*1000000u,t); return 0;
}
/* "Wed, 25 Sep 2026 12:00:00 +0300" for the given UTC tick at the given offset (microseconds). */
static int32_t rfc2822(char *out, uint64_t utc, int64_t offset) {
    DateTime t; from_tick((uint64_t)((int64_t)utc+offset),&t);
    static const char *days[]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    static const char *months[]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    int64_t minutes=offset/60000000;
    char text[64];
    snprintf(text,sizeof(text),"%s, %02u %s %04u %02u:%02u:%02u %c%02d%02d",days[rtc_day_of_week(t.year,t.month,t.day)],t.day,
             months[t.month-1],t.year,t.hour,t.minute,t.second,minutes<0 ? '-' : '+',
             (int)((minutes<0 ? -minutes : minutes)/60),(int)((minutes<0 ? -minutes : minutes)%60));
    memcpy(out,text,strlen(text)+1); /* 31 characters + NUL, the SDK's buffer size */
    return 0;
}
/* The given UTC tick (NULL = now) in local time, or at a time zone given in minutes east. */
static ABI int32_t rtc_rfc2822_local(char *out, const uint64_t *utc_tick) {
    if (!out) return ERR_INVALID_POINTER;
    uint64_t utc;
    if (utc_tick) utc=*utc_tick;
    else {
        int32_t e=rtc_current_tick(&utc);
        if (e) return e;
    }
    return rfc2822(out,utc,local_offset(utc));
}
static ABI int32_t rtc_rfc2822(char *out, const uint64_t *utc_tick, int32_t minutes) {
    if (!out) return ERR_INVALID_POINTER;
    uint64_t utc;
    if (utc_tick) utc=*utc_tick;
    else {
        int32_t e=rtc_current_tick(&utc);
        if (e) return e;
    }
    return rfc2822(out,utc,(int64_t)minutes*60000000);
}
/* RFC 3339 ("2026-09-25T12:00:00.5+03:00", "...Z") or RFC 2822 ("Wed, 25 Sep 2026 12:00:00
 * +0300", the day name optional) into a UTC tick. */
static ABI int32_t rtc_parse_date_time(uint64_t *utc, const char *text) {
    if (!utc || !text) return ERR_INVALID_POINTER;
    static const char *months[]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    DateTime t={0};
    unsigned y,mo,d,h,mi,s; int n=0;
    const char *p=text;
    while (*p==' ') ++p;
    if (sscanf(p,"%4u-%2u-%2u%*1[Tt ]%2u:%2u:%2u%n",&y,&mo,&d,&h,&mi,&s,&n)==6) p+=n;
    else {
        char month[4]={0};
        const char *comma=strchr(p,',');
        if (comma) p=comma+1;
        if (sscanf(p," %2u %3s %4u %2u:%2u:%2u%n",&d,month,&y,&h,&mi,&s,&n)!=6) return (int32_t)0x80B50007; /* BAD_PARSE */
        p+=n; mo=0;
        for (unsigned i=0;i<12;++i) if (!strcmp(month,months[i])) mo=i+1;
    }
    t.year=(uint16_t)y; t.month=(uint16_t)mo; t.day=(uint16_t)d; t.hour=(uint16_t)h; t.minute=(uint16_t)mi; t.second=(uint16_t)s;
    if (*p=='.') {
        uint32_t scale=100000;
        for (++p;*p>='0' && *p<='9';++p) { t.microsecond+=(uint32_t)(*p-'0')*scale; scale/=10; }
    }
    while (*p==' ') ++p;
    int64_t offset=0;
    if (*p=='+' || *p=='-') {
        unsigned oh=0,om=0;
        if (sscanf(p+1,"%2u:%2u",&oh,&om)!=2 && sscanf(p+1,"%2u%2u",&oh,&om)!=2) return (int32_t)0x80B50007;
        offset=((int64_t)oh*60+om)*60000000*(*p=='-' ? -1 : 1);
    }
    int32_t e=validate(&t);
    if (e) return e;
    *utc=(uint64_t)((int64_t)to_tick(&t)-offset);
    return 0;
}

static const RuntimeExport exports[]={
    {"sceRtcGetCurrentClockLocalTime",rtc_current_local}, {"sceRtcGetCurrentClock",rtc_current_clock},
    {"sceRtcGetCurrentTick",rtc_current_tick},
    {"sceRtcConvertUtcToLocalTime",rtc_utc_to_local}, {"sceRtcConvertLocalTimeToUtc",rtc_local_to_utc},
    {"sceRtcGetDayOfWeek",rtc_day_of_week}, {"sceRtcGetTick",rtc_get_tick}, {"sceRtcSetTick",rtc_set_tick},
    {"sceRtcGetTickResolution",rtc_tick_resolution}, {"sceRtcSetTime_t",rtc_set_time_t},
    {"sceRtcGetTime_t",rtc_get_time_t}, {"sceRtcFormatRFC2822LocalTime",rtc_rfc2822_local},
    {"sceRtcFormatRFC2822",rtc_rfc2822}, {"sceRtcTickAddSeconds",rtc_add_seconds},
    {"sceRtcParseDateTime",rtc_parse_date_time},
};
uintptr_t runtime_rtc_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
