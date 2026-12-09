/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Diagnostic-only import lookup and key-cleanup boundary. Full runtime.c
 * and runtime_mutex.c are not linked yet; this test registers no guest
 * pthread keys. Never use this cleanup stub in a playable target. */
#include "runtime.h"
#include <string.h>
void runtime_thread_keys_cleanup(void) { /* No keys registered by this diagnostic. */ }
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *name) {
    for(size_t i=0;i<count;++i)
        if(!strcmp(table[i].name,name)) return (uintptr_t)table[i].function;
    return 0;
}

/* Cross a real clang-cl System V call frame before touching the page.
 * A volatile function pointer keeps the guest ABI boundary observable. */
typedef uint32_t (ABI *GuestStore)(volatile uint32_t*,uint32_t,
                                  uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t);
static ABI __attribute__((noinline)) uint32_t synthetic_guest_store(
    volatile uint32_t *address,uint32_t value,uint32_t a,uint32_t b,
    uint32_t c,uint32_t d,uint32_t e,uint32_t f) {
    *address=value;
    return *address+a+2*b+3*c+4*d+5*e+6*f;
}
__attribute__((noinline)) uint32_t tlou_smoke_guest_store(void *address,uint32_t value) {
    GuestStore volatile entry=synthetic_guest_store;
    return entry(address,value,1,2,3,4,5,6);
}

#include "boot_header.h"
typedef struct { const unsigned char *data; size_t remaining; } SmokeBoot;
static size_t smoke_boot_read(void *context,void *dest,size_t bytes) {
    SmokeBoot *source=context;
    if(bytes>source->remaining) bytes=source->remaining;
    memcpy(dest,source->data,bytes);
    source->data+=bytes; source->remaining-=bytes;
    return bytes;
}
static void smoke_boot_put64(unsigned char *p,uint64_t n) {
    for(unsigned i=0;i<8;++i) { p[i]=(unsigned char)n; n>>=8; }
}
int tlou_boot_header_selftest(void) {
    unsigned char data[57]={0};
    memcpy(data,"G3PROBE1",8);
    smoke_boot_put64(data+8,16384);
    smoke_boot_put64(data+16,128);
    smoke_boot_put64(data+24,1);
    smoke_boot_put64(data+32,2);
    smoke_boot_put64(data+40,3);
    smoke_boot_put64(data+48,1);
    for(unsigned version=1;version<=5;++version) {
        data[7]=(unsigned char)('0'+version);
        SmokeBoot source={data,version==1?49:57};
        TlouBootHeader h={0};
        if(tlou_boot_header_read(smoke_boot_read,&source,&h)!=TLOU_BOOT_OK ||
           h.version!=version || h.size!=16384 || h.entry!=128 || h.segments!=1 ||
           h.relocs!=2 || h.imports!=3 || h.capabilities!=(version==1?0:1) || source.remaining!=1) return 1;
    }
    SmokeBoot source={data,55}; TlouBootHeader h={0};
    if(tlou_boot_header_read(smoke_boot_read,&source,&h)!=TLOU_BOOT_TRUNCATED) return 2;
    data[7]='6'; source=(SmokeBoot){data,56};
    if(tlou_boot_header_read(smoke_boot_read,&source,&h)!=TLOU_BOOT_MAGIC) return 3;
    data[7]='5'; smoke_boot_put64(data+48,2); source=(SmokeBoot){data,56};
    if(tlou_boot_header_read(smoke_boot_read,&source,&h)!=TLOU_BOOT_CAPABILITIES) return 4;
    smoke_boot_put64(data+48,1); smoke_boot_put64(data+16,16384); source=(SmokeBoot){data,56};
    if(tlou_boot_header_read(smoke_boot_read,&source,&h)!=TLOU_BOOT_LIMITS) return 5;
    return 0;
}

