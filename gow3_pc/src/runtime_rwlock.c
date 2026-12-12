/* The registry protects handle lifetime, initialization and thread ownership.
 * Packaged waits atomically release the registry mutex while sleeping. */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sync_wait.h"
#if defined(TLOU_UWP) || defined(TLOU_TEST_MONITOR)
#define RW_MONITOR 1
#endif
#ifdef TLOU_UWP
typedef DWORD RwThread;
static RwThread rw_self(void) { return GetCurrentThreadId(); }
static int rw_same(RwThread a,RwThread b) { return a==b; }
#else
typedef pthread_t RwThread;
static RwThread rw_self(void) { return pthread_self(); }
static int rw_same(RwThread a,RwThread b) { return pthread_equal(a,b); }
#endif
#include <errno.h>
#include <limits.h>
typedef struct Holder {
    RwThread thread;
    unsigned readers, writer, pending;
    struct Holder *next;
} Holder;
typedef struct Rwlock {
#ifdef RW_MONITOR
    RpWaitCondition changed;
    unsigned readers,writing;
#else
    pthread_rwlock_t native;
#endif
    Holder *holders;
    unsigned inflight;
    struct Rwlock *next;
} Rwlock;
typedef struct RwDeadline { int64_t seconds, nanoseconds; } GuestTime;
static RpWaitMutex registry_lock = RP_MUTEX_INIT;
static Rwlock *registry;
static size_t created, reads, writes, unlocks;
static int32_t error(int e) {
    if (!e) return 0;
    unsigned code;
    switch(e) {
    case EPERM: code=1; break;
    case EDEADLK: code=11; break;
    case ENOMEM: code=12; break;
    case EBUSY: code=16; break;
    case EINVAL: code=22; break;
    case EAGAIN: code=35; break;
    case ETIMEDOUT: code=60; break;
    default: fprintf(stderr,"STOP: unmapped rwlock error %d\n",e); exit(21);
    }
    return (int32_t)(UINT32_C(0x80020000)|code);
}
/* All helpers ending in _locked require registry_lock.
 * A found rwlock moves to the front of the registry. New ones went in front, so the
 * game's busiest locks, made at boot, sat behind every one made since: each level load made the
 * walk under registry_lock longer for every lock and unlock of every guest thread (FPS falling
 * over a session; SpartanPort 201a00f, from Awakenchan 0.9.34 beta 9.9). GOW3_RWLOCK_FRONT=0 (or GOW3_REGISTRY_FRONT=0, launcher debug menu): the order as before. */
