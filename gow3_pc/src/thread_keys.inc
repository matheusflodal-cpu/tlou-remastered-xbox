/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Guest pthread_once and thread-specific storage, shared by runtime_kernel.c
 * and the packaged diagnostic (which does not link desktop kernel services). */
#ifdef TLOU_UWP
#include <windows.h>
static SRWLOCK key_lock=SRWLOCK_INIT;
static void keys_lock(void) { AcquireSRWLockExclusive(&key_lock); }
static void keys_unlock(void) { ReleaseSRWLockExclusive(&key_lock); }
static void once_yield(void) { SwitchToThread(); }
#else
#include <pthread.h>
#include <sched.h>
static pthread_mutex_t key_lock=PTHREAD_MUTEX_INITIALIZER;
static void keys_lock(void) { pthread_mutex_lock(&key_lock); }
static void keys_unlock(void) { pthread_mutex_unlock(&key_lock); }
static void once_yield(void) { sched_yield(); }
#endif

#define KEY_INVALID ((int32_t)UINT32_C(0x80020016))
#define KEY_EXHAUSTED ((int32_t)UINT32_C(0x80020023))
static ABI int32_t thread_once(int32_t *once,void (ABI *routine)(void)) {
    if (!once || !routine) return KEY_INVALID;
    for (;;) {
        int32_t state=__atomic_load_n(once,__ATOMIC_ACQUIRE);
        if (state==1) return 0;
        if (state!=0 && state!=2) return KEY_INVALID;
        if (state==0 && __atomic_compare_exchange_n(once,&state,2,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            routine();
            __atomic_store_n(once,1,__ATOMIC_RELEASE);
            return 0;
        }
        once_yield();
    }
}

enum { GUEST_KEY_COUNT=256 };
typedef void (ABI *KeyDestructor)(void *);
/* Odd generations are live. Recycling an index must not resurrect another
 * thread's old value or deliver it to a different destructor. */
static struct { uint64_t generation; KeyDestructor destructor; } keys[GUEST_KEY_COUNT];
typedef struct { uint64_t generation; void *value; } GuestKeyValue;
static _Thread_local GuestKeyValue key_values[GUEST_KEY_COUNT];
static uint64_t key_generation(uint32_t i) {
    return __atomic_load_n(&keys[i].generation,__ATOMIC_ACQUIRE);
}
static ABI int32_t key_create(uint32_t *key,KeyDestructor destructor) {
    if (!key) return KEY_INVALID;
    keys_lock();
    for (uint32_t i=1;i<GUEST_KEY_COUNT;++i) {
        uint64_t gen=key_generation(i);
        if (gen&1) continue;
        keys[i].destructor=destructor;
        __atomic_store_n(&keys[i].generation,gen+1,__ATOMIC_RELEASE);
        keys_unlock();
        *key=i;
        return 0;
    }
    keys_unlock();
    return KEY_EXHAUSTED;
}
static ABI int32_t key_delete(uint32_t key) {
    if (!key || key>=GUEST_KEY_COUNT) return KEY_INVALID;
    keys_lock();
    uint64_t gen=key_generation(key);
    if (!(gen&1)) { keys_unlock(); return KEY_INVALID; }
    keys[key].destructor=NULL;
    __atomic_store_n(&keys[key].generation,gen+1,__ATOMIC_RELEASE);
    keys_unlock();
    return 0;
}
static ABI int32_t key_set(uint32_t key,void *value) {
    if (!key || key>=GUEST_KEY_COUNT) return KEY_INVALID;
    uint64_t gen=key_generation(key);
    if (!(gen&1)) return KEY_INVALID;
    key_values[key]=(GuestKeyValue){gen,value};
    return 0;
}
static ABI void *key_get(uint32_t key) {
    if (!key || key>=GUEST_KEY_COUNT) return NULL;
    uint64_t gen=key_generation(key);
    return (gen&1) && gen==key_values[key].generation ? key_values[key].value : NULL;
}
void runtime_thread_keys_cleanup(void) {
    for (int round=0;round<4;++round) {
        int any=0;
        for (uint32_t i=1;i<GUEST_KEY_COUNT;++i) {
            GuestKeyValue local=key_values[i];
            if (!local.value) continue;
            keys_lock();
            KeyDestructor destroy=local.generation==key_generation(i) ? keys[i].destructor : NULL;
            keys_unlock();
            if (!destroy) continue;
            /* Destructors may create keys or install another value. */
            key_values[i].value=NULL;
            any=1;
            destroy(local.value);
        }
        if (!any) break;
    }
    memset(key_values,0,sizeof(key_values));
}
#undef KEY_INVALID
#undef KEY_EXHAUSTED