#include "boot_tables.h"
#include <windows.h>
extern void *tlou_uwp_low_map(size_t,int);
static void smoke_table_word(unsigned char **cursor,uint64_t value) {
    smoke_boot_put64(*cursor,value); *cursor+=8;
}
int tlou_boot_image_selftest(void) {
    enum { IMAGE_SIZE=8192, PAGE_SIZE=4096, HEADER_BYTES=56,
           TABLE_BYTES=48+256+96 };
    unsigned char *file=calloc(1,HEADER_BYTES+TABLE_BYTES+IMAGE_SIZE);
    if(!file) return 1;
    unsigned char *w=file;
    memcpy(w,"G3PROBE2",8); w+=8;
    const uint64_t words[]={IMAGE_SIZE,0,2,3,2,0,
        0,PAGE_SIZE,5,PAGE_SIZE,PAGE_SIZE,6};
    for(unsigned i=0;i<sizeof(words)/sizeof(words[0]);++i) smoke_table_word(&w,words[i]);
    memcpy(w,"test_function",14); w+=128;
    memcpy(w,"test_data",10); w+=128;
    const uint64_t reloc_words[]={4096,0,4120,0,4104,1,0,0,4112,2,1,4};
    for(unsigned i=0;i<sizeof(reloc_words)/sizeof(reloc_words[0]);++i) smoke_table_word(&w,reloc_words[i]);
    /* mov rax,[rip+4089]; mov eax,[rax]; ret -- reads rebased local data. */
    const unsigned char code[]={0x48,0x8b,0x05,0xf9,0x0f,0x00,0x00,0x8b,0x00,0xc3};
    memcpy(w,code,sizeof(code));
    const uint32_t expected=42;
    memcpy(w+4120,&expected,sizeof(expected));
    SmokeBoot source={file,HEADER_BYTES+TABLE_BYTES+IMAGE_SIZE};
    TlouBootHeader h={0}; Segment segments[2]={0}; Reloc relocs[3]={0};
    LinkedModule modules[16]={0}; char names[2][128]={0};
    uint64_t count=0,procparam=0,tls[4]={0},bindings[2]={0},kinds[2]={0};
    unsigned char *image=NULL;
    int result=2;
    if(tlou_boot_header_read(smoke_boot_read,&source,&h)!=TLOU_BOOT_OK) goto done;
    if(tlou_boot_tables_read(smoke_boot_read,&source,&h,PAGE_SIZE,segments,relocs,names,
        modules,&count,tls,&procparam,bindings,kinds)) { result=3; goto done; }
    if(source.remaining!=IMAGE_SIZE || strcmp(names[0],"test_function") || strcmp(names[1],"test_data")) { result=4; goto done; }
    image=tlou_uwp_low_map(IMAGE_SIZE,3);
    if(!image) { result=5; goto done; }
    if(smoke_boot_read(&source,image,IMAGE_SIZE)!=IMAGE_SIZE || source.remaining) { result=6; goto done; }
    /* Imported pointer defaults are inspected only; no unresolved import
     * is executed. The test function uses the internal relocation. */
    for(unsigned i=0;i<3;++i) {
        uintptr_t value=tlou_boot_reloc_default(&relocs[i],(uintptr_t)image,
            UINT64_C(0x100000),UINT64_C(0x200000),PAGE_SIZE);
        tlou_boot_reloc_write(image,&relocs[i],value);
    }
    uint64_t slots[3]; memcpy(slots,image+4096,sizeof(slots));
    if(slots[0]!=(uintptr_t)(image+4120)||slots[1]!=UINT64_C(0x100000)||slots[2]!=UINT64_C(0x201004)) { result=7; goto done; }
    DWORD previous;
    if(!VirtualProtectFromApp(image,PAGE_SIZE,PAGE_EXECUTE_READ,&previous) ||
       !FlushInstructionCache(GetCurrentProcess(),image,PAGE_SIZE)) { result=8; goto done; }
    typedef uint32_t (ABI *Entry)(void);
    if(((Entry)(image+h.entry))()!=expected) { result=9; goto done; }
    /* Corrupt a relocation target to point outside mapped segments. */
    smoke_boot_put64(file+HEADER_BYTES+48+256,IMAGE_SIZE);
    source=(SmokeBoot){file+HEADER_BYTES,TABLE_BYTES+IMAGE_SIZE};
    if(!tlou_boot_tables_read(smoke_boot_read,&source,&h,PAGE_SIZE,segments,relocs,names,
         modules,&count,tls,&procparam,bindings,kinds)) { result=10; goto done; }
    result=0;
done:
    if(image) VirtualFree(image,0,MEM_RELEASE);
    free(file);
    return result;
}

