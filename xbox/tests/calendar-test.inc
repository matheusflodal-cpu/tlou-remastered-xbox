/* SPDX-License-Identifier: GPL-2.0-or-later */
typedef int32_t (ABI *RtcDecode)(GuestRtcDateTime *,const uint64_t *);
typedef int32_t (ABI *RtcUnix)(const GuestRtcDateTime *,int64_t *);
typedef int32_t (ABI *RtcAdd)(uint64_t *,const uint64_t *,int64_t);

static void calendar_test(void) {
    RtcDecode decode=(RtcDecode)require_function("ueega6v3GUw#libSceRtc");
    RtcUnix unix_time=(RtcUnix)require_function("BtqmpTRXHgk#libSceRtc");
    RtcAdd add=(RtcAdd)require_function("07O525HgICs#libSceRtc");
    assert(!tlou_boot_packaged_export("07O525HgICs#libkernel",0));
    assert(!tlou_boot_packaged_export("ueega6v3GUw#libc",0));
    /* A host wall clock does not establish network synchronization. */
    assert(!tlou_boot_packaged_export("zO9UL3qIINQ#libSceRtc",0));

    const uint64_t epoch=UINT64_C(62135596800000000);
    struct { uint64_t prefix; GuestRtcDateTime date; uint64_t suffix; } guarded;
    memset(&guarded,0xff,sizeof guarded);
    GuestRtcDateTime *date=&guarded.date;
    int64_t seconds=-1;
    assert(!decode(date,&epoch) && date->year==1970 && date->month==1 && date->day==1);
    assert(!date->hour && !date->minute && !date->second && !date->microsecond);
    assert(!unix_time(date,&seconds) && seconds==0);

    /* Check the last microsecond of every supported calendar day against
     * the host UTC calendar, independent of the runtime's civil algorithm. */
    for (int64_t day=0;day<3652059;day++) {
        uint64_t tick=(uint64_t)(day+1)*UINT64_C(86400000000)-1;
        time_t end=(day-719162)*86400+86399;
        struct tm expected;
        assert(gmtime_r(&end,&expected));
        assert(!decode(date,&tick));
        assert(date->year==expected.tm_year+1900 && date->month==expected.tm_mon+1 &&
               date->day==expected.tm_mday && date->hour==23 && date->minute==59 &&
               date->second==59 && date->microsecond==999999);
        assert(!unix_time(date,&seconds) && seconds==(end<0 ? 0 : end));
    }
    assert(guarded.prefix==UINT64_MAX && guarded.suffix==UINT64_MAX);
    assert(date->year==9999 && date->month==12 && date->day==31);
    GuestRtcDateTime invalid[]={
        {0,1,1,0,0,0,0},{2024,13,1,0,0,0,0},{1900,2,29,0,0,0,0},
        {2000,2,29,24,0,0,0},{2000,2,29,0,60,0,0},
        {2000,2,29,0,0,60,0},{2000,2,29,0,0,0,1000000}
    };
    seconds=71;
    for (unsigned i=0;i<sizeof invalid/sizeof *invalid;i++) {
        assert((uint32_t)unix_time(&invalid[i],&seconds)==0x80b50008u+i);
        assert(seconds==71);
    }
    uint64_t t=epoch+123456,out=0;
    assert(!add(&out,&t,-1) && out==epoch-876544 && t==epoch+123456);
    assert(!add(&out,&out,1) && out==t);
    assert(!add(&out,&out,INT64_MAX) && out==t-1000000);
    assert(!add(&out,&out,INT64_MIN) && out==t-1000000);
    assert((uint32_t)add(NULL,&out,1)==0x80b50002u);
    assert((uint32_t)add(&out,NULL,1)==0x80b50002u && out==t-1000000);
    assert((uint32_t)decode(NULL,&epoch)==0x80b50002u);
    assert((uint32_t)decode(date,NULL)==0x80b50002u);
    assert((uint32_t)unix_time(NULL,&seconds)==0x80b50002u && seconds==71);
    assert((uint32_t)unix_time(date,NULL)==0x80b50002u);
    puts("PASS: RTC imports 87, 197 and 212 across 3652059 days, invalid dates and tick limits");
}
