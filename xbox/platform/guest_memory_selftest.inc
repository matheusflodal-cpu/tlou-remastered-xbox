/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Real TLOU memory APIs, small synthetic data only. Called once on the
 * diagnostic worker; no asynchronous pager and no game fault handler yet. */
/* Scope fault recovery to the diagnostic worker and one selected range.
 * Other faults must continue to the normal Windows handler. The actual
 * loader will later integrate this recovery into its own vectored handler. */
static DWORD smoke_fault_thread;
static uintptr_t smoke_fault_start,smoke_fault_end;
static unsigned smoke_fault_count;
static LONG CALLBACK smoke_memory_fault(PEXCEPTION_POINTERS exception) {
    EXCEPTION_RECORD *record=exception->ExceptionRecord;
    if(GetCurrentThreadId()!=smoke_fault_thread ||
       record->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION ||
       record->NumberParameters<2 || smoke_fault_count>=1024)
        return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t at=(uintptr_t)record->ExceptionInformation[1];
    ULONG_PTR access=record->ExceptionInformation[0];
    if(at<smoke_fault_start || at>=smoke_fault_end || (access!=0 && access!=1))
        return EXCEPTION_CONTINUE_SEARCH;
    if(!runtime_memory_handle_commit_fault(at,(int)access))
        return EXCEPTION_CONTINUE_SEARCH;
    ++smoke_fault_count;
    return EXCEPTION_CONTINUE_EXECUTION;
}
static PVOID smoke_fault_begin(void *base,uint64_t size) {
    smoke_fault_thread=GetCurrentThreadId();
    smoke_fault_start=(uintptr_t)base;
    smoke_fault_end=smoke_fault_start+size;
    smoke_fault_count=0;
    return AddVectoredExceptionHandler(1,smoke_memory_fault);
}
static int smoke_fault_end_scope(PVOID handler,unsigned expected) {
    int ok=RemoveVectoredExceptionHandler(handler)!=0 && smoke_fault_count==expected;
    smoke_fault_thread=0;
    smoke_fault_start=smoke_fault_end=0;
    return ok;
}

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
    PVOID fault_handler=smoke_fault_begin(first,PAGE);
    if(!fault_handler) return 31;
    *(volatile uint32_t *)first=a;
    if(!smoke_fault_end_scope(fault_handler,1)) return 32;
    log("Automatic guest page fault recovery: PASS");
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
    fault_handler=smoke_fault_begin(first,PAGE);
    if(!fault_handler) return 33;
    value=*(volatile uint32_t *)first;
    if(!smoke_fault_end_scope(fault_handler,1) || value!=a) return 34;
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