/* This milestone intentionally resolves only real memory exports; the full
 * runtime_resolve still needs the other runtime subsystems. */
static uintptr_t smoke_memory_resolve(const char *name,int is_data) {
    return is_data?0:runtime_memory_resolve(name);
}
int tlou_boot_linked_selftest(void) {
    enum { IMAGE_SIZE=8192,PAGE_SIZE=4096,HEADER_BYTES=56 };
    /* G3PROBE5: procparam, main TLS, one linked module, one binding,
     * two segments, three import names, three relocations. */
    enum { TABLE_BYTES=(5+1+7+1+3)*8+48+384+96 };
    unsigned char *file=calloc(1,HEADER_BYTES+TABLE_BYTES+IMAGE_SIZE);
    if(!file) return 1;
    unsigned char *w=file;
    memcpy(w,"G3PROBE5",8); w+=8;
    const uint64_t words[]={IMAGE_SIZE,0,2,3,3,1,
        4096,4160,4,16,8,1,
        64,64,64,0,0,0,0,1,1,64,1,
        0,PAGE_SIZE,5,PAGE_SIZE,PAGE_SIZE,6};
    for(unsigned i=0;i<sizeof(words)/sizeof(words[0]);++i) smoke_table_word(&w,words[i]);
    memcpy(w,"pO96TwzOm5E#libkernel",sizeof("pO96TwzOm5E#libkernel")); w+=128;
    memcpy(w,"synthetic_native",sizeof("synthetic_native")); w+=128;
    memcpy(w,"unresolved_test",sizeof("unresolved_test")); w+=128;
    const uint64_t reloc_words[]={4096,1,0,0,4104,1,1,0,4112,1,2,0};
    for(unsigned i=0;i<sizeof(reloc_words)/sizeof(reloc_words[0]);++i) smoke_table_word(&w,reloc_words[i]);
    /* Two tail calls via relocated pointers. No proprietary guest code.
     * Entry 0 calls the real direct-size export. Entry 16 calls the
     * synthetic native export at offset 64. */
    const unsigned char entry0[]={0xff,0x25,0xfa,0x0f,0,0};
    const unsigned char entry16[]={0xff,0x25,0xf2,0x0f,0,0};
    const unsigned char native[]={0xb8,42,0,0,0,0xc3};
    memcpy(w,entry0,sizeof(entry0)); memcpy(w+16,entry16,sizeof(entry16));
    memcpy(w+64,native,sizeof(native));
    SmokeBoot source={file,HEADER_BYTES+TABLE_BYTES+IMAGE_SIZE};
    TlouBootHeader h={0}; Segment seg[2]={0}; Reloc reloc[3]={0};
    LinkedModule mods[16]={0}; char names[3][128]={0};
    uint64_t count=0,procparam=0,tls[4]={0},bindings[3]={0},kinds[3]={0};
    unsigned char *image=NULL;
    int result=2;
    if(tlou_boot_header_read(smoke_boot_read,&source,&h)!=TLOU_BOOT_OK) goto done;
    if(tlou_boot_tables_read(smoke_boot_read,&source,&h,PAGE_SIZE,seg,reloc,names,
        mods,&count,tls,&procparam,bindings,kinds)) { result=3; goto done; }
    if(count!=1 || procparam!=4096 || tls[0]!=4160 || tls[1]!=4 ||
       tls[2]!=16 || tls[3]!=8 || mods[0].init!=64 ||
       bindings[1]!=64 || kinds[1]!=1 || source.remaining!=IMAGE_SIZE) { result=4; goto done; }
    image=tlou_uwp_low_map(IMAGE_SIZE,3);
    if(!image) { result=5; goto done; }
    if(smoke_boot_read(&source,image,IMAGE_SIZE)!=IMAGE_SIZE || source.remaining) { result=6; goto done; }
    for(unsigned i=0;i<3;++i) {
        uintptr_t value=0; int resolved=0;
        if(tlou_boot_reloc_resolve(&reloc[i],(uintptr_t)image,UINT64_C(0x100000),
             UINT64_C(0x200000),PAGE_SIZE,seg,2,(const char (*)[128])names,
             bindings,kinds,1,smoke_memory_resolve,&value,&resolved)) { result=7; goto done; }
        if(resolved!=(i<2)) { result=8; goto done; }
        if((i==0 && value!=runtime_memory_resolve(names[0])) ||
           (i==1 && value!=(uintptr_t)(image+64)) ||
           (i==2 && value!=UINT64_C(0x100040))) { result=9; goto done; }
        tlou_boot_reloc_write(image,&reloc[i],value);
    }
    /* Mismatched linked binding type must be rejected, even if its
     * address is inside an otherwise valid segment. */
    kinds[1]=2;
    uintptr_t value=0; int resolved=0;
    if(!tlou_boot_reloc_resolve(&reloc[1],(uintptr_t)image,0,0,PAGE_SIZE,seg,2,
        (const char (*)[128])names,bindings,kinds,1,smoke_memory_resolve,&value,&resolved)) { result=10; goto done; }
    DWORD previous;
    if(!VirtualProtectFromApp(image,PAGE_SIZE,PAGE_EXECUTE_READ,&previous) ||
       !FlushInstructionCache(GetCurrentProcess(),image,PAGE_SIZE)) { result=11; goto done; }
    typedef uint64_t (ABI *Entry)(void);
    if(((Entry)image)()!=UINT64_C(4608)*1024*1024) { result=12; goto done; }
    if(((Entry)(image+16))()!=42) { result=13; goto done; }
    result=0;
done:
    if(image) VirtualFree(image,0,MEM_RELEASE);
    free(file);
    return result;
}

