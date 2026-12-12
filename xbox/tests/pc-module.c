/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Compile the PC kernel with the actual thread metadata provider. Match
 * probe.c startup order without dispatching guest code or GPU services. */
#include "../../gow3_pc/src/runtime_kernel.c"
#include <assert.h>
#ifdef NDEBUG
#error Assertions must be enabled
#endif

int main(void) {
    static unsigned char image[16384];
    const uint64_t rows[][3]={{0,4096,5},{8192,4096,6},{12288,4096,0}};
    uintptr_t base=(uintptr_t)image;
    runtime_set_main_tls(image+8192,16,65,64);
    runtime_set_main_module(image,rows,3);
    GuestModuleEx ex={.size=sizeof ex};
    assert(!module_info_from_addr(base,1,&ex));
    assert(!ex.id && ex.ref_count==1 && !strcmp(ex.name,"eboot.bin"));
    assert(ex.tls_index==1 && ex.tls_init==base+8192 && ex.tls_filesz==16);
    assert(ex.tls_memsz==65 && ex.tls_offset==128 && ex.tls_align==64);
    assert(elf_phdr_match_addr(&ex,base) && elf_phdr_match_addr(&ex,base+4095));
    assert(!elf_phdr_match_addr(&ex,base+4096));
    assert(!elf_phdr_match_addr(&ex,base+8192));
    assert(!module_info_from_addr(base+8192,2,&ex));
    assert((uint32_t)module_info_from_addr(base,2,&ex)==0x80020003u);
    assert((uint32_t)module_info_from_addr(base+8192,1,&ex)==0x80020003u);
    assert((uint32_t)module_info_from_addr(base+12288,2,&ex)==0x80020003u);
    assert((uint32_t)module_info_from_addr(base+4096,1,&ex)==0x80020003u);
    /* Smaller unwind records cannot be populated from the extended ABI. */
    unsigned char unwind[304]={0};
    assert((uint32_t)module_info_for_unwind(base,1,unwind)==0x80020003u);
    for (size_t i=0;i<sizeof unwind;i++) assert(!unwind[i]);
    runtime_set_main_tls(NULL,0,0,0);
    assert(!module_info_from_addr(base,1,&ex) && ex.tls_init==base+8192);
    runtime_set_main_module(image,rows,3);
    assert(!module_info_from_addr(base,1,&ex) && !ex.tls_index && !ex.tls_init);
    runtime_set_main_tls(image+4095,2,2,16); /* crosses a hole */
    runtime_set_main_module(image,rows,3);
    assert((uint32_t)module_info_from_addr(base,1,&ex)==0x80020003u);
    puts("PASS: PC kernel module snapshot, executable matching and TLS lifetime");
    return 0;
}
