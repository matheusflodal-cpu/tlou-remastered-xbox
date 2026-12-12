/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Host wall time only. These calls cannot establish network time. */
#define RTC_NO_CLOCK ((int32_t)0x80B50006)
#define RTC_INVALID_VALUE ((int32_t)0x80B50003)
#define RTC_LIMIT UINT64_C(315537897600000000) /* 10000-01-01 */

static int32_t rtc_sample(struct timespec *ts) {
#ifdef TLOU_UWP
    if (timespec_get(ts,TIME_UTC)!=TIME_UTC) return RTC_NO_CLOCK;
#else
    if (clock_gettime(CLOCK_REALTIME,ts)) return RTC_NO_CLOCK;
#endif
    if (ts->tv_sec < -INT64_C(62135596800) || ts->tv_sec >= INT64_C(253402300800) ||
        ts->tv_nsec<0 || ts->tv_nsec>=1000000000) return RTC_INVALID_VALUE;
    return 0;
}
static ABI int32_t rtc_current_tick(uint64_t *tick) {
    if (!tick) return ERR_INVALID_POINTER;
    struct timespec ts;
    int32_t e=rtc_sample(&ts);
    if (e) return e;
    *tick=(uint64_t)(ts.tv_sec+INT64_C(62135596800))*1000000u+(uint64_t)ts.tv_nsec/1000;
    return 0;
}
static ABI int32_t rtc_current_local(DateTime *out) {
    if (!out) return ERR_INVALID_POINTER;
    struct timespec ts;
    int32_t e=rtc_sample(&ts);
    if (e) return e;
    struct tm local;
#ifdef _WIN32
    if (ts.tv_sec<0 || ts.tv_sec>INT64_C(32535215999)) return RTC_INVALID_VALUE;
#endif
    if (!localtime_r(&ts.tv_sec,&local)) return RTC_NO_CLOCK;
    if (local.tm_year < -1899 || local.tm_year>8099) return ERR_INVALID_YEAR;
    DateTime t={(uint16_t)(local.tm_year+1900),(uint16_t)(local.tm_mon+1),
                (uint16_t)local.tm_mday,(uint16_t)local.tm_hour,
                (uint16_t)local.tm_min,(uint16_t)local.tm_sec,(uint32_t)(ts.tv_nsec/1000)};
    e=validate(&t);
    if (!e) *out=t;
    return e;
}
