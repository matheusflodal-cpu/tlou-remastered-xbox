/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifdef TLOU_UWP
/* The PC build registers this via runtime_services.c and import_names.inc. */
#include "heap_trace.inc"
#endif
static uint64_t stack_canary;
static ABI __attribute__((noreturn)) void stack_fail(void) {
#ifdef TLOU_UWP
    tlou_boot_checkpoint("Module init: STOP guest stack protector detected corruption");
#endif
    fputs("STOP: guest stack protector detected corruption\n", stderr);
    exit(22);
}

static uintptr_t startup_import(const char *name, int is_data) {
    if (is_data) {
        static int32_t need_libc_internal = 1; /* SDK marker variable referenced by Fios2 */
        if (!strcmp(name, "f7uOxY9mM1U#libkernel")) return (uintptr_t)&stack_canary;
        if (!strcmp(name, "ZT4ODD2Ts9o#libSceLibcInternal")) return (uintptr_t)&need_libc_internal;
        static const char *progname = "eboot.bin";
        if (!strcmp(name, "djxxOmW6-aw#libkernel")) return (uintptr_t)&progname;
        return 0;
    }
#ifdef TLOU_UWP
    if (!strcmp(name, "NWtTN10cJzE#libSceLibcInternalExt")) return (uintptr_t)heap_trace_info;
#endif
    if (!strcmp(name, "Ou3iL1abvng#libkernel")) return (uintptr_t)stack_fail;
    return 0;
}