#include "red_zone.h"
static void smoke_put32(unsigned char *p,uint32_t n) {
    for(unsigned i=0;i<4;++i) { p[i]=(unsigned char)n; n>>=8; }
}
int tlou_red_zone_selftest(void) {
    enum { PAGE_SIZE=4096, HEADER=56, SECTION_HEADER=36+44 };
    /* Original SysV leaf writes and reads rsp-8. The synthetic protected
     * stub reserves 128 bytes and uses rsp+120 instead. Both return 42.
     * This verifies the actual TLOU table parser, SHA, patch application,
     * group skip semantics and executable stub, not the Python generator. */
    static const unsigned char original[]={0xc7,0x44,0x24,0xf8,42,0,0,0,0x8b,0x44,0x24,0xf8,0xc3};
    static const unsigned char patch[]={0xe9,0xfb,0x0f,0,0,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90};
    static const unsigned char stub[]={0x48,0x81,0xec,0x80,0,0,0,0xc7,0x44,0x24,0x78,42,0,0,0,
        0x8b,0x44,0x24,0x78,0x48,0x81,0xc4,0x80,0,0,0,0xc3};
    static const unsigned char digest[]={0x18,0x19,0x59,0x8d,0x18,0xba,0x6a,0x88,0x83,0xfd,0x43,0xd6,0x82,0xee,0x02,0xe9,
        0x54,0xc4,0x96,0x4b,0x3b,0xda,0xd9,0xe6,0x5d,0x63,0xd4,0xd5,0x2b,0xec,0x7d,0x11};
    enum { GROUP_BYTES=20+10+2*sizeof(original),
           TABLE_BYTES=HEADER+SECTION_HEADER+sizeof(stub)+GROUP_BYTES };
    unsigned char table[TABLE_BYTES]={0};
    memcpy(table,"G3RZTAB1",8);
    smoke_boot_put64(table+8,PAGE_SIZE);
    memcpy(table+16,digest,32);
    smoke_boot_put64(table+48,TABLE_BYTES-HEADER);
    unsigned char *sec=table+HEADER;
    memcpy(sec,"G3RZONE1",8);
    smoke_boot_put64(sec+8,PAGE_SIZE);
    smoke_put32(sec+16,sizeof(stub)); smoke_put32(sec+20,1);
    smoke_put32(sec+24,GROUP_BYTES); smoke_put32(sec+28,1);
    memcpy(sec+SECTION_HEADER,stub,sizeof(stub));
    unsigned char *group=sec+SECTION_HEADER+sizeof(stub);
    smoke_put32(group+12,sizeof(stub));
    group[16]=2; group[18]=1;
    unsigned char *record=group+20; record[8]=sizeof(original);
    memcpy(record+10,original,sizeof(original));
    memcpy(record+10+sizeof(original),patch,sizeof(patch));
    RedZoneTable *t=red_zone_load_bytes(table,sizeof(table));
    if(!t) return 1;
    unsigned char *image=tlou_uwp_low_map(PAGE_SIZE*2,3);
    int result=2;
    if(!image) goto done;
    memset(image,0,PAGE_SIZE*2);
    memcpy(image,original,sizeof(original));
    if(!red_zone_matches(t,image,PAGE_SIZE)||red_zone_code_size(t)!=sizeof(stub)) { result=3; goto done; }
    RedZoneTable *bad=red_zone_load_bytes(table,sizeof(table)-1);
    if(bad) { red_zone_free(bad); result=4; goto done; }
    image[0]^=1;
    if(red_zone_matches(t,image,PAGE_SIZE)) { result=5; goto done; }
    RedZoneReport report=red_zone_apply(t,image,image+PAGE_SIZE);
    if(report.groups || report.skipped!=1 || image[0]!=(original[0]^1)) { result=6; goto done; }
    memcpy(image,original,sizeof(original));
    report=red_zone_apply(t,image,image+PAGE_SIZE);
    if(report.groups!=1 || report.protected_instructions!=2 || report.skipped ||
       memcmp(image,patch,sizeof(patch)) || memcmp(image+PAGE_SIZE,stub,sizeof(stub))) { result=7; goto done; }
    uint64_t site=UINT64_MAX;
    if(!red_zone_site_of_stub(t,(uintptr_t)(image+PAGE_SIZE+8),&site)||site!=0) { result=8; goto done; }
    DWORD old;
    if(!VirtualProtectFromApp(image,PAGE_SIZE*2,PAGE_EXECUTE_READ,&old) ||
       !FlushInstructionCache(GetCurrentProcess(),image,PAGE_SIZE*2)) { result=9; goto done; }
    typedef uint32_t (ABI *Entry)(void);
    if(((Entry)image)()!=42) { result=10; goto done; }
    result=0;
done:
    if(image) VirtualFree(image,0,MEM_RELEASE);
    red_zone_free(t);
    return result;
}

