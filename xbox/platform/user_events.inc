/* SPDX-License-Identifier: GPL-2.0-or-later */
/* User-event subset of gow3_pc/gpu/shadps4/core/libraries/kernel/equeue.{h,cpp}.
 * The probe has no GPU event dispatcher. Use the shared runtime wait primitives
 * for level-triggered user events only. No video, timer or I/O registrations. */
#include "sync_wait.h"
#define EQ_ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
typedef struct {
    uint64_t ident;
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    uint64_t data;
    void *udata;
} GuestEvent;
_Static_assert(sizeof(GuestEvent)==32 && offsetof(GuestEvent,filter)==8 &&
    offsetof(GuestEvent,data)==16 && offsetof(GuestEvent,udata)==24,"kernel event ABI");
typedef struct UserEvent {
    GuestEvent event;
    int ready;
    struct UserEvent *next;
} UserEvent;
typedef struct UserQueue {
    int64_t handle;
    RpWaitCondition changed;
    unsigned waiters;
    int closed;
    UserEvent *events;
    struct UserQueue *next;
} UserQueue;
static RpWaitMutex eq_lock=RP_MUTEX_INIT;
static UserQueue *eq_list;
static int64_t eq_next=0x40000; /* Same separate handle range as NextEqueueHandle. */

static UserQueue **eq_slot(int64_t handle) {
    UserQueue **p=&eq_list;
    while (*p && (*p)->handle!=handle) p=&(*p)->next;
    return p;
}
static void eq_destroy(UserQueue *q) {
    while (q->events) {
        UserEvent *e=q->events;
        q->events=e->next;
        free(e);
    }
    host_queue_destroy(&q->changed);
    free(q);
}
static ABI int32_t eq_create(int64_t *handle,const char *name) {
    if (!handle || !name) return EQ_ERR(22);
    for (unsigned i=0;name[i];++i) if (i==32) return EQ_ERR(63);
    UserQueue *q=calloc(1,sizeof(*q));
    if (!q) return EQ_ERR(12);
    if (host_queue_init(&q->changed)) { free(q); return EQ_ERR(12); }
    rp_wait_lock(&eq_lock);
    if (eq_next>INT32_MAX) {
        rp_wait_unlock(&eq_lock);
        eq_destroy(q);
        return EQ_ERR(24);
    }
    *handle=q->handle=eq_next++;
    q->next=eq_list;
    eq_list=q;
    rp_wait_unlock(&eq_lock);
    return 0;
}
static ABI int32_t eq_delete(int64_t handle) {
    rp_wait_lock(&eq_lock);
    UserQueue **slot=eq_slot(handle);
    UserQueue *q=*slot;
    if (!q) { rp_wait_unlock(&eq_lock); return EQ_ERR(9); }
    *slot=q->next;
    q->closed=1;
    /* Stop new lookups immediately. The last sleeping caller releases storage. */
    if (q->waiters) rp_wait_wake(&q->changed);
    else eq_destroy(q);
    rp_wait_unlock(&eq_lock);
    return 0;
}
enum EqOperation { EQ_ADD, EQ_REMOVE, EQ_TRIGGER };
static int32_t eq_edit(int64_t handle,int32_t id,enum EqOperation op,void *payload) {
    rp_wait_lock(&eq_lock);
    UserQueue *q=*eq_slot(handle);
    if (!q) { rp_wait_unlock(&eq_lock); return EQ_ERR(9); }
    UserEvent **p=&q->events;
    uint64_t ident=(uint64_t)(int64_t)id;
    while (*p && (*p)->event.ident!=ident) p=&(*p)->next;
    UserEvent *e=*p;
    int32_t result=0;
    if (op==EQ_ADD) {
        if (!e) *p=e=calloc(1,sizeof(*e));
        if (!e) result=EQ_ERR(12);
        else {
            /* Re-registering replaces the old event in place. */
            e->event=(GuestEvent){.ident=ident,.filter=-11};
            e->ready=0;
        }
    } else if (!e) result=EQ_ERR(2);
    else if (op==EQ_REMOVE) {
        *p=e->next;
        free(e);
    } else {
        e->ready=1;
        e->event.udata=payload;
        rp_wait_wake(&q->changed);
    }
    rp_wait_unlock(&eq_lock);
    return result;
}
static ABI int32_t eq_add(int64_t h,int32_t id) { return eq_edit(h,id,EQ_ADD,NULL); }
static ABI int32_t eq_remove(int64_t h,int32_t id) { return eq_edit(h,id,EQ_REMOVE,NULL); }
static ABI int32_t eq_trigger(int64_t h,int32_t id,void *p) { return eq_edit(h,id,EQ_TRIGGER,p); }
static ABI uint64_t eq_id(const GuestEvent *e) { return e->ident; }
static ABI uint64_t eq_data(const GuestEvent *e) { return e->data; }
static ABI int32_t eq_filter(const GuestEvent *e) { return e->filter; }
static ABI void *eq_payload(const GuestEvent *e) { return e->udata; }

