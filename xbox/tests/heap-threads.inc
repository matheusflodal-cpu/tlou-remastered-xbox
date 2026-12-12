/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Run during the second native test initializer, using the relocated 673
 * pointer. The runtime owns the mask/table, the caller owns the header. */
#include <pthread.h>
typedef struct {
    unsigned lane;
    uint64_t *mask,*table;
} HeapLane;
static pthread_barrier_t heap_barrier;
static void heap_wait(void) {
    int rc=pthread_barrier_wait(&heap_barrier);
    assert(!rc || rc==PTHREAD_BARRIER_SERIAL_THREAD);
}
static void *ABI heap_worker(void *arg) {
    HeapLane *lane=arg;
    assert(runtime_application_heap_api()==init_heap);
    heap_wait();
    for (unsigned i=lane->lane;i<64;i+=8) {
        uint64_t info[4]={32,UINT64_C(0xffffffff00000000)|i,0,0};
        ((Trace)trace_slot)((unsigned char *)info);
        assert(info[0]==32 && info[1]==i);
        assert(info[2]==(uintptr_t)lane->mask && info[3]==(uintptr_t)lane->table);
        assert(!lane->table[i]);
        lane->table[i]=i+1;
        __atomic_fetch_or(lane->mask,UINT64_C(1)<<i,__ATOMIC_RELAXED);
    }
    heap_wait();
    assert(__atomic_load_n(lane->mask,__ATOMIC_RELAXED)==UINT64_MAX);
    for (unsigned i=0;i<64;++i) assert(lane->table[i]==i+1);
    return arg;
}
static void heap_threads(uint64_t *mask,uint64_t *table) {
    Create create=(Create)require_function("OxhIB8LB-PQ#libScePosix");
    Join join=(Join)require_function("h9CcP3J0oVM#libScePosix");
    Thread *threads[8]={0};
    HeapLane lanes[8];
    assert(!*mask && !pthread_barrier_init(&heap_barrier,NULL,8));
    for (unsigned i=0;i<8;++i) {
        lanes[i]=(HeapLane){i,mask,table};
        assert(!create(&threads[i],NULL,heap_worker,&lanes[i]));
    }
    for (unsigned i=0;i<8;++i) {
        void *result=NULL;
        assert(!join(threads[i],&result) && result==&lanes[i]);
    }
    assert(!pthread_barrier_destroy(&heap_barrier));
    assert(*mask==UINT64_MAX && init_events==10 && heap_stage==4);
    *mask=0;
    memset(table,0,64*sizeof *table);
    puts("PASS: relocated 673 shares its mask and 64 writable slots across eight guest threads");
}