#include "guest_tls.h"
#include <malloc.h>
typedef struct {
    DWORD slot;
    void *entry;
    const TlouTlsModule *modules;
    uint32_t marker;
    int result;
} SmokeTlsThread;
static int smoke_tls_run(SmokeTlsThread *state) {
    static const uint32_t initial=42;
    size_t offset=0,allocation=0,alignment=0;
    if(!tlou_tls_layout(sizeof(initial),64,64,&offset,&allocation,&alignment)||offset!=64) return 1;
    unsigned char *block=_aligned_malloc(allocation,alignment);
    if(!block) return 2;
    uint64_t dtv[3]={0};
    uint64_t *tcb=tlou_tls_init(block,offset,&initial,sizeof(initial),dtv,state);
    unsigned char *module_blocks[TLOU_TLS_MODULES]={0};
    int result=3;
    if(!TlsSetValue(state->slot,tcb)) goto done;
    typedef uint32_t (ABI *Entry)(void);
    Entry entry=(Entry)state->entry;
    if(entry()!=42 || tcb[0]!=(uintptr_t)tcb || tcb[2]!=(uintptr_t)state) { result=4; goto done; }
    for(size_t i=sizeof(initial);i<offset;++i) if(block[i]) { result=5; goto done; }
    memcpy(block,&state->marker,sizeof(state->marker));
    if(entry()!=state->marker) { result=6; goto done; }
    uint64_t index[2]={2,0};
    uint32_t *value=tlou_tls_module_address(state->modules,module_blocks,index);
    if(!value || *value!=42) { result=7; goto done; }
    *value=state->marker;
    if(tlou_tls_module_address(state->modules,module_blocks,index)!=value || *value!=state->marker) { result=8; goto done; }
    index[1]=4;
    unsigned char *zero=tlou_tls_module_address(state->modules,module_blocks,index);
    if(!zero || *zero) { result=9; goto done; }
    result=0;
done:
    TlsSetValue(state->slot,NULL);
    for(unsigned i=0;i<TLOU_TLS_MODULES;++i) free(module_blocks[i]);
    _aligned_free(block);
    return result;
}
static DWORD WINAPI smoke_tls_thread(void *context) {
    SmokeTlsThread *state=context;
    state->result=smoke_tls_run(state);
    return 0;
}
int tlou_guest_tls_selftest(void) {
    static const uint32_t initial=42;
    TlouTlsModule modules[TLOU_TLS_MODULES]={0};
    if(!tlou_tls_module_set(modules,2,&initial,sizeof(initial),64)) return 1;
    if(tlou_tls_module_set(modules,1,&initial,4,64) ||
       tlou_tls_module_set(modules,3,&initial,8,4)) return 2;
    DWORD slot=TlsAlloc();
    if(slot==TLS_OUT_OF_INDEXES) return 3;
    if(slot>=64) { TlsFree(slot); return 4; }
    unsigned char *code=tlou_uwp_low_map(4096,3);
    int result=5;
    if(!code) goto done;
    /* mov rax,gs:[0]; mov eax,[rax-64]; ret.
     * Rewrite with the actual desktop loader TCB patch helper. */
    static const unsigned char entry[]={0x65,0x48,0x8b,0x04,0x25,0,0,0,0,0x8b,0x40,0xc0,0xc3};
    memcpy(code,entry,sizeof(entry));
    Segment segment={0,sizeof(entry),5};
    if(tlou_patch_tcb_loads(code,&segment,1,0x1480+8*slot)!=1 ||
       tlou_patch_tcb_loads(code,&segment,1,0x1480+8*slot)!=0) { result=6; goto done; }
    DWORD old;
    if(!VirtualProtectFromApp(code,4096,PAGE_EXECUTE_READ,&old) ||
       !FlushInstructionCache(GetCurrentProcess(),code,4096)) { result=7; goto done; }
    SmokeTlsThread first={slot,code,modules,111,-1},second={slot,code,modules,222,-1};
    HANDLE worker=CreateThread(NULL,0,smoke_tls_thread,&second,0,NULL);
    if(!worker) { result=8; goto done; }
    first.result=smoke_tls_run(&first);
    DWORD wait=WaitForSingleObject(worker,INFINITE);
    CloseHandle(worker);
    if(wait!=WAIT_OBJECT_0 || first.result || second.result) { result=9; goto done; }
    result=0;
done:
    if(code) VirtualFree(code,0,MEM_RELEASE);
    TlsFree(slot);
    return result;
}

