/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Dynamic TLS of linked modules: module IDs 2..7 (1 is the eboot's static TLS). */
#define TLS_MODULES TLOU_TLS_MODULES
static TlouTlsModule tls_modules[TLS_MODULES];
static _Thread_local unsigned char *tls_blocks[TLS_MODULES];
static void *process_param;
void runtime_set_procparam(void *param) { process_param=param; }
static ABI void *guest_procparam(void) { return process_param; }
void runtime_set_module_tls(uint64_t module,const void *data,uint64_t filesz,uint64_t memsz) {
    if(!tlou_tls_module_set(tls_modules,module,data,filesz,memsz)) {
        fputs("STOP: unsupported TLS module metadata\n",stderr); exit(21);
    }
}
void runtime_set_libc_tls(const void *data,uint64_t filesz,uint64_t memsz) { runtime_set_module_tls(2,data,filesz,memsz); }
static ABI void *guest_tls_get_addr(const uint64_t *index) {
    void *address=tlou_tls_module_address(tls_modules,tls_blocks,index);
    if(!address) { fputs("STOP: unsupported TLS module/offset or allocation failure\n",stderr); exit(21); }
    return address;
}

void runtime_release_linked_tls(void) {
    for (unsigned i=2;i<TLS_MODULES;++i) {
        free(tls_blocks[i]);
        tls_blocks[i]=NULL;
    }
}
