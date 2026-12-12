/* SPDX-License-Identifier: GPL-2.0-or-later */
/* C side of the packaged loader. Also compiled by the Linux ABI test.
 * The desktop runtime supplies its own runtime_lookup when runtime.c is linked. */
#include "import_symbols.inc"

uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *nid) {
    /* The diagnostic only links the memory export table so far. Keep
     * untested exports (especially the PC's no-op msync) out of the image. */
    const char *symbol=runtime_symbol(nid);
    if (!symbol || (strcmp(symbol,"sceKernelMapFlexibleMemory") &&
                    strcmp(symbol,"sceKernelMapNamedFlexibleMemory") &&
                    strcmp(symbol,"sceKernelReleaseFlexibleMemory") &&
                    strcmp(symbol,"sceKernelVirtualQuery") &&
                    strcmp(symbol,"mmap"))) return 0;
    for (size_t i=0;i<count;++i)
        if (!strcmp(table[i].name,symbol)) return (uintptr_t)table[i].function;
    return 0;
}

uintptr_t tlou_boot_runtime_import(const char *name,int is_data) {
    if (is_data) return 0;
    char buffer[128];
    const char *key=canonical_name(name,buffer);
    if (key!=name) {
        /* Restrict POSIX aliases to known pthread contracts. Never expose
         * arbitrary sceKernel functions under the POSIX library suffix. */
        const char *symbol=runtime_symbol(key);
        if (!symbol || strncmp(symbol,"pthread_",8)) return 0;
        return runtime_thread_resolve(key);
    }
    uintptr_t memory=runtime_memory_resolve(name);
    return memory ? memory : runtime_thread_resolve(name);
}
