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