static ABI int32_t eq_wait(int64_t h,GuestEvent *events,int32_t limit,int32_t *out,
                           const uint32_t *timeout) {
    if (!out) return EQ_ERR(14);
    *out=0;
    if (limit<1) return EQ_ERR(22);
    if (!events) return EQ_ERR(14);
    const uint32_t us=timeout ? *timeout : 0;
    struct timespec end;
    if (us) {
        if (timespec_get(&end,TIME_UTC)!=TIME_UTC) return EQ_ERR(22);
        end.tv_sec+=us/1000000;
        end.tv_nsec+=(long)(us%1000000)*1000;
        if (end.tv_nsec>=1000000000) { ++end.tv_sec; end.tv_nsec-=1000000000; }
    }
    rp_wait_lock(&eq_lock);
    UserQueue *q=*eq_slot(h);
    if (!q) { rp_wait_unlock(&eq_lock); return EQ_ERR(9); }
    int32_t result=0;
    int rc=0;
    for (;;) {
        if (q->closed) { result=EQ_ERR(9); break; }
        /* AddUserEvent has no EV_CLEAR. Keep readiness until removal or re-add. */
        int32_t n=0;
        for (UserEvent *e=q->events;e && n<limit;e=e->next)
            if (e->ready) events[n++]=e->event;
        if (n) { *out=n; break; }
        if ((timeout && !us) || rc==ETIMEDOUT) { result=EQ_ERR(60); break; }
        if (rc) { result=EQ_ERR(22); break; }
        ++q->waiters;
        rc=host_queue_wait(&q->changed,&eq_lock,timeout ? &end : NULL);
        --q->waiters;
    }
    if (q->closed && !q->waiters) eq_destroy(q);
    rp_wait_unlock(&eq_lock);
    return result;
}
static uintptr_t eq_import(const char *name) {
    if (!strcmp(name,"4R6-OvI2cEA#libkernel")) return (uintptr_t)eq_add;
    if (!strcmp(name,"D0OdFMjp46I#libkernel")) return (uintptr_t)eq_create;
    if (!strcmp(name,"jpFjmgAC5AE#libkernel")) return (uintptr_t)eq_delete;
    if (!strcmp(name,"LJDwdSNTnDg#libkernel")) return (uintptr_t)eq_remove;
    if (!strcmp(name,"vz+pg2zdopI#libkernel")) return (uintptr_t)eq_payload;
    if (!strcmp(name,"F6e0kwo4cnk#libkernel")) return (uintptr_t)eq_trigger;
    if (!strcmp(name,"fzyMKs9kim0#libkernel")) return (uintptr_t)eq_wait;
    if (!strcmp(name,"kwGyyjohI50#libkernel")) return (uintptr_t)eq_data;
    if (!strcmp(name,"23CPPI1tyBY#libkernel")) return (uintptr_t)eq_filter;
    if (!strcmp(name,"mJ7aghmgvfc#libkernel")) return (uintptr_t)eq_id;
    return 0;
}
#undef EQ_ERR
