/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A short-lived registry lock protects handle publication and transitions.
 * It is never held across guest code. Each object has its own wait queue.
 * The original region-lock adapter selects SRW locks on UWP and pthreads
 * in the Linux diagnostic build. */
#include "rwlock_rp.h"
#include <limits.h>
static RpWaitMutex monitor=RP_MUTEX_INIT;
static _Thread_local char owner_token;
typedef struct GuestMutex {
    RpWaitCondition available;
    void *owner;
    unsigned depth, users;
    int type;
} GuestMutex;
typedef struct GuestCond {
    RpWaitCondition changed;
    unsigned users;
} GuestCond;
#define SYNC_TIMEOUT ((int32_t)UINT32_C(0x8002003c))

static int32_t queue_init(RpWaitCondition *q) {
#ifdef TLOU_UWP
    InitializeConditionVariable(q);
    return 0;
#else
    return orbis_error(pthread_cond_init(q,NULL));
#endif
}
static void queue_destroy(RpWaitCondition *q) {
#ifndef TLOU_UWP
    if (pthread_cond_destroy(q)) abort();
#else
    (void)q; /* CONDITION_VARIABLE has no release operation. */
#endif
}
static void wake_one(RpWaitCondition *q) {
#ifdef TLOU_UWP
    WakeConditionVariable(q);
#else
    pthread_cond_signal(q);
#endif
}
static int deadline_after(struct timespec *end,uint32_t usec) {
    if (timespec_get(end,TIME_UTC)!=TIME_UTC) return -1;
    uint64_t ns=(uint64_t)end->tv_nsec+(uint64_t)usec*1000;
    end->tv_sec+=(time_t)(ns/1000000000);
    end->tv_nsec=(long)(ns%1000000000);
    return 0;
}
static int32_t queue_wait(RpWaitCondition *q,const struct timespec *end) {
    if (!end) { rp_wait_sleep(q,&monitor); return 0; }
#ifdef TLOU_UWP
    for (;;) {
        struct timespec now;
        if (timespec_get(&now,TIME_UTC)!=TIME_UTC) return orbis_error(EINVAL);
        if (end->tv_sec<now.tv_sec ||
            (end->tv_sec==now.tv_sec && end->tv_nsec<=now.tv_nsec)) return SYNC_TIMEOUT;
        /* Bound the subtraction before conversion for very distant deadlines. */
        DWORD ms=60000;
        if (end->tv_sec-now.tv_sec<60) {
            int64_t ns=(end->tv_sec-now.tv_sec)*INT64_C(1000000000)+end->tv_nsec-now.tv_nsec;
            ms=(DWORD)((ns+999999)/1000000);
        }
        if (SleepConditionVariableSRW(q,&monitor,ms,0)) return 0;
        if (GetLastError()!=ERROR_TIMEOUT) return orbis_error(EINVAL);
    }
#else
    int e=pthread_cond_timedwait(q,&monitor,end);
    return e==ETIMEDOUT ? SYNC_TIMEOUT : orbis_error(e);
#endif
}
static int32_t new_mutex(GuestMutex **out,int type) {
    GuestMutex *m=calloc(1,sizeof(*m));
    if (!m) return orbis_error(ENOMEM);
    int32_t e=queue_init(&m->available);
    if (e) { free(m); return e; }
    m->type=type;
    *out=m; __atomic_add_fetch(&created,1,__ATOMIC_RELAXED);
    return 0;
}
static ABI int32_t mutex_init(GuestMutex **out,GuestAttr **attr,const char *name) {
    (void)name;
    if (!out || (attr && !*attr)) return orbis_error(EINVAL);
    int type=attr ? (*attr)->type : 1;
    if (type<1 || type>4) return orbis_error(EINVAL);
    rp_wait_lock(&monitor);
    int32_t e=new_mutex(out,type);
    rp_wait_unlock(&monitor);
    return e;
}
static int32_t take_mutex(GuestMutex *m,int try_only,const struct timespec *end) {
    if (m->owner==&owner_token) {
        if (m->type==2) {
            if (m->depth==UINT_MAX) return orbis_error(EAGAIN);
            ++m->depth;
            return 0;
        }
        if (m->type!=3 && !try_only) return orbis_error(EDEADLK);
    }
    if (m->owner && try_only) return orbis_error(EBUSY);
    while (m->owner) {
        ++m->users;
        int32_t e=queue_wait(&m->available,end);
        --m->users;
        if (e && m->owner) return e;
    }
    m->owner=&owner_token; m->depth=1;
    return 0;
}
static int32_t lock_slot(GuestMutex **slot,int try_only,const struct timespec *end) {
    if (!slot) return orbis_error(EINVAL);
    rp_wait_lock(&monitor);
    int32_t e=0;
    if ((uintptr_t)*slot<2) e=new_mutex(slot,1);
    else if ((uintptr_t)*slot==2) e=orbis_error(EINVAL);
    if (!e) e=take_mutex(*slot,try_only,end);
    if (!e) __atomic_add_fetch(&locks,1,__ATOMIC_RELAXED);
    rp_wait_unlock(&monitor);
    return e;
}
static ABI int32_t mutex_lock(GuestMutex **m) { return lock_slot(m,0,NULL); }
static ABI int32_t mutex_trylock(GuestMutex **m) { return lock_slot(m,1,NULL); }
static ABI int32_t mutex_timedlock(GuestMutex **m,uint32_t usec) {
    struct timespec end;
    if (deadline_after(&end,usec)) return orbis_error(EINVAL);
    return lock_slot(m,0,&end);
}
static void relinquish(GuestMutex *m) {
    m->owner=NULL; m->depth=0;
    wake_one(&m->available);
}
static ABI int32_t mutex_unlock(GuestMutex **slot) {
    if (!slot) return orbis_error(EINVAL);
    rp_wait_lock(&monitor);
    GuestMutex *m=*slot;
    int32_t e=0;
    if ((uintptr_t)m==2) e=orbis_error(EINVAL);
    else if ((uintptr_t)m<2 || m->owner!=&owner_token) e=orbis_error(EPERM);
    else {
        if (!--m->depth) relinquish(m);
        __atomic_add_fetch(&unlocks,1,__ATOMIC_RELAXED);
    }
    rp_wait_unlock(&monitor);
    return e;
}
static ABI int32_t mutex_destroy(GuestMutex **slot) {
    if (!slot) return orbis_error(EINVAL);
    rp_wait_lock(&monitor);
    GuestMutex *m=*slot;
    int32_t e=0;
    if ((uintptr_t)m==2) e=orbis_error(EINVAL);
    else if ((uintptr_t)m>2 && (m->owner || m->users)) e=orbis_error(EBUSY);
    else {
        if ((uintptr_t)m>2) { queue_destroy(&m->available); free(m); }
        *slot=(GuestMutex *)(uintptr_t)2;
    }
    rp_wait_unlock(&monitor);
    return e;
}
static int32_t new_cond(GuestCond **out) {
    GuestCond *c=calloc(1,sizeof(*c));
    if (!c) return orbis_error(ENOMEM);
    int32_t e=queue_init(&c->changed);
    if (e) { free(c); return e; }
    *out=c; __atomic_add_fetch(&conds,1,__ATOMIC_RELAXED);
    return 0;
}
static ABI int32_t cond_init(GuestCond **out,void **attr,const char *name) {
    (void)name;
    if (!out || (attr && !*attr)) return orbis_error(EINVAL);
    rp_wait_lock(&monitor);
    int32_t e=new_cond(out);
    rp_wait_unlock(&monitor);
    return e;
}
static ABI int32_t cond_destroy(GuestCond **slot) {
    if (!slot) return orbis_error(EINVAL);
    rp_wait_lock(&monitor);
    GuestCond *c=*slot;
    int32_t e=0;
    if ((uintptr_t)c==2) e=orbis_error(EINVAL);
    else if ((uintptr_t)c>2 && c->users) e=orbis_error(EBUSY);
    else {
        if ((uintptr_t)c>2) { queue_destroy(&c->changed); free(c); }
        *slot=NULL;
    }
    rp_wait_unlock(&monitor);
    return e;
}
static int32_t ensure_cond(GuestCond **slot) {
    if (!slot || (uintptr_t)*slot==2) return orbis_error(EINVAL);
    return (uintptr_t)*slot<2 ? new_cond(slot) : 0;
}
static int32_t cond_wait_until(GuestCond **slot,GuestMutex **lock,const struct timespec *end) {
    if (!lock) return orbis_error(EINVAL);
    rp_wait_lock(&monitor);
    GuestMutex *m=*lock;
    int32_t e=ensure_cond(slot);
    if (!e && (uintptr_t)m<3) e=orbis_error(EINVAL);
    if (!e && m->owner!=&owner_token) e=orbis_error(EPERM);
    if (!e) {
        GuestCond *c=*slot;
        unsigned depth=m->depth;
        __atomic_add_fetch(&waits,1,__ATOMIC_RELAXED); ++c->users; ++m->users;
        relinquish(m);
        e=queue_wait(&c->changed,end);
        /* The timeout covers only the condition wait. Always reacquire. */
        if (take_mutex(m,0,NULL)) abort();
        m->depth=depth;
        --m->users; --c->users;
    }
    rp_wait_unlock(&monitor);
    return e;
}
static ABI int32_t cond_wait(GuestCond **c,GuestMutex **m) {
    return cond_wait_until(c,m,NULL);
}
static ABI int32_t cond_timedwait(GuestCond **c,GuestMutex **m,uint32_t usec) {
    struct timespec end;
    if (deadline_after(&end,usec)) return orbis_error(EINVAL);
    return cond_wait_until(c,m,&end);
}
static int32_t cond_wake(GuestCond **slot,int all) {
    rp_wait_lock(&monitor);
    int32_t e=ensure_cond(slot);
    if (!e) {
        __atomic_add_fetch(&wakeups,1,__ATOMIC_RELAXED);
        if (all) rp_wait_wake(&(*slot)->changed);
        else wake_one(&(*slot)->changed);
    }
    rp_wait_unlock(&monitor);
    return e;
}
static ABI int32_t cond_signal(GuestCond **c) { return cond_wake(c,0); }
static ABI int32_t cond_broadcast(GuestCond **c) { return cond_wake(c,1); }
#undef SYNC_TIMEOUT
