/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Call through the same scoped resolver as the loader. Synchronize on the
 * queue lock so neither the trigger nor deletion can precede the sleep. */
#define QERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define QFN(type,nid) ((type)require_function(nid "#libkernel"))
typedef int32_t (ABI *QCreate)(int64_t *,const char *);
typedef int32_t (ABI *QClose)(int64_t);
typedef int32_t (ABI *QEdit)(int64_t,int32_t);
typedef int32_t (ABI *QSend)(int64_t,int32_t,void *);
typedef int32_t (ABI *QWait)(int64_t,GuestEvent *,int32_t,int32_t *,const uint32_t *);
typedef uint64_t (ABI *QRead)(const GuestEvent *);
typedef int32_t (ABI *QFilter)(const GuestEvent *);
typedef void *(ABI *QPayload)(const GuestEvent *);
typedef struct {
    int64_t handle;
    int32_t rc,n;
    GuestEvent ev;
    QWait wait;
    pthread_t thread;
} QueueWaiter;
static void *queue_worker(void *p) {
    QueueWaiter *w=p;
    w->rc=w->wait(w->handle,&w->ev,1,&w->n,NULL);
    return NULL;
}
static void queue_park_pair(QueueWaiter pair[2],int64_t handle,QWait wait_fn) {
    for (unsigned i=0;i<2;i++) {
        pair[i]=(QueueWaiter){.handle=handle,.wait=wait_fn,.n=-1};
        assert(!pthread_create(&pair[i].thread,NULL,queue_worker,&pair[i]));
    }
    for (;;) {
        rp_wait_lock(&eq_lock);
        UserQueue *q=*eq_slot(handle);
        assert(q);
        unsigned count=q->waiters;
        rp_wait_unlock(&eq_lock);
        if (count==2) return;
        sched_yield();
    }
}
static void user_events_test(void) {
    QCreate create=QFN(QCreate,"D0OdFMjp46I");
    QClose drop=QFN(QClose,"jpFjmgAC5AE");
    QEdit add=QFN(QEdit,"4R6-OvI2cEA"),erase=QFN(QEdit,"LJDwdSNTnDg");
    QSend send_event=QFN(QSend,"F6e0kwo4cnk");
    QWait receive=QFN(QWait,"fzyMKs9kim0");
    QRead id=QFN(QRead,"mJ7aghmgvfc"),data=QFN(QRead,"kwGyyjohI50");
    QFilter filter=QFN(QFilter,"23CPPI1tyBY");
    QPayload payload=QFN(QPayload,"vz+pg2zdopI");
    assert(!tlou_boot_packaged_export("D0OdFMjp46I#libScePosix",0));
    assert(!tlou_boot_packaged_export("-YTW+qXc3CQ#libkernel",0));
    int64_t a=-1,b=-1;
    assert(create(NULL,"A")==QERR(22) && create(&a,NULL)==QERR(22));
    assert(create(&a,"012345678901234567890123456789012")==QERR(63) && a==-1);
    assert(!create(&a,"A") && !create(&b,"B") && a!=b);
    int32_t n=-1;
    GuestEvent ev[3]={{0}};
    uint32_t poll=0,us=2500;
    assert(receive(a,NULL,1,&n,&poll)==QERR(14));
    assert(receive(a,ev,1,NULL,&poll)==QERR(14));
    assert(receive(a,ev,0,&n,&poll)==QERR(22) && !n);
    assert(send_event(a,7,NULL)==QERR(2) && erase(a,7)==QERR(2));
    assert(!add(a,7) && !add(a,-1) && !add(b,7));
    assert(receive(a,ev,2,&n,&poll)==QERR(60) && !n);
    struct timespec t0,t1;
    assert(!clock_gettime(CLOCK_MONOTONIC,&t0));
    assert(receive(a,ev,2,&n,&us)==QERR(60) && !n && us==2500);
    assert(!clock_gettime(CLOCK_MONOTONIC,&t1));
    assert((t1.tv_sec-t0.tv_sec)*INT64_C(1000000000)+t1.tv_nsec-t0.tv_nsec>=2400000);
    assert(!send_event(a,-1,NULL) && !send_event(a,7,&b) && !send_event(a,7,&a));
    assert(receive(b,ev,2,&n,&poll)==QERR(60) && !n);
    ev[1].ident=42;
    assert(!receive(a,ev,1,&n,&poll) && n==1 && ev[1].ident==42);
    assert(id(ev)==7 && payload(ev)==&a && filter(ev)==-11 && !data(ev));
    assert(!ev[0].flags && !ev[0].fflags);
    assert(!receive(a,ev,3,&n,&us) && n==2 && id(ev+1)==UINT64_MAX && !payload(ev+1));
    ev[1].data=UINT64_C(0xabc0123456789876);
    assert(data(ev+1)==UINT64_C(0xabc0123456789876));
    assert(!erase(a,-1) && !add(a,7));
    assert(receive(a,ev,2,&n,&poll)==QERR(60) && !n);
    QueueWaiter pair[2];
    queue_park_pair(pair,a,receive);
    assert(!send_event(a,7,&a));
    for (unsigned i=0;i<2;i++) {
        assert(!pthread_join(pair[i].thread,NULL));
        assert(!pair[i].rc && pair[i].n==1 && payload(&pair[i].ev)==&a);
    }
    queue_park_pair(pair,b,receive);
    assert(!drop(b));
    for (unsigned i=0;i<2;i++) {
        assert(!pthread_join(pair[i].thread,NULL));
        assert(pair[i].rc==QERR(9) && !pair[i].n);
    }
    assert(!receive(a,ev,1,&n,NULL) && n==1);
    assert(!drop(a) && drop(a)==QERR(9));
    assert(receive(a,ev,1,&n,NULL)==QERR(9) && n==0);
    assert(!create(&b,"C") && b!=a && add(a,7)==QERR(9));
    assert(!drop(b) && !eq_list);
    puts("PASS: user events, level readiness, queue isolation, timeout, concurrent wake and close");
}
#undef QFN
#undef QERR
