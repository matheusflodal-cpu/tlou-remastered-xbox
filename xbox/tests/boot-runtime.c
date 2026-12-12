/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Linux x86-64. Compiles the diagnostic resolver with the actual PC memory,
 * thread and thread-key implementations. No game image or Windows APIs. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "runtime.h"
#include "../platform/boot_runtime.inc"
#ifdef NDEBUG
#error Assertions must be enabled
#endif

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
    assert(!tlou_boot_runtime_import(name,1));
    uintptr_t p=tlou_boot_runtime_import(name,0);
    assert(p);
    return p;
}
static void memory_test(void) {
    Map map=(Map)require_function("IWIBBdTHit4#libkernel");
    NamedMap named=(NamedMap)require_function("mL8NDH86iQI#libkernel");
    Inspect query=(Inspect)require_function("rVjRvHJ0X6c#libkernel");
    Release release=(Release)require_function("teiItL2boFw#libkernel");
    Mmap anon=(Mmap)require_function("BPE9s9vQQXo#libkernel");
    assert(!tlou_boot_runtime_import("sceKernelMapFlexibleMemory",0));
    assert(!tlou_boot_runtime_import("IWIBBdTHit4#libScePosix",0));
    assert(!tlou_boot_runtime_import("tZY4+SZNFhA#libkernel",0)); /* msync */
    assert(require_function("pO96TwzOm5E#libkernel")==runtime_memory_resolve("pO96TwzOm5E#libkernel"));
    void *p=NULL;
    Query q;
    assert(!map(&p,PAGE_BYTES,3,0) && p);
    memset(p,0x5a,PAGE_BYTES);
    assert(!query((char *)p+1,0,&q,sizeof q));
    assert(q.start==(uintptr_t)p && q.end-q.start==PAGE_BYTES);
    assert(q.protection==3 && q.flags==17 && !strcmp(q.name,"flexible"));
    assert(query(p,0,&q,sizeof q-1)!=0);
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
    assert(!tlou_boot_runtime_import("OxhIB8LB-PQ#libScePosixFake",0));
    assert(!tlou_boot_runtime_import("OxhIB8LB-PQ#libc",0));
    assert(!tlou_boot_runtime_import("6UgtwV+0zb4#libScePosix",0));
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
/* A v57 log contains names but not relocation kinds. Report function
 * candidates only. Do not claim that the guest reached or called them. */
static void check_log(const char *path) {
    FILE *f=fopen(path,"r");
    assert(f);
    char line[512], name[128];
    unsigned index, scanned=0, hits=0;
    while (fgets(line,sizeof line,f)) {
        if (sscanf(line,"Pending import [%u]: %127s",&index,name)!=2) continue;
        ++scanned;
        if (tlou_boot_runtime_import(name,0)) {
            printf("Function candidate [%u] %s\n",index,name);
            ++hits;
        }
    }
    assert(!ferror(f));
    fclose(f);
    printf("v57 memory/thread function candidates: %u of %u pending names\n",hits,scanned);
    assert(scanned==553 && hits>=10);
}
int main(int argc,char **argv) {
    memory_test();
    thread_test();
    if (argc>1) check_log(argv[1]);
    return 0;
}
