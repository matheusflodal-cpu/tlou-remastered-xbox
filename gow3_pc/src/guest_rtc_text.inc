/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Numeric-zone RFC 2822 and RFC 3339 forms used by the desktop runtime.
 * Keep the result private until the complete input has been checked. */
#include <stdio.h>
#define RTC_BAD_PARSE ((int32_t)0x80B50007)
static const char *const rtc_days[]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
static const char *const rtc_months[]={"Jan","Feb","Mar","Apr","May","Jun",
                                       "Jul","Aug","Sep","Oct","Nov","Dec"};

static int32_t rfc2822(char *out,uint64_t utc,int64_t offset) {
    if (utc>=RTC_LIMIT || offset<=-INT64_C(86400000000) ||
        offset>=INT64_C(86400000000)) return RTC_INVALID_VALUE;
    int64_t shifted=(int64_t)utc+offset;
    if ((uint64_t)shifted>=RTC_LIMIT) return RTC_INVALID_VALUE;
    DateTime t;
    from_tick((uint64_t)shifted,&t);
    unsigned weekday=(unsigned)(((uint64_t)shifted/TICKS_PER_DAY+1)%7);
    int minutes=(int)(offset/60000000);
    int magnitude=minutes<0 ? -minutes : minutes;
    char text[40];
    int n=snprintf(text,sizeof text,"%s, %02d %s %04d %02d:%02d:%02d %c%02d%02d",
        rtc_days[weekday],t.day,rtc_months[t.month-1],t.year,t.hour,t.minute,t.second,
        minutes<0 ? '-' : '+',magnitude/60,magnitude%60);
    if (n!=31) return RTC_INVALID_VALUE;
    memcpy(out,text,32);
    return 0;
}

static ABI int32_t rtc_rfc2822(char *out,const uint64_t *tick,int32_t minutes) {
    if (!out) return ERR_INVALID_POINTER;
    uint64_t utc;
    if (tick) utc=*tick;
    else {
        int32_t e=rtc_current_tick(&utc);
        if (e) return e;
    }
    return rfc2822(out,utc,(int64_t)minutes*60000000);
}

static int rtc_digits(const char **p,int width,uint16_t *value) {
    unsigned n=0;
    for (int i=0;i<width;i++) {
        unsigned digit=(unsigned)(**p-'0');
        if (digit>9) return 0;
        n=10*n+digit;
        ++*p;
    }
    *value=(uint16_t)n;
    return 1;
}
static int rtc_spaces(const char **p) {
    const char *start=*p;
    while (**p==' ' || **p=='\t') ++*p;
    return *p!=start;
}
static int rtc_word(const char **p,const char *const *words,int count) {
    for (int i=0;i<count;i++) {
        int j=0;
        while (j<3) {
            char ch=(*p)[j];
            if (ch>='A' && ch<='Z') ch=(char)(ch-'A'+'a');
            if (ch!=(words[i][j]|32)) break;
            j++;
        }
        if (j==3) { *p+=3; return i; }
    }
    return -1;
}

static ABI int32_t rtc_parse_date_time(uint64_t *utc,const char *text) {
    if (!utc || !text) return ERR_INVALID_POINTER;
    const char *p=text;
    rtc_spaces(&p);
    DateTime t={0};
    int weekday=rtc_word(&p,rtc_days,7);
    if (weekday>=0 && (*p++!=',' || !rtc_spaces(&p))) return RTC_BAD_PARSE;
    const char *start=p;
    int iso=weekday<0 && rtc_digits(&p,4,&t.year) && *p=='-';
    if (iso) {
        p++;
        if (!rtc_digits(&p,2,&t.month) || *p++!='-' || !rtc_digits(&p,2,&t.day) ||
            (*p!='T' && *p!='t' && *p!=' ')) return RTC_BAD_PARSE;
        p++;
    } else {
        p=start;
        if (!rtc_digits(&p,1,&t.day)) return RTC_BAD_PARSE;
        if (*p>='0' && *p<='9') t.day=(uint16_t)(10*t.day+(*p++-'0'));
        if (!rtc_spaces(&p)) return RTC_BAD_PARSE;
        int month=rtc_word(&p,rtc_months,12);
        if (month<0) return ERR_INVALID_MONTH;
        t.month=(uint16_t)(month+1);
        if (!rtc_spaces(&p) || !rtc_digits(&p,4,&t.year) || !rtc_spaces(&p))
            return RTC_BAD_PARSE;
    }
    if (!rtc_digits(&p,2,&t.hour) || *p++!=':' || !rtc_digits(&p,2,&t.minute) ||
        *p++!=':' || !rtc_digits(&p,2,&t.second)) return RTC_BAD_PARSE;
    if (iso && *p=='.') {
        ++p;
        if (*p<'0' || *p>'9') return RTC_BAD_PARSE;
        uint32_t scale=100000;
        while (*p>='0' && *p<='9') {
            t.microsecond+=(uint32_t)(*p++-'0')*scale;
            scale/=10;
        }
    }
    if (!iso && !rtc_spaces(&p)) return RTC_BAD_PARSE;
    int minutes=0;
    if (*p=='+' || *p=='-') {
        int sign=*p++=='-' ? -1 : 1;
        uint16_t h,m;
        if (!rtc_digits(&p,2,&h)) return RTC_BAD_PARSE;
        if (*p==':') p++;
        if (!rtc_digits(&p,2,&m) || h>23 || m>59) return RTC_BAD_PARSE;
        minutes=sign*(h*60+m);
    } else if (*p=='Z' || *p=='z') ++p;
    else if (!iso && (!strncmp(p,"GMT",3) || !strncmp(p,"UTC",3))) p+=3;
    else return RTC_BAD_PARSE;
    rtc_spaces(&p);
    if (*p) return RTC_BAD_PARSE;
    int32_t e=validate(&t);
    if (e) return e;
    uint64_t local=to_tick(&t);
    if (weekday>=0 && (int)((local/TICKS_PER_DAY+1)%7)!=weekday) return RTC_BAD_PARSE;
    int64_t tick=(int64_t)local-(int64_t)minutes*60000000;
    if ((uint64_t)tick>=RTC_LIMIT) return RTC_INVALID_VALUE;
    *utc=(uint64_t)tick;
    return 0;
}
