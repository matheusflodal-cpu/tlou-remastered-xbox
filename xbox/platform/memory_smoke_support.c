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
