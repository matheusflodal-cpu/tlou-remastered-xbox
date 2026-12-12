/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Single lookup path for packaged relocations and Linux integration tests.
 * Include after boot_runtime.inc, guest_tls.h and tlou_boot_checkpoint. */
#include <stdio.h>
#include <stdlib.h>
#include "module_queries.inc"
#include "linked_tls.inc"
#include "application_heap.inc"
#include "startup_imports.inc"
void tlou_boot_seed_canary(uint64_t seed) {
    stack_canary = seed & ~UINT64_C(255);
}
static ABI void traced_heap_registration(void **api) {
    tlou_boot_checkpoint("Module init: entered application heap registration");
    guest_set_heap_api(api);
    tlou_boot_checkpoint("Module init: completed application heap registration");
}
/* An inventory hit alone cannot establish that the guest called the
 * function. Trace the first non-null call only, without logging pointers
 * or heap contents. A fault during the write leaves only the first marker. */
static ABI void traced_heap_info(unsigned char *info) {
    static unsigned seen;
    int first=info && !__atomic_exchange_n(&seen,1,__ATOMIC_RELAXED);
    if (first) tlou_boot_checkpoint("Module init: entered sceLibcHeapGetTraceInfo");
    heap_trace_info(info);
    if (first) tlou_boot_checkpoint("Module init: returned from sceLibcHeapGetTraceInfo");
}
/* Same SysV int contract as runtime_kernel.c:hard_exit. This diagnostic
 * owns its process. A guest exit, even with status zero, must never return
 * to the initializer dispatcher or run process cleanup handlers. */
static ABI __attribute__((noreturn)) void packaged_hard_exit(int status) {
    char line[80];
    snprintf(line,sizeof line,"Module init: guest _exit status=%d",status);
    tlou_boot_checkpoint(line);
    _Exit(status);
}
uintptr_t tlou_boot_packaged_export(const char *name,int is_data) {
    if (!is_data && !strcmp(name,"6Z83sYWFlA8#libkernel")) return (uintptr_t)packaged_hard_exit;
    uintptr_t startup=startup_import(name,is_data);
    if (!is_data && startup==(uintptr_t)heap_trace_info) return (uintptr_t)traced_heap_info;
    if (is_data || startup) return startup;
    if (!strcmp(name,"kUpgrXIrz7Q#libkernel")) return (uintptr_t)module_info;
    if (!strcmp(name,"IuxnUuXk6Bg#libkernel")) return (uintptr_t)module_list;
    if (!strcmp(name,"f7KBOafysXo#libkernel")) return (uintptr_t)module_info_from_addr;
    if (!strcmp(name,"Fjc4-n1+y2g#libkernel")) return (uintptr_t)elf_phdr_match_addr;
    uintptr_t binding=tlou_boot_runtime_import(name,0);
    if (binding) return binding;
    if (!strcmp(name, "p5EcQeEeJAE#libkernel")) return (uintptr_t)traced_heap_registration;
    if (!strcmp(name, "vNe1w4diLCs#libkernel")) return (uintptr_t)guest_tls_get_addr;
    if (!strcmp(name, "959qrazPIrg#libkernel")) return (uintptr_t)guest_procparam;
    return 0;
}
