/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Use compiled SysV test functions instead of jumping into fixture data. */
#include "../platform/boot_initializers.inc"
extern void test_init_plan(TlouInitPlan *,unsigned char *,const TlouBootHeader *,
                           const Segment *,const LinkedModule *,uint64_t);
static uintptr_t registration_slot,trace_slot;
static void *init_thread;
static void **init_heap;
static unsigned init_step;
#include "heap-threads.inc"

static int ABI first_test_init(uint64_t argc,void *argv,void *param) {
    assert(!argc && !argv && !param && !init_step);
    init_thread=((Self)require_function("EotR8a3ASf4#libScePosix"))();
    assert(init_thread && init_events==3);
    heap_sequence_test(registration_slot,trace_slot);
    init_heap=runtime_application_heap_api();
    assert(init_heap && heap_stage==4 && init_events==7);
    ++init_step;
    return 0;
}
static int ABI second_test_init(uint64_t argc,void *argv,void *param) {
    assert(!argc && !argv && !param && init_step==1 && init_events==10);
    assert(((Self)require_function("EotR8a3ASf4#libScePosix"))()==init_thread);
    assert(runtime_application_heap_api()==init_heap);
    uint64_t info[4]={32,UINT64_MAX,0,0};
    ((Trace)trace_slot)((unsigned char *)info);
    assert(info[0]==32 && info[1]==UINT32_MAX && info[2] && info[3]);
    heap_threads((uint64_t *)info[2],(uint64_t *)info[3]);
    assert(heap_stage==4 && init_events==10);
    ++init_step;
    return 0;
}
static int ABI verify_existing_heap(uint64_t argc,void *argv,void *param) {
    assert(!argc && !argv && !param && runtime_application_heap_api()==init_heap);
    assert(heap_stage==4 && init_events==3);
    return 0;
}
static int ABI fail_test_init(uint64_t argc,void *argv,void *param) {
    assert(!argc && !argv && !param);
    return -37;
}
static void initializer_test(unsigned char *image,const TlouBootHeader *h,const Segment *segments,
        const LinkedModule *modules,uint64_t count,uintptr_t registration,uintptr_t tracing) {
    TlouInitPlan plan={0};
    test_init_plan(&plan,image,h,segments,modules,count);
    registration_slot=registration;
    trace_slot=tracing;
    plan.targets[0].entry=(void *)first_test_init;
    plan.targets[1].entry=NULL;
    assert(tlou_boot_call_init(&plan)!=0 && !init_events && !init_step);
    plan.targets[1].entry=(void *)second_test_init;
    assert(!tlou_boot_call_init(&plan) && init_step==2 && init_events==12);
    assert(!strcmp(init_log[0],"Game module 0 initializer: START offset=28672"));
    assert(!strcmp(init_log[1],"Module init: attaching guest thread"));
    assert(!strcmp(init_log[2],"Module init: calling guest initializer"));
    assert(!strcmp(init_log[7],"Game module 0 initializer returned 0"));
    assert(!strcmp(init_log[8],"Game module 1 initializer: START offset=24592"));
    assert(!strcmp(init_log[9],"Module init: calling guest initializer"));
    assert(!strcmp(init_log[10],"Game module 1 initializer returned 0"));
    assert(!strcmp(init_log[11],"Module init: all linked initializers returned 0 (entry not called)"));
    init_events=0;
    plan.targets[0].entry=(void *)fail_test_init;
    assert(tlou_boot_call_init(&plan)==-37 && init_events==4 && init_step==2);
    assert(!strcmp(init_log[3],"Game module 0 initializer returned -37"));
    init_events=0;
    plan.targets[0].entry=(void *)verify_existing_heap;
    plan.targets[1].entry=(void *)fail_test_init;
    assert(tlou_boot_call_init(&plan)==-37 && init_events==7);
    assert(!strcmp(init_log[6],"Game module 1 initializer returned -37"));
    puts("PASS: linked initializer order, shared thread/heap through 673 and error propagation from either module");
}
