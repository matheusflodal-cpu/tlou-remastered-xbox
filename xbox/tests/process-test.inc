/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <sys/resource.h>
typedef int32_t (ABI *UsageFn)(int,GuestRusage *);
typedef int32_t (ABI *MaskFn)(int,const GuestSigset *,GuestSigset *);
typedef int32_t (ABI *FillFn)(GuestSigset *);

static uint64_t host_cpu_ns(clockid_t id) {
    struct timespec t;
    assert(!clock_gettime(id,&t));
    return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;
}
static uint64_t host_usage_us(const struct rusage *r) {
    return (uint64_t)(r->ru_utime.tv_sec+r->ru_stime.tv_sec)*1000000+
           r->ru_utime.tv_usec+r->ru_stime.tv_usec;
}
static uint64_t check_usage(int thread) {
    UsageFn usage=(UsageFn)require_function("hHlZQUnlxSM#libkernel");
    ReadClock kernel=(ReadClock)require_function("QBi7HCK03hw#libkernel");
    ReadClock posix=(ReadClock)require_function("lLMT9vJAck0#libScePosix");
    clockid_t id=thread ? CLOCK_THREAD_CPUTIME_ID : CLOCK_PROCESS_CPUTIME_ID;
    uint32_t guest_id=thread ? 14 : 2;
    uint64_t lo=host_cpu_ns(id);
    uint64_t a=clock_ns(kernel,guest_id), b=clock_ns(posix,guest_id);
    assert(lo<=a && a<=b && b<=host_cpu_ns(id));

    struct { uint64_t left; GuestRusage value; uint64_t right; } buf;
    memset(&buf,0xff,sizeof buf);
    struct rusage before,after;
    int who=thread ? RUSAGE_THREAD : RUSAGE_SELF;
    assert(!getrusage(who,&before));
    assert(!usage(thread,&buf.value));
    assert(!getrusage(who,&after));
    assert(buf.left==UINT64_MAX && buf.right==UINT64_MAX);
    GuestTimeval u=buf.value.utime,s=buf.value.stime;
    assert(u.sec>=0 && s.sec>=0 && u.usec>=0 && u.usec<1000000 && s.usec>=0 && s.usec<1000000);
    uint64_t total=(uint64_t)(u.sec+s.sec)*1000000+u.usec+s.usec;
    /* Two sub-microsecond remainders are independently truncated. */
    assert(host_usage_us(&before)<=total+1 && total<=host_usage_us(&after)+1);
    assert(before.ru_minflt<=buf.value.rest[4] && buf.value.rest[4]<=after.ru_minflt);
    assert(before.ru_nvcsw<=buf.value.rest[12] && buf.value.rest[12]<=after.ru_nvcsw);
    return total;
}

static pthread_barrier_t mask_gate;
static void mask_wait(void) {
    int e=pthread_barrier_wait(&mask_gate);
    assert(!e || e==PTHREAD_BARRIER_SERIAL_THREAD);
}
static void *ABI mask_worker(void *arg) {
    MaskFn mask=(MaskFn)require_function("6xVpy0Fdq+I#libkernel");
    GuestSigset current,empty={{0}};
    mask_wait(); /* Parent has changed its mask since creation. */
    assert(!mask(0,NULL,&current) && !memcmp(&current,arg,sizeof current));
    assert(!mask(3,&empty,NULL));
    assert(!mask(0,NULL,&current) && !memcmp(&current,&empty,sizeof current));
    assert(mask(4,&empty,NULL)==-1 && *runtime_errno()==22);
    check_usage(1);
    return arg;
}
static void process_test(void) {
    GuestTimespec ns=guest_cpu_timespec(9999999);
    assert(ns.sec==0 && ns.nsec==999999900);
    GuestTimeval us=guest_cpu_timeval(10000009);
    assert(us.sec==1 && !us.usec);
    ns=guest_cpu_timespec(UINT64_MAX);
    us=guest_cpu_timeval(UINT64_MAX);
    assert(ns.sec==1844674407370LL && ns.nsec==955161500);
    assert(us.sec==ns.sec && us.usec==955161);
    UsageFn usage=(UsageFn)require_function("hHlZQUnlxSM#libkernel");
    assert(!tlou_boot_packaged_export("hHlZQUnlxSM#libScePosix",0));
    GuestRusage sentinel,copy;
    memset(&sentinel,0xa5,sizeof sentinel);
    copy=sentinel;
    assert(usage(2,&sentinel)==-1 && *runtime_errno()==22);
    assert(!memcmp(&sentinel,&copy,sizeof copy));
    assert(usage(0,NULL)==-1 && *runtime_errno()==22);
    uint64_t p=check_usage(0),t=check_usage(1);
    uint64_t start=host_cpu_ns(CLOCK_THREAD_CPUTIME_ID);
    while (host_cpu_ns(CLOCK_THREAD_CPUTIME_ID)-start<5000000) {}
    assert(check_usage(1)>t && check_usage(0)>p);

    MaskFn mask=(MaskFn)require_function("aPcyptbOiZs#libkernel");
    FillFn fill=(FillFn)require_function("VkTAsrZDcJ0#libkernel");
    assert((uintptr_t)mask==require_function("6xVpy0Fdq+I#libkernel"));
    assert(!tlou_boot_packaged_export("aPcyptbOiZs#libScePosix",0));
    assert(!tlou_boot_packaged_export("VADc3MNQ3cM#libkernel",0));
    GuestSigset value,previous,empty={{0}},selected={{1,2,4,0x80000000}};
    assert(fill(NULL)==-1 && *runtime_errno()==22);
    assert(!fill(&value));
    for (int i=0;i<4;i++) assert(value.bits[i]==UINT32_MAX);
    assert(!mask(3,&empty,&previous));
    assert(!mask(1,&value,&value) && !memcmp(&value,&empty,sizeof value));
    GuestSigset full={{0xfffefeff,UINT32_MAX,UINT32_MAX,UINT32_MAX}};
    assert(!mask(99,NULL,&value) && !memcmp(&value,&full,sizeof value));
    value=selected;
    assert(mask(0,&empty,&value)==-1 && *runtime_errno()==22);
    assert(!memcmp(&value,&selected,sizeof value));
    assert(!mask(2,&value,&value) && !memcmp(&value,&full,sizeof value));
    GuestSigset inherited=full;
    for (int i=0;i<4;i++) inherited.bits[i]&=~selected.bits[i];
    assert(!mask(0,NULL,&value) && !memcmp(&value,&inherited,sizeof value));

    Create create=(Create)require_function("OxhIB8LB-PQ#libScePosix");
    Join join=(Join)require_function("h9CcP3J0oVM#libScePosix");
    Thread *child=NULL;
    void *result=NULL;
    assert(!pthread_barrier_init(&mask_gate,NULL,2));
    *runtime_errno()=7;
    assert(!create(&child,NULL,mask_worker,&inherited));
    assert(!mask(3,&selected,NULL));
    mask_wait();
    assert(!join(child,&result) && result==&inherited);
    assert(!pthread_barrier_destroy(&mask_gate));
    assert(*runtime_errno()==7);
    assert(!mask(3,&previous,&value) && !memcmp(&value,&selected,sizeof value));
    puts("PASS: measured CPU clocks, getrusage, mask aliasing and inheritance in a guest thread");
}
