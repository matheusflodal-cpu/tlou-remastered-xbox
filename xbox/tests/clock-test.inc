/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "guest_clock.h"
#include "../platform/clock_calibration.h"
#include <time.h>
#include <x86intrin.h>
typedef int32_t (ABI *ReadClock)(uint32_t,GuestTimespec *);
typedef uint64_t (ABI *ReadTicks)(void);
typedef int32_t (ABI *SleepUs)(uint32_t);
typedef int32_t (ABI *SleepNs)(const GuestTimespec *,GuestTimespec *);
typedef int32_t (ABI *TimeOfDay)(GuestTimeval *,GuestTimezone *);
typedef int32_t (ABI *KernelTimeOfDay)(GuestTimeval *);
typedef int32_t (ABI *IntService)(void);
static uint64_t clock_ns(ReadClock read_clock,uint32_t id) {
    GuestTimespec t;
    assert(!read_clock(id,&t) && t.sec>=0 && t.nsec>=0 && t.nsec<1000000000);
    return (uint64_t)t.sec*1000000000+(uint64_t)t.nsec;
}
static void *clock_worker(void *arg) {
    ReadClock read_clock=(ReadClock)require_function("lLMT9vJAck0#libScePosix");
    uint64_t previous=clock_ns(read_clock,4);
    for (int i=0;i<1000;++i) {
        uint64_t now=clock_ns(read_clock,4);
        assert(now>=previous);
        previous=now;
    }
    GuestTimespec t;
    assert(read_clock(99,&t)==-1 && *runtime_errno()==22);
    return arg;
}
static void clock_test(void) {
    assert(!tlou_boot_packaged_export("-2IRUCO--PM#libkernel",0));
    assert(!tlou_boot_packaged_export("1j3S3n-tTW4#libkernel",0));
    uint64_t good[]={2600000001,2599999999,8000000000ULL};
    uint64_t noisy[]={3000000000,2000000000,1000000000};
    uint64_t missing[]={0,2500000000,0};
    assert(tlou_clock_select_hz(good)==2600000001);
    assert(!tlou_clock_select_hz(noisy) && !tlou_clock_select_hz(missing));
    assert(tlou_clock_ticks_ns(UINT64_C(864000000001),10000000)==UINT64_C(86400000000100));
    assert(tlou_clock_ticks_ns(2,3)==666666666);
    uint64_t measured=tlou_boot_clock_start();
    assert(measured);
    ReadClock kernel=(ReadClock)require_function("QBi7HCK03hw#libkernel");
    ReadClock posix=(ReadClock)require_function("lLMT9vJAck0#libkernel");
    assert((uintptr_t)posix==require_function("lLMT9vJAck0#libScePosix"));
    assert(!tlou_boot_packaged_export("QBi7HCK03hw#libScePosix",0));
    assert(!tlou_boot_packaged_export("QcteRwbsnV0#libc",0));
    ReadTicks process=(ReadTicks)require_function("4J2sUJmuHZQ#libkernel");
    ReadTicks tsc=(ReadTicks)require_function("-2IRUCO--PM#libkernel");
    ReadTicks frequency=(ReadTicks)require_function("1j3S3n-tTW4#libkernel");
    assert(frequency()==measured);
    SleepUs pause_kernel=(SleepUs)require_function("1jfXLRVzisc#libkernel");
    SleepUs pause_posix=(SleepUs)require_function("QcteRwbsnV0#libScePosix");
    SleepNs pause_ns=(SleepNs)require_function("yS8U2TGCe1A#libkernel");
    assert(((IntService)require_function("k+AXqu2-eBc#libkernel"))()==16384);
    assert(!((IntService)require_function("6XG4B33N09g#libkernel"))());
    GuestTimespec tmp={0};
    *runtime_errno()=7;
    assert((uint32_t)kernel(99,&tmp)==0x80020016u && *runtime_errno()==7);
    assert((uint32_t)kernel(0,NULL)==0x80020016u);
    assert(!kernel(14,&tmp) && *runtime_errno()==7);
    assert(!posix(2,&tmp) && *runtime_errno()==7);
    assert(posix(4,NULL)==-1 && *runtime_errno()==22);
    const GuestTimespec bad[]={{-1,0},{0,-1},{0,1000000000},{INT64_MAX,0}};
    for (size_t i=0;i<sizeof bad/sizeof bad[0];++i)
        assert(pause_ns(&bad[i],NULL)==-1 && *runtime_errno()==22);
    assert(pause_ns(NULL,NULL)==-1 && *runtime_errno()==22);
    assert(!kernel(13,&tmp) && !tmp.nsec);
    GuestTimeval tv;
    GuestTimezone zone;
    TimeOfDay tod=(TimeOfDay)require_function("n88vx3C5nW8#libkernel");
    KernelTimeOfDay ktod=(KernelTimeOfDay)require_function("ejekcaNQNq0#libkernel");
    assert((uint32_t)ktod(NULL)==0x80020016u);
    /* time(NULL) can still report the previous second at a rollover.
     * Bracket the calls at the actual precision of the guest timeval. */
    int64_t before=realtime_us();
    assert(!tod(&tv,&zone));
    int64_t observed=tv.sec*1000000+tv.usec;
    assert(before<=observed && observed<=realtime_us());
    assert(tv.usec>=0 && tv.usec<1000000 && zone.minuteswest>=-840 && zone.minuteswest<=840);
    before=realtime_us();
    assert(!ktod(&tv));
    observed=tv.sec*1000000+tv.usec;
    assert(before<=observed && observed<=realtime_us());
    before=realtime_us();
    observed=(int64_t)(clock_ns(kernel,9)/1000);
    assert(before<=observed && observed<=realtime_us());
    uint64_t elapsed0=clock_ns(kernel,15), us0=process();
    uint64_t outer0=tsc(), t0=clock_ns(kernel,4), ticks0=tsc();
    GuestTimespec request={0,1500001}, rem={-1,-1};
    assert(!pause_kernel(10000) && !pause_posix(10000));
    assert(!pause_ns(&request,&rem) && !rem.sec && !rem.nsec);
    uint64_t ticks1=tsc(), t1=clock_ns(posix,4), outer1=tsc();
    uint64_t us1=process(), elapsed1=clock_ns(kernel,15);
    assert(t1>=t0+21500001 && ticks1>ticks0);
    assert(us1>=us0+21500 && elapsed1>=elapsed0+21500001);
    assert(elapsed0/1000<=us0 && us1<=elapsed1/1000);
    double ratio=(double)(ticks1-ticks0)*1e9/(double)measured/(double)(t1-t0);
    /* A descheduled test thread may be paused between either pair of
     * clock reads. Compare against both inner and outer TSC intervals. */
    double outer_ratio=(double)(outer1-outer0)*1e9/(double)measured/(double)(t1-t0);
    assert(outer_ratio>0.95 && ratio<1.05);
    _mm_lfence();
    uint64_t raw=__rdtsc(), imported=tsc();
    assert(imported>=raw && imported<=__rdtsc());
    *runtime_errno()=7;
    pthread_t workers[4];
    for (int i=0;i<4;++i) assert(!pthread_create(&workers[i],NULL,clock_worker,NULL));
    for (int i=0;i<4;++i) assert(!pthread_join(workers[i],NULL));
    assert(*runtime_errno()==7);
    printf("PASS: clock ABI, sleep, per-thread errno and TSC (%llu Hz, ratio %.5f)\n",
        (unsigned long long)measured,ratio);
}
