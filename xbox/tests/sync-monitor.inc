/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise the production boot resolver, including both POSIX library names. */
typedef struct GuestAttr SyncAttr;
typedef struct GuestMutex SyncMutex;
typedef struct GuestCond SyncCond;
typedef int32_t (ABI *AttrChange)(SyncAttr **,int);
typedef int32_t (ABI *AttrAction)(SyncAttr **);
typedef int32_t (ABI *CondAttrAction)(void **);
typedef int32_t (ABI *MutexCreate)(SyncMutex **,SyncAttr **,const char *);
typedef int32_t (ABI *PosixMutexCreate)(SyncMutex **,SyncAttr **);
typedef int32_t (ABI *MutexAction)(SyncMutex **);
typedef int32_t (ABI *MutexTimed)(SyncMutex **,uint32_t);
typedef int32_t (ABI *CondCreate)(SyncCond **,void **,const char *);
typedef int32_t (ABI *PosixCondCreate)(SyncCond **,void **);
typedef int32_t (ABI *CondAction)(SyncCond **);
typedef int32_t (ABI *CondWait)(SyncCond **,SyncMutex **);
typedef int32_t (ABI *CondTimed)(SyncCond **,SyncMutex **,uint32_t);
#define BIND(type,nid) ((type)require_function(nid))
#define GUEST_BUSY UINT32_C(0x80020010)
#define GUEST_TIMEOUT UINT32_C(0x8002003c)
static SyncMutex *shared_mutex;
static SyncCond *changed,*ready;
static int waiting, permits, completed;
static void *sync_worker(void *arg) {
    MutexAction lock=BIND(MutexAction,"7H0iTOciTLo#libScePosix");
    MutexAction unlock=BIND(MutexAction,"2Z+PpY6CaJg#libScePosix");
    CondAction signal=BIND(CondAction,"2MOy+rUfuhQ#libScePosix");
    CondWait wait=BIND(CondWait,"Op8TBGY5KHg#libScePosix");
    assert(!lock(&shared_mutex));
    ++waiting;
    assert(!signal(&ready));
    while (!permits) assert(!wait(&changed,&shared_mutex));
    --permits;
    ++completed;
    assert(!signal(&ready));
    assert(!unlock(&shared_mutex));
    return arg;
}
static void *sync_contender(void *arg) {
    assert(BIND(MutexAction,"2Z+PpY6CaJg#libkernel")(&shared_mutex)==1);
    assert((uint32_t)BIND(MutexAction,"upoVrzMHFeE#libkernel")(&shared_mutex)==GUEST_BUSY);
    assert((uint32_t)BIND(MutexTimed,"IafI2PxcPnQ#libkernel")(&shared_mutex,2000)==GUEST_TIMEOUT);
    return arg;
}
static void sync_test(void) {
    assert(!tlou_boot_runtime_import("9UK1vLZQft4#libScePosix",0));
    assert(!tlou_boot_runtime_import("7H0iTOciTLo#libc",0));
    assert(require_function("7H0iTOciTLo#libkernel")==require_function("7H0iTOciTLo#libScePosix"));
    MutexAction lock=BIND(MutexAction,"9UK1vLZQft4#libkernel");
    MutexAction unlock=BIND(MutexAction,"tn3VlD0hG60#libkernel");
    MutexAction destroy=BIND(MutexAction,"2Of0f+3mhhE#libkernel");
    SyncAttr *attr=NULL;
    assert(!BIND(AttrAction,"F8bUHwAG284#libkernel")(&attr));
    AttrChange protocol=BIND(AttrChange,"1FGvU0i9saQ#libkernel");
    assert(!protocol(&attr,0));
    assert((uint32_t)protocol(&attr,3)==0x80020016u);
#ifdef TLOU_TEST_MONITOR
    assert((uint32_t)protocol(&attr,1)==0x8002002du);
#endif
    assert(!BIND(AttrChange,"iMp8QpE+XO4#libkernel")(&attr,2));
    assert(!BIND(MutexCreate,"cmo1RIYva9o#libkernel")(&shared_mutex,&attr,"recursive"));
    assert(!BIND(AttrAction,"smWEktiyyG0#libkernel")(&attr));
    assert(!lock(&shared_mutex) && !lock(&shared_mutex));
    assert(!unlock(&shared_mutex));
    assert((uint32_t)destroy(&shared_mutex)==GUEST_BUSY);
    pthread_t contender;
    assert(!pthread_create(&contender,NULL,sync_contender,NULL));
    assert(!pthread_join(contender,NULL));
    assert(!unlock(&shared_mutex) && !destroy(&shared_mutex));
    assert((uint32_t)lock(&shared_mutex)==0x80020016u);

    assert(!BIND(AttrAction,"dQHWEsJtoE4#libScePosix")(&attr));
    assert(!BIND(AttrChange,"mDmgMOGVUqg#libScePosix")(&attr,1));
    assert(!BIND(PosixMutexCreate,"ttHNfU+qDBU#libScePosix")(&shared_mutex,&attr));
    assert(!BIND(AttrAction,"HF7lK46xzjY#libkernel")(&attr));
    void *ca=NULL;
    CondAttrAction drop=BIND(CondAttrAction,"waPcxYiR3WA#libkernel");
    assert(!BIND(CondAttrAction,"m5-2bsNfv7s#libkernel")(&ca));
    assert(!BIND(CondCreate,"2Tb92quprl0#libkernel")(&changed,&ca,"changed"));
    assert(!drop(&ca));
    CondAttrAction init=BIND(CondAttrAction,"mKoTx03HRWA#libScePosix");
    assert(init(NULL)==22 && !init(&ca));
    assert(!BIND(PosixCondCreate,"0TyVk4MSLt0#libScePosix")(&ready,&ca));
    assert(!drop(&ca));
    CondAction remove_cond=BIND(CondAction,"g+PZd2hiacg#libkernel");
    CondWait wait=BIND(CondWait,"WKAXJ4XBPQ4#libkernel");
    CondTimed timed=BIND(CondTimed,"BmMjYxmew1w#libkernel");
    assert(!lock(&shared_mutex));
    assert(BIND(MutexAction,"7H0iTOciTLo#libkernel")(&shared_mutex)==11);
    assert((uint32_t)timed(&changed,&shared_mutex,2000)==GUEST_TIMEOUT);
    assert(!unlock(&shared_mutex)); /* timeout returned with ownership */
    enum { N=4 };
    pthread_t workers[N];
    for (int i=0;i<N;++i) assert(!pthread_create(&workers[i],NULL,sync_worker,NULL));
    assert(!lock(&shared_mutex));
    while (waiting!=N) assert(!wait(&ready,&shared_mutex));
#ifdef TLOU_TEST_MONITOR
    assert((uint32_t)remove_cond(&changed)==GUEST_BUSY);
#endif
    permits=1;
    assert(!BIND(CondAction,"kDh-NfxgMtE#libkernel")(&changed));
    while (!completed) assert(!wait(&ready,&shared_mutex));
    assert(completed==1 && !permits);
    permits=N-1;
    assert(!BIND(CondAction,"JGgj7Uvrl+A#libkernel")(&changed));
    assert(!unlock(&shared_mutex));
    for (int i=0;i<N;++i) assert(!pthread_join(workers[i],NULL));
    assert(completed==N && !permits);
    assert(!remove_cond(&changed));
    assert(!BIND(CondAction,"RXXqi4CtF8w#libScePosix")(&ready));
    assert(!BIND(MutexAction,"ltCfaGr2JGE#libScePosix")(&shared_mutex));
    SyncMutex *lazy=NULL;
    assert(!lock(&lazy) && !unlock(&lazy) && !destroy(&lazy));
    puts("PASS: mutex ownership, recursion, contention, timeout, signal and broadcast");
}
#undef BIND
#undef GUEST_BUSY
#undef GUEST_TIMEOUT
