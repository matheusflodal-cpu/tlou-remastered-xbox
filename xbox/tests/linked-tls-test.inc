/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Synthetic G3PROBE5 tables, real TLS lookup and guest thread lifecycle. */
#include <pthread.h>
#include <asm/prctl.h>
#include <sys/syscall.h>
typedef void *(ABI *TlsLookup)(const uint64_t *);
typedef struct {
    unsigned char marker;
    int destroyed, released;
    uintptr_t tcb,dtv,mask,table;
} LinkedWorker;
static pthread_barrier_t linked_barrier;
static pthread_key_t linked_host_key;
static uint32_t linked_guest_key;
static TlsLookup linked_lookup;

static const char *read_tls_pair(uint64_t a,uint64_t b,LinkedModule modules[16]) {
    const TlouBootHeader h={.version=5,.size=20480,.segments=5,.capabilities=1};
    const uint64_t rows[]={
        64,0,0,0,0,2,
        4096,8192,4096,8192,64,4,a,
        12288,8192,12288,16384,32,1,b,
        0, 0,4096,6, 4096,4096,5, 8192,4096,6, 12288,4096,5, 16384,4096,6
    };
    ModuleInput in={(const unsigned char *)rows,sizeof rows};
    Segment ranges[5]={0};
    uint64_t count=0,proc=0,tls[4]={0},binding=0,kind=0;
    Reloc rel={0};
    char names[1][128]={0};
    const char *error=tlou_boot_tables_read(module_read,&in,&h,4096,ranges,&rel,names,
        modules,&count,tls,&proc,&binding,&kind);
    if (error) assert(!count && !proc);
    else assert(!in.left && count==2 && proc==64);
    return error;
}
static void ABI linked_guest_cleanup(void *arg) {
    LinkedWorker *w=arg;
    assert(!w->destroyed);
    assert(*(unsigned char *)linked_lookup((uint64_t[]){2,63})==w->marker);
    assert(*(unsigned char *)linked_lookup((uint64_t[]){3,31})==w->marker+1);
    w->destroyed=1;
}
/* pthread runs this after the runtime's host_start returns. */
static void linked_host_cleanup(void *arg) {
    LinkedWorker *w=arg;
    w->released=w->destroyed && !tls_blocks[2] && !tls_blocks[3];
}
/* Read the real GS base installed by runtime_thread.c. Keep the compiler's
 * five-byte static TLS offset while aligning all guest control words. */
