/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Real TLOU memory APIs, small synthetic data only. Called once on the
 * diagnostic worker; no asynchronous pager and no game fault handler yet. */
/* The scoped fault bridge is built with MSVC, not clang-cl. */
extern int smoke_fault_store(void*,uint32_t);
extern int smoke_fault_load(void*,uint32_t*);
extern int smoke_fault_guest(void*,uint32_t);

int tlou_memory_selftest(void (*log)(const char*)) {
    const uint32_t a=UINT32_C(0x13579bdf),b=UINT32_C(0x2468ace0);
    uint32_t value=0;
    int64_t physical=0;
    void *first=NULL,*alias=NULL,*again=NULL,*flex=NULL;
    if(direct_size()!=UINT64_C(4608)*1024*1024) return 1;
    log("Retail direct-memory report 4608 MiB: PASS");
    if(direct_allocate(0,(int64_t)POOL_SIZE,2*PAGE,PAGE,0,&physical)) return 2;
    if(direct_map(&first,2*PAGE,3,0,physical,PAGE)) return 3;
    if(!runtime_memory_read_backing((uintptr_t)first,&value,sizeof(value)) || value) return 4;
    log("Automatic guest page fault recovery: START");
    if(!smoke_fault_store(first,a)) return 32;
    log("Automatic guest page fault recovery: PASS");
    log("System V guest fault across host frame: START");
    if(!smoke_fault_guest((void *)((uintptr_t)first+PAGE),b)) return 41;
    if(!uwp_physical[((uint64_t)physical+PAGE)/PAGE].pinned) return 42;
    log("System V guest fault and guest-code pinning: PASS");
    if(!runtime_memory_write_backing((uintptr_t)first+PAGE,&b,sizeof(b))) return 6;
    if(!runtime_memory_read_backing((uintptr_t)first+PAGE,&value,sizeof(value)) || value!=b) return 7;
    log("Direct memory lazy commit and backing copies: PASS");
    if(direct_map(&alias,2*PAGE,3,0,physical,PAGE)) return 8;
    if(*(volatile uint32_t *)alias!=a || *(volatile uint32_t *)((uintptr_t)alias+PAGE)!=b) return 9;
    *(volatile uint32_t *)alias=b;
    if(*(volatile uint32_t *)first!=b) return 10;
    if(kernel_mprotect(first,PAGE,1)) return 11;
    if(!runtime_memory_write_backing((uintptr_t)first,&a,sizeof(a)) ||
       *(volatile uint32_t *)alias!=a) return 12;
    if(direct_unmap(first,2*PAGE) || direct_map(&again,2*PAGE,3,0,physical,PAGE)) return 13;
    if(*(volatile uint32_t *)again!=a || *(volatile uint32_t *)((uintptr_t)again+PAGE)!=b) return 14;
    if(direct_release((uint64_t)physical,2*PAGE)) return 15;
    log("Direct aliases, protected writes, remap and release: PASS");
    if(map_flexible(&flex,PAGE,3,0)) return 16;
    if(!runtime_memory_write_backing((uintptr_t)flex,&b,sizeof(b))) return 17;
    if(!runtime_memory_read_backing((uintptr_t)flex,&value,sizeof(value)) || value!=b) return 18;
    if(release_flexible(flex,PAGE)) return 19;
    flex=NULL;
    if(map_flexible(&flex,PAGE,3,0)) return 20;
    if(!runtime_memory_read_backing((uintptr_t)flex,&value,sizeof(value)) || value) return 21;
    if(release_flexible(flex,PAGE)) return 22;
    log("Flexible memory zero-on-reuse: PASS");

    /* Test sparse GPU copies across a hole, and preserve adjacent data. */
    log("Partial flexible unmap and sparse backing: START");
    flex=NULL;
    if(map_flexible(&flex,3*PAGE,3,0)) return 35;
    if(!runtime_memory_write_backing((uintptr_t)flex,&a,sizeof(a)) ||
       !runtime_memory_write_backing((uintptr_t)flex+2*PAGE,&b,sizeof(b))) return 36;
    if(release_flexible((void *)((uintptr_t)flex+PAGE),PAGE)) return 37;
    unsigned char *copy=malloc(3*PAGE);
    if(!copy) return 38;
    memset(copy,0xff,3*PAGE);
    runtime_memory_copy_backing((uintptr_t)flex,copy,3*PAGE);
    uint32_t left=0,right=0;
    memcpy(&left,copy,sizeof(left)); memcpy(&right,copy+2*PAGE,sizeof(right));
    int sparse_ok=left==a && right==b;
    for(size_t i=PAGE;i<2*PAGE;++i) if(copy[i]) { sparse_ok=0; break; }
    free(copy);
    if(!sparse_ok) return 39;
    if(release_flexible(flex,PAGE) ||
       release_flexible((void *)((uintptr_t)flex+2*PAGE),PAGE)) return 40;
    log("Partial flexible unmap and sparse backing: PASS");

    /* Explicit bounded swap test; no pressure thread is started. */
    log("Controlled disk page-out/page-in: START");
    first=NULL;
    if(direct_allocate(0,(int64_t)POOL_SIZE,PAGE,PAGE,3,&physical) ||
       direct_map(&first,PAGE,3,0,physical,PAGE)) return 23;
    if(!runtime_memory_write_backing((uintptr_t)first,&a,sizeof(a))) return 24;
    write_lock();
    UwpPage *page=uwp_page((uintptr_t)first);
    if(!page) { write_unlock(); return 25; }
    page->pageable=1; /* enable one test page only */
    uwp_swap_enabled=1;
    write_unlock();
    if(runtime_memory_page_out(PAGE)!=PAGE) return 26;
    if(!runtime_memory_read_backing((uintptr_t)first,&value,sizeof(value)) || value!=a) return 27;
    log("Automatic swapped page fault recovery: START");
    if(!smoke_fault_load(first,&value) || value!=a) return 34;
    log("Automatic swapped page fault recovery: PASS");
    if(direct_release((uint64_t)physical,PAGE)) return 30;
    uwp_swap_enabled=0;
    if(uwp_swap_alias) { UnmapViewOfFile(uwp_swap_alias); uwp_swap_alias=NULL; }
    if(uwp_swap_section) { CloseHandle(uwp_swap_section); uwp_swap_section=NULL; }
    if(uwp_swap_file!=INVALID_HANDLE_VALUE) { CloseHandle(uwp_swap_file); uwp_swap_file=INVALID_HANDLE_VALUE; }
    free(uwp_swap_frames); uwp_swap_frames=NULL;
    log("Controlled disk page-out/page-in: PASS");
    return 0;
}