static Rwlock *find_locked(Rwlock *handle) {
    static int front=-1;
    if (front<0) { const char *e=getenv("GOW3_RWLOCK_FRONT"), *all=getenv("GOW3_REGISTRY_FRONT"); front=!(e && e[0]=='0') && !(all && all[0]=='0'); }
    Rwlock **link=&registry;
    for (Rwlock *r=registry; r; link=&r->next, r=r->next) {
        if (r!=handle) continue;
        if (front && link!=&registry) { *link=r->next; r->next=registry; registry=r; }
        return r;
    }
    return NULL;
}
static int create_locked(Rwlock **out) {
    Rwlock *r=calloc(1,sizeof(*r));
    if (!r) return ENOMEM;
#ifdef RW_MONITOR
    int e=host_queue_init(&r->changed);
#else
    int e=pthread_rwlock_init(&r->native,NULL);
#endif
    if (e) { free(r); return e; }
    r->next=registry; registry=r; *out=r; ++created; return 0;
}
static ABI int32_t rw_init(Rwlock **out, void *const *attr, const char *name) {
    (void)name;
    if (!out || (attr && !*attr)) return error(EINVAL);
    if (attr) return (int32_t)UINT32_C(0x8002002d); /* EOPNOTSUPP */
    rp_wait_lock(&registry_lock);
    /* POSIX allows uninitialized storage, so never read *out during init. */
    int e=create_locked(out);
    rp_wait_unlock(&registry_lock); return error(e);
}
static void prune_locked(Rwlock *r, Holder *h) {
    if (h->readers || h->writer || h->pending) return;
    Holder **link=&r->holders;
    while (*link!=h) link=&(*link)->next;
    *link=h->next; free(h);
}
enum Operation { RW_READ, RW_WRITE, RW_TRY_READ, RW_TRY_WRITE, RW_TIMED_READ, RW_TIMED_WRITE };
static int32_t acquire(Rwlock **handle, enum Operation op, const GuestTime *time) {
    if (!handle) return error(EINVAL);
    int writer=op==RW_WRITE || op==RW_TRY_WRITE || op==RW_TIMED_WRITE;
    int attempt=op==RW_TRY_READ || op==RW_TRY_WRITE;
    int timed=op==RW_TIMED_READ || op==RW_TIMED_WRITE;
    rp_wait_lock(&registry_lock);
    int e=0;
    if (!*handle) e=create_locked(handle);
    Rwlock *r=e ? NULL : find_locked(*handle);
    if (!r) { rp_wait_unlock(&registry_lock); return error(e ? e : EINVAL); }
    Holder *h=r->holders;
    while (h && !rw_same(h->thread,rw_self())) h=h->next;
    if (h && (h->writer || (writer && h->readers))) {
        rp_wait_unlock(&registry_lock); return error(attempt ? EBUSY : EDEADLK);
    }
    if (h && h->readers==UINT_MAX) { rp_wait_unlock(&registry_lock); return error(EAGAIN); }
    if (!h) {
        h=calloc(1,sizeof(*h));
        if (!h) { rp_wait_unlock(&registry_lock); return error(ENOMEM); }
        h->thread=rw_self(); h->next=r->holders; r->holders=h;
    }
    ++r->inflight; ++h->pending;
#ifdef RW_MONITOR
    /* Reader preference allows a current reader to nest even if a writer
     * is waiting. The inflight reference keeps r and h alive across waits. */
    while (r->writing || (writer && r->readers)) {
        if (attempt) { e=EBUSY; break; }
        struct timespec deadline;
        if (timed) {
            if (!time || time->nanoseconds<0 || time->nanoseconds>=1000000000) {
                e=EINVAL; break;
            }
            deadline.tv_sec=(time_t)time->seconds;
            deadline.tv_nsec=(long)time->nanoseconds;
        }
        e=host_queue_wait(&r->changed,&registry_lock,timed ? &deadline : NULL);
        if (e) break;
    }
    if (!e) {
        if (writer) r->writing=1;
        else if (r->readers==UINT_MAX) e=EAGAIN;
        else ++r->readers;
    }
#else
    rp_wait_unlock(&registry_lock);
    /* Timed operations first try the lock, matching POSIX timeout validation. */
    if (attempt || timed) e=writer ? pthread_rwlock_trywrlock(&r->native) : pthread_rwlock_tryrdlock(&r->native);
    else e=writer ? pthread_rwlock_wrlock(&r->native) : pthread_rwlock_rdlock(&r->native);
    if (timed && e==EBUSY) {
        if (!time || time->nanoseconds<0 || time->nanoseconds>=1000000000) e=EINVAL;
        else {
            struct timespec deadline={.tv_sec=(time_t)time->seconds,.tv_nsec=(long)time->nanoseconds};
            e=writer ? pthread_rwlock_timedwrlock(&r->native,&deadline) : pthread_rwlock_timedrdlock(&r->native,&deadline);
        }
    }
    rp_wait_lock(&registry_lock);
#endif
    --r->inflight; --h->pending;
    if (!e) {
        if (writer) { h->writer=1; ++writes; }
        else { ++h->readers; ++reads; }
    }
    prune_locked(r,h);
    rp_wait_unlock(&registry_lock); return error(e);
}
static ABI int32_t rw_read(Rwlock **r) { return acquire(r,RW_READ,NULL); }
static ABI int32_t rw_write(Rwlock **r) { return acquire(r,RW_WRITE,NULL); }
static ABI int32_t rw_tryread(Rwlock **r) { return acquire(r,RW_TRY_READ,NULL); }
static ABI int32_t rw_trywrite(Rwlock **r) { return acquire(r,RW_TRY_WRITE,NULL); }
static ABI int32_t rw_timedread(Rwlock **r,const GuestTime *t) { return acquire(r,RW_TIMED_READ,t); }
static ABI int32_t rw_timedwrite(Rwlock **r,const GuestTime *t) { return acquire(r,RW_TIMED_WRITE,t); }
static ABI int32_t rw_unlock(Rwlock **handle) {
    if (!handle) return error(EINVAL);
    rp_wait_lock(&registry_lock);
    Rwlock *r=find_locked(*handle);
    if (!r) { rp_wait_unlock(&registry_lock); return error(EINVAL); }
    Holder *h=r->holders;
    while (h && !rw_same(h->thread,rw_self())) h=h->next;
    if (!h || (!h->readers && !h->writer)) { rp_wait_unlock(&registry_lock); return error(EPERM); }
#ifdef RW_MONITOR
    int e=0;
    if (h->writer) r->writing=0; else --r->readers;
    if (!r->readers && r->inflight) rp_wait_wake(&r->changed);
#else
    int e=pthread_rwlock_unlock(&r->native);
#endif
    if (!e) { if (h->writer) h->writer=0; else --h->readers; ++unlocks; }
    prune_locked(r,h);
    rp_wait_unlock(&registry_lock); return error(e);
}
static ABI int32_t rw_destroy(Rwlock **handle) {
    if (!handle) return error(EINVAL);
    rp_wait_lock(&registry_lock);
    if (!*handle) { rp_wait_unlock(&registry_lock); return 0; }
    Rwlock *r=find_locked(*handle);
    if (!r) { rp_wait_unlock(&registry_lock); return error(EINVAL); }
    if (r->inflight || r->holders) { rp_wait_unlock(&registry_lock); return error(EBUSY); }
#ifdef RW_MONITOR
    host_queue_destroy(&r->changed);
    int e=0;
#else
    int e=pthread_rwlock_destroy(&r->native);
#endif
    if (!e) {
        Rwlock **link=&registry;
        while (*link!=r) link=&(*link)->next;
        *link=r->next; free(r); *handle=(Rwlock *)(uintptr_t)1;
    }
    rp_wait_unlock(&registry_lock); return error(e);
}
uintptr_t runtime_rwlock_resolve(const char *name) {
    if (!strcmp(name,"6ULAa0fq4jA#libkernel")) return (uintptr_t)rw_init;
    if (!strcmp(name,"BB+kb08Tl9A#libkernel")) return (uintptr_t)rw_destroy;
    if (!strcmp(name,"Ox9i0c7L5w0#libkernel")) return (uintptr_t)rw_read;
    if (!strcmp(name,"mqdNorrB+gI#libkernel")) return (uintptr_t)rw_write;
    if (!strcmp(name,"XD3mDeybCnk#libkernel")) return (uintptr_t)rw_tryread;
    if (!strcmp(name,"bIHoZCTomsI#libkernel")) return (uintptr_t)rw_trywrite;
    if (!strcmp(name,"+L98PIbGttk#libkernel")) return (uintptr_t)rw_unlock;
    if (!strcmp(name,"iPtZRWICjrM#libkernel")) return (uintptr_t)rw_timedread;
    if (!strcmp(name,"adh--6nIqTk#libkernel")) return (uintptr_t)rw_timedwrite;
    return 0;
}
void runtime_rwlock_report(void) {
    rp_wait_lock(&registry_lock);
    printf("Runtime: rwlocks created=%zu, reads=%zu, writes=%zu, unlocks=%zu\n",created,reads,writes,unlocks);
    rp_wait_unlock(&registry_lock);
}
