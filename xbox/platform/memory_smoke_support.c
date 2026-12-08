/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Diagnostic-only link support: no guest import resolver or thread runtime
 * is installed yet. Replace these two symbols with the real runtime when
 * integrating the guest loader. */
#include "runtime.h"
#include <string.h>
static __thread int32_t smoke_errno;
int32_t *runtime_errno(void) { return &smoke_errno; }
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
