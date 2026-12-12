/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Single lookup path for packaged relocations and Linux integration tests.
 * Include after boot_runtime.inc, guest_tls.h and tlou_boot_checkpoint. */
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
uintptr_t tlou_boot_packaged_export(const char *name,int is_data) {
    uintptr_t startup=startup_import(name,is_data);
    if (is_data || startup) return startup;
    uintptr_t binding=tlou_boot_runtime_import(name,0);
    if (binding) return binding;
    if (!strcmp(name, "p5EcQeEeJAE#libkernel")) return (uintptr_t)traced_heap_registration;
    if (!strcmp(name, "vNe1w4diLCs#libkernel")) return (uintptr_t)guest_tls_get_addr;
    if (!strcmp(name, "959qrazPIrg#libkernel")) return (uintptr_t)guest_procparam;
    return 0;
}
