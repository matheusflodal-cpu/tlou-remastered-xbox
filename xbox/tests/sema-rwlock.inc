/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Invoke real NID exports. Queue snapshots and barriers replace sleep-based
 * ordering; the runner bounds each process in case a wakeup is lost. */
#include <sched.h>
#define KERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define KFN(type,nid) ((type)require_function(nid "#libkernel"))
typedef int32_t (ABI *SemaCreate)(uint32_t *,const char *,uint32_t,int32_t,int32_t,const void *);
typedef int32_t (ABI *SemaCount)(uint32_t,int32_t);
typedef int32_t (ABI *SemaWait)(uint32_t,int32_t,uint32_t *);
typedef int32_t (ABI *SemaCancel)(uint32_t,int32_t,int32_t *);
typedef int32_t (ABI *SemaDelete)(uint32_t);
typedef struct {
    uint32_t id;
    int32_t need, result;
    uint32_t remaining;
    pthread_t worker;
} SemaJob;
static void *sema_worker(void *arg) {
    SemaJob *j=arg;
    j->result=KFN(SemaWait,"Zxa0VhQVTsk")(j->id,j->need,&j->remaining);
    return NULL;
}
static void enqueue_job(SemaJob *j,uint32_t id,int need,unsigned expected) {
    j->id=id;
    j->need=need;
    j->remaining=5000000;
    assert(!pthread_create(&j->worker,NULL,sema_worker,j));
    while (runtime_sema_waiters(id)!=expected) sched_yield();
}
static void sema_test(void) {
    SemaCreate make=KFN(SemaCreate,"188x57JYp0g");
    SemaCount poll=KFN(SemaCount,"12wOHk8ywb0");
    SemaCount post=KFN(SemaCount,"4czppHBiriw");
    SemaWait wait=KFN(SemaWait,"Zxa0VhQVTsk");
    SemaDelete drop=KFN(SemaDelete,"R1Jvn8bSCW8");
    SemaCancel cancel=KFN(SemaCancel,"4DM06U2BNEY");
    assert(!tlou_boot_runtime_import("188x57JYp0g#libScePosix",0));
    uint32_t id=0;
    assert(make(&id,"bad",0,4,3,NULL)==KERR(22));
    assert(make(&id,"unsupported",0,1,3,&id)==KERR(45));
    assert(!make(&id,"queue",1,1,3,NULL));
    assert(poll(id,0)==KERR(22) && poll(id,2)==KERR(16));
    assert(post(id,3)==KERR(22) && !poll(id,1));
    uint32_t budget=0;
    assert(wait(id,1,&budget)==KERR(60));
    budget=2000;
    assert(wait(id,1,&budget)==KERR(60) && !budget && !runtime_sema_waiters(id));
    SemaJob first,second;
    enqueue_job(&first,id,2,1);
    enqueue_job(&second,id,2,2);
    assert(!post(id,1) && runtime_sema_waiters(id)==2);
    assert(!post(id,1) && !pthread_join(first.worker,NULL));
    assert(!first.result && first.remaining>0 && first.remaining<=5000000);
    assert(runtime_sema_waiters(id)==1);
    int32_t released=0;
    assert(!cancel(id,-1,&released) && released==1);
    assert(!pthread_join(second.worker,NULL));
    assert(second.result==KERR(85) && !second.remaining);
    assert(!poll(id,1) && poll(id,1)==KERR(16));
    enqueue_job(&first,id,1,1);
    enqueue_job(&second,id,1,2);
    assert(!drop(id));
    assert(!pthread_join(first.worker,NULL) && !pthread_join(second.worker,NULL));
    assert(first.result==KERR(13) && second.result==KERR(13));
    assert(post(id,1)==KERR(3) && drop(id)==KERR(3));
    puts("PASS: semaphore counts, queue, timeout, cancellation and deletion with waiters");
}

typedef struct Rwlock RwHandle;
typedef int32_t (ABI *RwCreate)(RwHandle **,void *const *,const char *);
typedef int32_t (ABI *RwOp)(RwHandle **);
typedef struct RwDeadline { int64_t seconds,nanoseconds; } RwDeadline;
typedef int32_t (ABI *RwTimed)(RwHandle **,const RwDeadline *);
static RwHandle *rw;
static pthread_barrier_t rw_gate;
static void rw_sync(void) {
    int e=pthread_barrier_wait(&rw_gate);
    assert(!e || e==PTHREAD_BARRIER_SERIAL_THREAD);
}
static void *rw_reader(void *unused) {
    (void)unused;
    RwOp unlock=KFN(RwOp,"+L98PIbGttk");
    assert(unlock(&rw)==KERR(1));
    assert(!KFN(RwOp,"XD3mDeybCnk")(&rw));
    rw_sync();
    rw_sync();
    assert(!unlock(&rw));
    return NULL;
}
static void *rw_writer(void *unused) {
    (void)unused;
    assert(KFN(RwOp,"bIHoZCTomsI")(&rw)==KERR(16));
    RwDeadline past={1,0}, invalid={0,1000000000};
    RwTimed timed=KFN(RwTimed,"adh--6nIqTk");
    assert(timed(&rw,&invalid)==KERR(22));
    assert(timed(&rw,&past)==KERR(60));
    rw_sync();
    assert(!KFN(RwOp,"mqdNorrB+gI")(&rw));
    rw_sync();
    rw_sync();
    assert(!KFN(RwOp,"+L98PIbGttk")(&rw));
    return NULL;
}
static void rwlock_test(void) {
    RwCreate init=KFN(RwCreate,"6ULAa0fq4jA");
    RwOp drop=KFN(RwOp,"BB+kb08Tl9A");
    RwOp read_lock=KFN(RwOp,"Ox9i0c7L5w0");
    RwOp try_read=KFN(RwOp,"XD3mDeybCnk");
    RwOp try_write=KFN(RwOp,"bIHoZCTomsI");
    RwOp write_lock=KFN(RwOp,"mqdNorrB+gI");
    RwOp unlock=KFN(RwOp,"+L98PIbGttk");
    assert(!tlou_boot_runtime_import("6ULAa0fq4jA#libScePosix",0));
    assert(!pthread_barrier_init(&rw_gate,NULL,2));
    assert(!init(&rw,NULL,"ownership") && !read_lock(&rw) && !read_lock(&rw));
    assert(drop(&rw)==KERR(16) && write_lock(&rw)==KERR(11));
    pthread_t other;
    assert(!pthread_create(&other,NULL,rw_reader,NULL));
    rw_sync();
    assert(!unlock(&rw) && !unlock(&rw));
    assert(try_write(&rw)==KERR(16)); /* peer still reading */
    rw_sync();
    assert(!pthread_join(other,NULL));
    assert(!read_lock(&rw));
    assert(!pthread_create(&other,NULL,rw_writer,NULL));
    rw_sync();
    assert(!unlock(&rw));
    rw_sync();
    assert(try_read(&rw)==KERR(16) && unlock(&rw)==KERR(1));
    RwDeadline past={1,0};
    assert(KFN(RwTimed,"iPtZRWICjrM")(&rw,&past)==KERR(60));
    rw_sync();
    assert(!pthread_join(other,NULL));
    assert(!try_write(&rw) && !unlock(&rw));
    assert(!drop(&rw) && read_lock(&rw)==KERR(22));
    RwHandle *lazy=NULL;
    assert(!read_lock(&lazy) && !unlock(&lazy) && !drop(&lazy));
    assert(!pthread_barrier_destroy(&rw_gate));
    puts("PASS: nested and concurrent readers, writer exclusion, timed waits and ownership");
}
#undef KERR
#undef KFN
