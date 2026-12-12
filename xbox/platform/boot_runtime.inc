/* SPDX-License-Identifier: GPL-2.0-or-later */
/* C side of the packaged loader. Also compiled by the Linux ABI test.
 * The desktop runtime supplies its own runtime_lookup when runtime.c is linked. */
#include "import_symbols.inc"
#include "thread_keys.inc"
#include "guest_signal_mask.h"
#include "user_events.inc"

uint64_t tlou_boot_clock_start(void);
uintptr_t tlou_app0_import(const char *name);
uintptr_t tlou_boot_clock_import(const char *name);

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
    if (!strcmp(name,"6xVpy0Fdq+I#libkernel") || !strcmp(name,"aPcyptbOiZs#libkernel"))
        return (uintptr_t)guest_sigprocmask;
    if (!strcmp(name,"VkTAsrZDcJ0#libkernel")) return (uintptr_t)guest_sigfillset;
    uintptr_t file=tlou_app0_import(name);
    if (file) return file;
    uintptr_t timer=tlou_boot_clock_import(name);
    if (timer) return timer;
    uintptr_t event=eq_import(name);
    if (event) return event;
    char buffer[128];
    const char *key=canonical_name(name,buffer);
    if (key!=name) {
        /* Restrict POSIX aliases to known pthread contracts. Never expose
         * arbitrary sceKernel functions under the POSIX library suffix. */
        const char *symbol=runtime_symbol(key);
        if (!symbol || strncmp(symbol,"pthread_",8)) return 0;
        uintptr_t sync=runtime_mutex_resolve(key);
        return sync ? sync : runtime_thread_resolve(key);
    }
    /* Exact libkernel imports only. The POSIX wrappers have different errors. */
    if (!strcmp(name,"14bOACANTBo#libkernel")) return (uintptr_t)thread_once;
    if (!strcmp(name,"eoht7mQOCmo#libkernel")) return (uintptr_t)key_get;
    if (!strcmp(name,"geDaqgH9lTg#libkernel")) return (uintptr_t)key_create;
    if (!strcmp(name,"PrdHuuDekhY#libkernel")) return (uintptr_t)key_delete;
    if (!strcmp(name,"+BzXYkqYeLE#libkernel")) return (uintptr_t)key_set;
    uintptr_t sync=runtime_mutex_resolve(name);
    if (sync) return sync;
    sync=runtime_sema_resolve(name);
    if (sync) return sync;
    sync=runtime_rwlock_resolve(name);
    if (sync) return sync;
    uintptr_t memory=runtime_memory_resolve(name);
    return memory ? memory : runtime_thread_resolve(name);
}
