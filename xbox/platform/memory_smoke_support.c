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