/* Call the original NID exports, not a parallel thread implementation. */
typedef void *(ABI *SmokeGuestEntry)(void*);
typedef int32_t (ABI *SmokeThreadCreate)(void**,void**,SmokeGuestEntry,void*,const char*);
typedef int32_t (ABI *SmokeThreadJoin)(void*,void**);
typedef void *(ABI *SmokeThreadSelf)(void);
typedef void (ABI *SmokeThreadExit)(void*);
static ABI void *smoke_guest_thread_entry(void *arg) {
    SmokeThreadSelf self=(SmokeThreadSelf)runtime_thread_resolve("aI+OeCz8xrQ#libkernel");
    if(!self || !self() || *runtime_errno()!=0) return (void*)1;
    *runtime_errno()=123;
    if((uintptr_t)arg==42) return (void*)42;
    SmokeThreadExit guest_exit=(SmokeThreadExit)runtime_thread_resolve("3kg7rT0NQIs#libkernel");
    guest_exit(arg);
    return (void*)2; /* Unreachable when the original jump bridge works. */
}
int tlou_runtime_thread_selftest(void) {
    static const uint32_t tls_data=42;
    runtime_set_main_tls(&tls_data,sizeof(tls_data),64,64);
    runtime_thread_attach_main();
    *runtime_errno()=77;
    SmokeThreadCreate create=(SmokeThreadCreate)runtime_thread_resolve("6UgtwV+0zb4#libkernel");
    SmokeThreadJoin join=(SmokeThreadJoin)runtime_thread_resolve("onNY9Byn-W8#libkernel");
    if(!create || !join) return 1;
    void *first=NULL,*second=NULL,*result=NULL;
    if(create(&first,NULL,smoke_guest_thread_entry,(void*)42,"smoke-return")) return 2;
    if(join(first,&result)||result!=(void*)42) return 3;
    if(create(&second,NULL,smoke_guest_thread_entry,(void*)99,"smoke-exit")) return 4;
    if(join(second,&result)||result!=(void*)99) return 5;
    if(*runtime_errno()!=77 || first==second || join(second,NULL)==0) return 6;
    *runtime_errno()=0;
    return 0;
}