static uint64_t *worker_tcb(void) {
    uintptr_t gs=0;
    assert(!syscall(SYS_arch_prctl,ARCH_GET_GS,&gs) && gs && !(gs%8));
    uint64_t *tcb=(uint64_t *)gs;
    assert(tcb[0]==gs && tcb[1] && tcb[2]==(uintptr_t)((Self)require_function("EotR8a3ASf4#libScePosix"))());
    assert((uintptr_t)runtime_thread_fiber_slot()==gs+24);
    return tcb;
}
static void *ABI linked_worker(void *arg) {
    LinkedWorker *w=arg;
    uint64_t *tcb=worker_tcb();
    w->tcb=(uintptr_t)tcb;
    w->dtv=tcb[1];
    unsigned char *local=(unsigned char *)tcb-5;
    assert(!memcmp(local,"abc",3) && !local[3] && !local[4]);
    local[4]=w->marker;
    assert(!*runtime_thread_fiber_slot());
    *runtime_thread_fiber_slot()=w;
    SmokeKeySet set=(SmokeKeySet)require_function("+BzXYkqYeLE#libkernel");
    assert(!pthread_setspecific(linked_host_key,w) && !set(linked_guest_key,w));
    assert(!tls_blocks[2] && !tls_blocks[3]);
    unsigned char *a=linked_lookup((uint64_t[]){2,0});
    unsigned char *b=linked_lookup((uint64_t[]){3,0});
    assert(a!=b && !memcmp(a,"ABCD",4) && b[0]=='Z');
    for (int i=4;i<64;++i) assert(!a[i]);
    for (int i=1;i<32;++i) assert(!b[i]);
    assert(!tlou_tls_module_address(tls_modules,tls_blocks,(uint64_t[]){2,64}));
    assert(!tlou_tls_module_address(tls_modules,tls_blocks,(uint64_t[]){3,32}));
    a[63]=w->marker;
    b[31]=w->marker+1;
    int rc=pthread_barrier_wait(&linked_barrier);
    assert(!rc || rc==PTHREAD_BARRIER_SERIAL_THREAD);
    /* 673 shares process storage even when static and dynamic TLS differ. */
    uint64_t info[4]={32,UINT64_C(0xffffffff00000000)|w->marker,0,0};
    ((Trace)trace_slot)((unsigned char *)info);
    assert(info[0]==32 && info[1]==w->marker && info[2] && info[3]);
    w->mask=info[2];
    w->table=info[3];
    assert(worker_tcb()==tcb && local[4]==w->marker && *runtime_thread_fiber_slot()==w);
    assert(linked_lookup((uint64_t[]){2,63})==a+63 && a[63]==w->marker);
    assert(linked_lookup((uint64_t[]){3,31})==b+31 && b[31]==w->marker+1);
    if (w->marker==2) {
        SmokeThreadExit leave=(SmokeThreadExit)require_function("3kg7rT0NQIs#libkernel");
        leave(arg);
        assert(0);
    }
    return arg;
}
static void linked_tls_test(void) {
    static unsigned char image[20480];
    LinkedModule modules[16]={0};
    const char *error=read_tls_pair(2,2,modules);
    assert(error && !strcmp(error,"duplicate linked TLS module"));
    assert(!read_tls_pair(0,0,modules));
    assert(!read_tls_pair(2,3,modules));
    memset(image,0xa5,sizeof image);
    memcpy(image+8192,"ABCD",4);
    image[16384]='Z';
    for (int i=0;i<2;++i) {
        LinkedModule *m=&modules[i];
        runtime_set_module_tls(m->tls_module,image+m->tls_address,m->tls_filesz,m->tls_memsz);
    }
    linked_lookup=(TlsLookup)require_function("vNe1w4diLCs#libkernel");
    SmokeKeyCreate make=(SmokeKeyCreate)require_function("geDaqgH9lTg#libkernel");
    SmokeKeyDelete drop=(SmokeKeyDelete)require_function("PrdHuuDekhY#libkernel");
    Create create=(Create)require_function("OxhIB8LB-PQ#libScePosix");
    Join join=(Join)require_function("h9CcP3J0oVM#libScePosix");
    assert(!make(&linked_guest_key,linked_guest_cleanup));
    assert(!pthread_key_create(&linked_host_key,linked_host_cleanup));
    assert(!pthread_barrier_init(&linked_barrier,NULL,2));
    const void *previous;
    uint64_t filesz,memsz,alignment;
    runtime_get_main_tls(&previous,&filesz,&memsz,&alignment);
    assert(trace_slot && heap_stage==4);
    runtime_set_main_tls("abc",3,5,1);
    LinkedWorker workers[2]={{.marker=1},{.marker=2}};
    Thread *threads[2]={0};
    for (int i=0;i<2;++i) assert(!create(&threads[i],NULL,linked_worker,&workers[i]));
    for (int i=0;i<2;++i) {
        void *result=NULL;
        assert(!join(threads[i],&result) && result==&workers[i]);
        assert(workers[i].destroyed);
    }
    runtime_set_main_tls(previous,filesz,memsz,alignment);
    assert(workers[0].tcb!=workers[1].tcb && workers[0].dtv!=workers[1].dtv);
    assert(workers[0].mask==workers[1].mask && workers[0].table==workers[1].table);
    puts("PASS: relocated 673 shares heap storage across distinct GS bases, vectors, fibers and five-byte TLS");
    assert(!pthread_barrier_destroy(&linked_barrier));
    assert(!pthread_key_delete(linked_host_key) && !drop(linked_guest_key));
    assert(workers[0].released && workers[1].released);
    puts("PASS: linked TLS IDs, two concurrent templates, guest destructors and release on return/exit");
}
