/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Linux x86-64. Compiles the diagnostic resolver with the actual PC memory,
 * thread and thread-key implementations. No game image or Windows APIs. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "runtime.h"
#include "../platform/boot_runtime.inc"
#include "../platform/thread_selftest.inc"
#ifdef NDEBUG
#error Assertions must be enabled
#endif

#include "guest_tls.h"
static int exit_checkpoint_fd=-1;
static unsigned heap_stage,init_events;
static char init_log[20][128];
static void tlou_boot_checkpoint(const char *message) {
    if (exit_checkpoint_fd>=0) assert(dprintf(exit_checkpoint_fd,"%s\n",message)>0);
    assert(init_events<20 && strlen(message)<sizeof init_log[0]);
    strcpy(init_log[init_events++],message);
    if (!strstr(message,"heap registration") && !strstr(message,"sceLibcHeapGetTraceInfo")) return;
    static const char *expected[]={
        "Module init: entered application heap registration",
        "Module init: completed application heap registration",
        "Module init: entered sceLibcHeapGetTraceInfo",
        "Module init: returned from sceLibcHeapGetTraceInfo"
    };
    assert(heap_stage<sizeof expected/sizeof *expected && !strcmp(message,expected[heap_stage]));
    ++heap_stage;
}
/* Select the exact startup import table without using Windows host APIs. */
#define TLOU_UWP 1
#include "../platform/packaged_imports.inc"
#undef TLOU_UWP

enum { PAGE_BYTES = 16384 };
typedef struct {
    uintptr_t start, end;
    uint64_t offset;
    int32_t protection, memory_type;
    uint32_t flags;
    char name[32];
} Query;
_Static_assert(sizeof(Query)==72, "guest query layout");
typedef int32_t (ABI *Map)(void **,uint64_t,int,int);
typedef int32_t (ABI *NamedMap)(void **,uint64_t,int,int,const char *);
typedef int32_t (ABI *Release)(void *,uint64_t);
typedef int32_t (ABI *Inspect)(const void *,int,Query *,uint64_t);
typedef void *(ABI *Mmap)(void *,uint64_t,int,int,int,int64_t);

static uintptr_t require_function(const char *name) {
    assert(!tlou_boot_packaged_export(name,1));
    uintptr_t p=tlou_boot_packaged_export(name,0);
    assert(p);
    return p;
}
/* Verify the actual write boundaries of the relocated SysV callback
 * from a Microsoft x64 ABI frame on Linux. No guest code is executed. */