/* System V boundary for the first linked-module initializer in the boot diagnostic. */
uint32_t runtime_thread_tcb_offset(void);
uint64_t tlou_boot_patch_tcb(unsigned char *image, const Segment *segments, size_t count) {
    return tlou_patch_tcb_loads(image,segments,count,runtime_thread_tcb_offset());
}
extern void tlou_boot_checkpoint(const char *message);
int tlou_boot_call_init(void *entry) {
    typedef int (ABI *Init)(uint64_t,void*,void*);
    tlou_boot_checkpoint("Module init: attaching guest thread");
    runtime_thread_attach_main();
    tlou_boot_checkpoint("Module init: calling guest initializer");
    return ((Init)entry)(0,NULL,NULL);
}
extern void tlou_boot_pending_import(uint32_t index);
ABI void tlou_boot_missing_function(uint32_t index) {
    tlou_boot_pending_import(index);
}


#include "linked_tls.inc"
#include "application_heap.inc"
#include "startup_imports.inc"
void tlou_boot_seed_canary(uint64_t seed) {
    stack_canary = seed & ~UINT64_C(255);
}
uintptr_t tlou_boot_startup_import(const char *name, int is_data) {
    return startup_import(name, is_data);
}
static ABI void traced_heap_registration(void **api) {
    tlou_boot_checkpoint("Module init: entered application heap registration");
    guest_set_heap_api(api);
    tlou_boot_checkpoint("Module init: completed application heap registration");
}
uintptr_t tlou_boot_module_resolve(const char *name) {
    if (!strcmp(name, "p5EcQeEeJAE#libkernel")) return (uintptr_t)traced_heap_registration;
    if (!strcmp(name, "vNe1w4diLCs#libkernel")) return (uintptr_t)guest_tls_get_addr;
    if (!strcmp(name, "959qrazPIrg#libkernel")) return (uintptr_t)guest_procparam;
    return 0;
}
