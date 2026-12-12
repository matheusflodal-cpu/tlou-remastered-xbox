/* SPDX-License-Identifier: GPL-2.0-or-later */
typedef int32_t (ABI *RtcFormat)(char *,const uint64_t *,int32_t);
typedef int32_t (ABI *RtcParse)(uint64_t *,const char *);
static void rtc_text_test(uintptr_t (*resolve)(const char *)) {
    RtcFormat format=(RtcFormat)resolve("eiuobaF-hK4#libSceRtc");
    RtcParse parse=(RtcParse)resolve("NxEI1KByvCI#libSceRtc");
    assert(format && parse);
    const uint64_t epoch=UINT64_C(62135596800000000);
    const uint64_t limit=UINT64_C(315537897600000000);
    uint64_t tick=0;
    struct { char left,text[32],right; } buffer={'!',{0},'?'};
    assert(!format(buffer.text,&epoch,-30));
    assert(!strcmp(buffer.text,"Wed, 31 Dec 1969 23:30:00 -0030"));
    assert(!format(buffer.text,&epoch,345));
    assert(!strcmp(buffer.text,"Thu, 01 Jan 1970 05:45:00 +0545"));
    for (int offset=-1439;offset<=1439;offset++) {
        assert(!format(buffer.text,&epoch,offset));
        assert(buffer.left=='!' && buffer.right=='?' && !buffer.text[31]);
        assert(!parse(&tick,buffer.text) && tick==epoch);
    }
    assert(!parse(&tick,"1 Jan 1970 00:00:00 GMT") && tick==epoch);
    assert(!parse(&tick,"thu, 01 jan 1970 00:00:00 +0000") && tick==epoch);
    assert(!parse(&tick,"1969-12-31T23:30:00.123456789-00:30") && tick==epoch+123456);
    assert(!parse(&tick,"2000-02-29T00:00:00.1Z") && tick==epoch+UINT64_C(951782400100000));
    assert(!parse(&tick,"0001-01-01T00:00:00Z") && tick==0);
    assert(!parse(&tick,"9999-12-31T23:59:59.999999Z") && tick==limit-1);
    const char *bad[]={"","1","Fri, 01 Jan 1970 00:00:00 +0000","01 Ja",
        "2024-02-29T12:00:00Zjunk","2024-02-29T12:00:00+99:99","2024-02-29T12:00:00.Z",
        "2024-02-29T12:00:00+00:60","2024-02-29T12:00:00","1900-02-29T00:00:00Z",
        "0001-01-01T00:00:00+01:00","9999-12-31T23:59:59-01:00"};
    tick=123;
    for (size_t i=0;i<sizeof bad/sizeof *bad;i++) assert(parse(&tick,bad[i])<0 && tick==123);
    /* Every truncated prefix ends exactly at its allocation boundary. */
    const char *valid="Thu, 01 Jan 1970 05:45:00 +0545";
    for (size_t n=0;n<strlen(valid);n++) {
        char *prefix=strndup(valid,n);
        assert(prefix && parse(&tick,prefix)<0 && tick==123);
        free(prefix);
    }
    memset(buffer.text,'!',sizeof buffer.text);
    uint64_t max=UINT64_MAX;
    assert(format(buffer.text,&max,0)<0);
    assert(format(buffer.text,&limit,0)<0);
    assert(format(buffer.text,&epoch,INT32_MAX)<0);
    assert(format(buffer.text,&epoch,INT32_MIN)<0);
    assert(format(buffer.text,&tick,-1)<0);
    for (size_t i=0;i<32;i++) assert(buffer.text[i]=='!');
    assert(buffer.left=='!' && buffer.right=='?');
    assert((uint32_t)format(NULL,&tick,0)==0x80b50002u);
    assert((uint32_t)parse(NULL,valid)==0x80b50002u);
    assert((uint32_t)parse(&tick,NULL)==0x80b50002u && tick==123);
    int64_t before=realtime_us()/1000000;
    assert(!format(buffer.text,NULL,0) && !parse(&tick,buffer.text));
    int64_t now=(int64_t)(tick-epoch)/1000000;
    assert(before<=now && now<=realtime_us()/1000000);
    puts("PASS: RTC text imports 194 and 196, 2879 offsets, exact buffers and rejection paths");
}