typedef void (ABI *Trace)(unsigned char *);
static __attribute__((ms_abi,noinline)) void protected_trace(Trace trace,
                                                            uint64_t mask,uint64_t table) {
    long page=sysconf(_SC_PAGESIZE);
    assert(page>=32);
    unsigned char *pages=mmap(NULL,3*page,PROT_READ|PROT_WRITE,
                              MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(pages!=MAP_FAILED);
    const uint32_t flag=0x89abcdef;
    const uint64_t size=32;
    unsigned char *first=pages+page-12;
    memcpy(first,&size,8);
    memcpy(first+8,&flag,4);
    assert(!mprotect(pages,page,PROT_READ));
    assert(!mprotect(pages+2*page,page,PROT_NONE));
    /* First call protects every input byte. The second catches writes
     * past byte 31. Both must reuse storage and avoid extra checkpoints. */
    for (int i=0;i<2;i++) {
        unsigned char *info=i ? pages+2*page-32 : first;
        if (i) memcpy(info,first,12);
        memset(info+12,0xff,20);
        trace(info);
        uint32_t segment;
        uint64_t m,t;
        memcpy(&segment,info+12,4);
        memcpy(&m,info+16,8);
        memcpy(&t,info+24,8);
        assert(!memcmp(info,&size,8) && !memcmp(info+8,&flag,4));
        assert(!segment && m==mask && t==table && heap_stage==4);
    }
    assert(!munmap(pages,3*page));
    puts("PASS: import 673 read-only header, guard page and MS x64 to SysV call");
}

/* Reproduce the v57 checkpoint sequence with a synthetic API table.
 * This is an ABI test, not a call into the game initializer. */
static void heap_sequence_test(uintptr_t registration,uintptr_t tracing) {
    typedef void (ABI *Register)(void **);
    static void *api[8];
    assert(registration==require_function("p5EcQeEeJAE#libkernel"));
    assert(tracing==require_function("NWtTN10cJzE#libSceLibcInternalExt"));
    Register reg=(Register)registration;
    assert(!heap_stage && !runtime_application_heap_api());
    reg(api);
    assert(heap_stage==2 && runtime_application_heap_api()==api);
    Trace trace=(Trace)tracing;
    trace(NULL);
    assert(heap_stage==2); /* No completed trace for a null destination. */
    uint64_t info[4]={32,UINT64_MAX,0,0};
    trace((unsigned char *)info);
    assert(heap_stage==4);
    assert(info[0]==32 && info[1]==UINT32_MAX && info[2] && info[3] && info[2]!=info[3]);
    protected_trace(trace,info[2],info[3]);
    assert(runtime_application_heap_api()==api);
    assert(!tlou_boot_packaged_export("NWtTN10cJzE#libkernel",0));
    assert(!tlou_boot_packaged_export("unknown#libkernel",0));
    puts("PASS: packaged heap registration followed by trace import 673");
}
static void memory_test(void) {
    Map map=(Map)require_function("IWIBBdTHit4#libkernel");
    NamedMap named=(NamedMap)require_function("mL8NDH86iQI#libkernel");
    Inspect query=(Inspect)require_function("rVjRvHJ0X6c#libkernel");
    Release release=(Release)require_function("teiItL2boFw#libkernel");
    Mmap anon=(Mmap)require_function("BPE9s9vQQXo#libkernel");
    assert(!tlou_boot_packaged_export("sceKernelMapFlexibleMemory",0));
    assert(!tlou_boot_packaged_export("IWIBBdTHit4#libScePosix",0));
    assert(!tlou_boot_packaged_export("tZY4+SZNFhA#libkernel",0)); /* msync */
    assert(require_function("pO96TwzOm5E#libkernel")==runtime_memory_resolve("pO96TwzOm5E#libkernel"));
    void *p=NULL;
    Query q;
    assert(!map(&p,PAGE_BYTES,3,0) && p);
    memset(p,0x5a,PAGE_BYTES);
    assert(!query((char *)p+1,0,&q,sizeof q));
    assert(q.start==(uintptr_t)p && q.end-q.start==PAGE_BYTES);
    assert(q.protection==3 && q.flags==17 && !strcmp(q.name,"flexible"));
    assert(query(p,0,&q,sizeof q-1)!=0);
    /* A wrapped end must not report a successful release or lose the map. */
    assert((uint32_t)release(p,UINT64_MAX)==0x80020016u);
    assert((uint32_t)release(p,UINTPTR_MAX-(uintptr_t)p)==0x80020016u);
    assert(runtime_memory_is_mapped((uintptr_t)p,PAGE_BYTES));
    assert(!runtime_memory_is_mapped((uintptr_t)p,UINT64_MAX));
    assert(!query(p,0,&q,sizeof q) && *(unsigned char *)p==0x5a);
    void *edge=(void *)(uintptr_t)(UINT64_C(0xfc00000000)-PAGE_BYTES);
    assert((uint32_t)map(&edge,2*PAGE_BYTES,3,0x10)==0x80020016u);
    assert((uintptr_t)edge==UINT64_C(0xfc00000000)-PAGE_BYTES);
    void *other=NULL;
    assert(map(&other,UINT64_MAX-PAGE_BYTES+1,3,0)!=0 && !other);
    assert(!release(p,PAGE_BYTES));
    assert(query(p,0,&q,sizeof q)!=0);
    p=NULL;
    assert(named(&p,PAGE_BYTES,3,0,"01234567890123456789012345678901")!=0 && !p);
    assert(!named(&p,PAGE_BYTES,3,0,"test heap"));
    assert(!query(p,0,&q,sizeof q) && !strcmp(q.name,"test heap"));
    assert(!release(p,PAGE_BYTES));
    assert(anon(NULL,1,3,0,4,0)==(void *)-1 && *runtime_errno()==19);
    assert(anon(NULL,0,3,0x1000,-1,0)==(void *)-1 && *runtime_errno()==22);
    assert(anon(NULL,UINT64_MAX,3,0x1000,-1,0)==(void *)-1 && *runtime_errno()==22);
    puts("PASS: packaged heap mapping rejects wrapped lengths and out-of-range fixed requests");
    p=anon(NULL,1,3,0x1000,-1,0);
    assert(p!=(void *)-1 && !query(p,0,&q,sizeof q));
    assert(q.end-q.start==PAGE_BYTES && *(unsigned char *)p==0);
    assert(!release(p,PAGE_BYTES));
    puts("PASS: flexible mapping, named mapping, query, release and anonymous mmap");
}

typedef struct ThreadAttr Attr;
typedef struct GuestThread Thread;
typedef void *(ABI *Entry)(void *);
typedef int32_t (ABI *AttrOp)(Attr **);
typedef int32_t (ABI *DetachState)(Attr **,int);
typedef int32_t (ABI *Create)(Thread **,Attr **,Entry,void *);
typedef int32_t (ABI *Join)(Thread *,void **);
typedef void *(ABI *Self)(void);
static void *ABI worker(void *arg) {
    Self self=(Self)require_function("EotR8a3ASf4#libScePosix");
    *(void **)arg=self();
    return arg;
}
static void thread_test(void) {
    AttrOp init=(AttrOp)require_function("wtkt-teR1so#libScePosix");
    AttrOp destroy=(AttrOp)require_function("zHchY8ft5pk#libScePosix");
    DetachState state=(DetachState)require_function("E+tyo3lp5Lw#libScePosix");
    Create create=(Create)require_function("OxhIB8LB-PQ#libScePosix");
    Join join=(Join)require_function("h9CcP3J0oVM#libScePosix");
    assert(!tlou_boot_packaged_export("OxhIB8LB-PQ#libScePosixFake",0));
    assert(!tlou_boot_packaged_export("OxhIB8LB-PQ#libc",0));
    assert(!tlou_boot_packaged_export("6UgtwV+0zb4#libScePosix",0));
    Attr *attr=NULL;
    Thread *thread=NULL;
    void *seen=NULL,*result=NULL;
    assert(init(NULL)==22);
    assert(!init(&attr) && attr);
    assert(state(&attr,2)==22 && !state(&attr,0));
    assert(!create(&thread,&attr,worker,&seen));
    assert(!join(thread,&result) && result==&seen && seen==thread);
    assert(join(thread,NULL)==22);
    assert(!destroy(&attr));
    puts("PASS: POSIX attributes, create, self, join and errno");
}
/* Recycle a live key from the parent while workers keep old TLS values. */
enum { WORKERS=8 };
static pthread_barrier_t gate;
static int32_t once_state;
static int publication, init_calls, destructor_calls;
static uint32_t shared_key;
static void ABI publish_once(void) {
    __atomic_add_fetch(&init_calls,1,__ATOMIC_RELAXED);
    publication=1234;
}
static void ABI rearm(void *arg) {
    assert(!key_get(shared_key));
    __atomic_add_fetch(&destructor_calls,1,__ATOMIC_RELAXED);
    /* Re-entry must not deadlock. Cleanup stops after four rounds. */
    uint32_t temp;
    assert(!key_create(&temp,NULL) && !key_delete(temp));
    assert(!key_set(shared_key,arg));
}
static void synchronize(void) {
    int status=pthread_barrier_wait(&gate);
    assert(status==0 || status==PTHREAD_BARRIER_SERIAL_THREAD);
}
static void *compete(void *arg) {
    synchronize();
    assert(!thread_once(&once_state,publish_once) && publication==1234);
    assert(!key_get(shared_key) && !key_set(shared_key,arg));
    synchronize();
    synchronize();
    assert(!key_get(shared_key));
    runtime_thread_keys_cleanup(); /* Must not invoke the new destructor. */
    assert(!key_set(shared_key,arg));
    runtime_thread_keys_cleanup();
    assert(!key_get(shared_key));
    return NULL;
}
static void key_test(void) {
    assert(!tlou_boot_packaged_export("geDaqgH9lTg#libScePosix",0));
    assert(!tlou_boot_packaged_export("14bOACANTBo#libc",0));
    assert(!tlou_boot_packaged_export("eoht7mQOCmo#libkernel",1));
    assert((uint32_t)thread_once(NULL,publish_once)==0x80020016u);
    assert((uint32_t)key_create(NULL,NULL)==0x80020016u);
    assert((uint32_t)key_set(0,NULL)==0x80020016u);
    assert(!key_get(UINT32_MAX));
    uint32_t slots[255], extra;
    for (int i=0;i<255;++i) assert(!key_create(&slots[i],NULL));
    assert((uint32_t)key_create(&extra,NULL)==0x80020023u);
    for (int i=0;i<255;++i) assert(!key_delete(slots[i]));
    assert((uint32_t)key_delete(slots[0])==0x80020016u);
    assert(!key_create(&shared_key,NULL));
    pthread_t workers[WORKERS];
    assert(!pthread_barrier_init(&gate,NULL,WORKERS+1));
    for (int i=0;i<WORKERS;++i)
        assert(!pthread_create(&workers[i],NULL,compete,&slots[i]));
    synchronize();
    synchronize();
    assert(init_calls==1);
    uint32_t previous=shared_key;
    assert(!key_delete(previous));
    assert(!key_create(&shared_key,rearm) && previous==shared_key);
    synchronize();
    for (int i=0;i<WORKERS;++i) assert(!pthread_join(workers[i],NULL));
    assert(destructor_calls==4*WORKERS && !key_delete(shared_key));
    assert(!pthread_barrier_destroy(&gate));
    puts("PASS: concurrent once, key reuse, exhaustion and reentrant destructors");
}

#include "sync-monitor.inc"
#include "sema-rwlock.inc"
#include "rtc-live-test.inc"
#include "rtc-text-test.inc"
#include "clock-test.inc"
#include "timezone-test.inc"
#include "calendar-test.inc"
#include "process-test.inc"
#include "inet-test.inc"
#include "png-test.inc"
#include "initializer-test.inc"
#include "exit-test.inc"
#include "module-test.inc"
#include "linked-tls-test.inc"
#include "user-events-test.inc"
#include "app0-test.inc"
#include "directory-test.inc"
#include "temp0-test.inc"
#include "temp-paths-test.inc"
#include "utimes-test.inc"
static void unmount_times(void) { assert(!tlou_temp0_mount(NULL)); }

/* A v57 log contains names but not relocation kinds. Report function
 * candidates only. Do not claim that the guest reached or called them. */
static void check_log(const char *path) {
    FILE *f=fopen(path,"r");
    assert(f);
    char line[512], name[128];
    unsigned exit_hits=0,png_hits=0;
    unsigned index, inet_hits=0, scanned=0, hits=0, sync_hits=0, sem_hits=0, rw_hits=0, clock_hits=0, mask_hits=0, module_hits=0, event_hits=0, file_hits=0;
    while (fgets(line,sizeof line,f)) {
        if (sscanf(line,"Pending import [%u]: %127s",&index,name)!=2) continue;
        ++scanned;
        uintptr_t address=tlou_boot_packaged_export(name,0);
        if (index==208) {
            assert(address==(uintptr_t)guest_png_parse && !tlou_boot_packaged_export(name,1));
            ++png_hits;
        }
        if (index==651) {
            assert(address==(uintptr_t)exit_import && !tlou_boot_packaged_export(name,1));
            ++exit_hits;
        }
        if (index==101 || (index>=370 && index<=386) || (index>=590 && index<=594) ||
            (index>=597 && index<=602) || index==689 || index==690) {
            char buffer[128];
            assert(address && address==runtime_mutex_resolve(canonical_name(name,buffer)));
            assert(!tlou_boot_packaged_export(name,1));
            ++sync_hits;
        }
        if (index==688 || index==694 || index==697) {
            assert(address==(index==697 ? (uintptr_t)guest_sigfillset : (uintptr_t)guest_sigprocmask));
            assert(!tlou_boot_packaged_export(name,1));
            ++mask_hits;
        }
        if (index==86 || index==87 || index==194 || index==196 || index==197 || index==211 || index==212 ||
            index==313 || index==314 || index==448 || index==453 || index==454 ||
            index==583 || index==633 || index==639 || index==652 ||
            index==658 || index==659 || index==661 ||
            index==683 || index==684 || index==691 || index==695) {
            assert(address && address==tlou_boot_clock_import(name));
            assert(!tlou_boot_packaged_export(name,1));
            ++clock_hits;
        }
        if ((index>=19 && index<=22) || index==73 || index==74 || (index>=189 && index<=191) ||
            index==421 || (index>=455 && index<=463) || index==582 || index==584 ||
            index==586 || index==587 || index==604 || index==674 || index==675) {
            assert(address && address==tlou_app0_import(name) && !tlou_boot_packaged_export(name,1));
            ++file_hits;
        }
        if ((index>=37 && index<=43) || (index>=294 && index<=296)) {
            assert(address && address==eq_import(name) && !tlou_boot_packaged_export(name,1));
            ++event_hits;
        }
        if (index==297 || index==298 || index==685 || index==687) {
            uintptr_t expected=index==297 ? (uintptr_t)module_info :
                index==298 ? (uintptr_t)module_list :
                index==685 ? (uintptr_t)elf_phdr_match_addr : (uintptr_t)module_info_from_addr;
            assert(address==expected && !tlou_boot_packaged_export(name,1));
            ++module_hits;
        }
        if (index==228 || index==264 || index==318 || index==319 || index==432 ||
            (index>=476 && index<=480)) {
            assert(address && !tlou_boot_packaged_export(name,1));
            ++inet_hits;
        }
        if (index==450 || index==704 || index==669) {
            const char *symbol=runtime_symbol(name);
            assert(symbol && !strcmp(symbol,index==450 ? "sceDiscMapRequestToBlockRange" :
                index==704 ? "sceDiscMapRequestToBlockRangeWithoutBitmap" :
                             "sceKernelInternalMemoryGetModuleSegmentInfo"));
            /* A name alone is insufficient to supply an implementation. */
            assert(!address && !tlou_boot_packaged_export(name,1));
        }
        if (index==673) {
            assert(!strcmp(name,"NWtTN10cJzE#libSceLibcInternalExt"));
            assert(startup_import(name,0)==(uintptr_t)heap_trace_info);
            assert(address==(uintptr_t)traced_heap_info && !tlou_boot_packaged_export(name,1));
        }
        if (index>=415 && index<=419) {
            assert(address && address==runtime_sema_resolve(name));
            assert(!tlou_boot_packaged_export(name,1));
            ++sem_hits;
        }
        if (index>=465 && index<=471) {
            assert(address && address==runtime_rwlock_resolve(name));
            assert(!tlou_boot_packaged_export(name,1));
            ++rw_hits;
        }
        if (address) {
            printf("Function candidate [%u] %s\n",index,name);
            ++hits;
        }
    }
    assert(!ferror(f));
    fclose(f);
    printf("v57 runtime function candidates: %u of %u pending names\n",hits,scanned);
    assert(scanned==553 && hits>=137 && png_hits==1 && exit_hits==1 && inet_hits==10 && mask_hits==3 && file_hits==26 && event_hits==10 && module_hits==4 && clock_hits==23 && sync_hits==31 && sem_hits==5 && rw_hits==7);
}
int audit_v57(const char *,const char *,const char *);
int main(int argc,char **argv) {
    if ((argc==4 || argc==5) && !strcmp(argv[1],"--audit-v57"))
        return audit_v57(argv[2],argv[3],argc==5?argv[4]:NULL);
    if (argc>2) return 2;
    exit_test();
    clock_test();
    calendar_test();
    assert(!tlou_boot_packaged_export("ZPD1YOKI+Kw#libkernel",0));
    assert(!tlou_boot_packaged_export("18B2NS1y9UU#libc",0));
    rtc_live_test(require_function);
    assert(!tlou_boot_packaged_export("eiuobaF-hK4#libkernel",0));
    assert(!tlou_boot_packaged_export("NxEI1KByvCI#libc",0));
    rtc_text_test(require_function);
    assert(!tlou_boot_packaged_export("-o5uEDpN+oY#libScePosix",0));
    assert(!tlou_boot_packaged_export("0NTHN1NKONI#libc",0));
    *runtime_errno()=7;
    timezone_test((ToLocal)require_function("-o5uEDpN+oY#libkernel"),
                  (ToUtc)require_function("0NTHN1NKONI#libkernel"),
                  (GetZone)require_function("kOcnerypnQA#libkernel"),
                  (GetWall)require_function("n88vx3C5nW8#libkernel"));
    assert(*runtime_errno()==7);
    module_test();
    assert(!tlou_boot_packaged_export("U6h4e5JRPaQ#libSceJpegDec",0));
    assert(!tlou_boot_packaged_export("WC216DD3El4#libScePngDec",0));
    png_test((PngParser)require_function("U6h4e5JRPaQ#libScePngDec"));
    assert(!tlou_boot_packaged_export("8Kcp5d-q1Uo#libScePosix",0));
    assert(!tlou_boot_packaged_export("4n51s0zEf0c#libSceNet",0));
    assert(!tlou_boot_packaged_export("TU-d9PfIHPM#libScePosix",0));
    assert(!tlou_boot_packaged_export("Q4qBuN-c0ZM#libSceNet",0));
    inet_test((InetApi){
        (InetParse)require_function("8Kcp5d-q1Uo#libSceNet"),
        (InetParse)require_function("4n51s0zEf0c#libScePosix"),
        (InetPrint)require_function("9vA2aW+CHuA#libSceNet"),
        (NetError)require_function("HQOwnfMGipQ#libSceNet"),
        (Swap16)require_function("iWQWrwiSt8A#libSceNet"),
        (Swap16)require_function("Rbvt+5Y2iEw#libSceNet"),
        (Swap32)require_function("9T2pDF2Ryqg#libSceNet"),
        (Swap32)require_function("pQGpHYopAIY#libSceNet"),
        (Swap64)require_function("3CHi1K1wsCQ#libSceNet"),
        (Swap64)require_function("tOrRi-v3AOM#libSceNet")});
    user_events_test();
    app0_test();
    directory_test();
    temp0_test();
    temp_paths_test();
    assert(!tlou_boot_packaged_export("0Cq8ipKr9n0#libScePosix",0));
    utimes_test((ChangeTimes)require_function("0Cq8ipKr9n0#libkernel"),tlou_temp0_mount,
                unmount_times,(FileStat)require_function("eV9wAD2riIA#libkernel"));
    memory_test();
    thread_test();
    linked_tls_test();
    process_test();
    assert(!tlou_runtime_thread_selftest());
    puts("PASS: guest return and explicit thread exit both run key cleanup");
    key_test();
    sync_test();
    sema_test();
    rwlock_test();
    if (argc>1) check_log(argv[1]);
    return 0;
}
