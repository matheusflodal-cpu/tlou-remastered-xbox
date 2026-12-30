/* From Cosmo/gow3_xbox, xbox/platform/guest_swap_test.inc (Devran Cosmo Uenal, GPL-2.0): run in CI. */
typedef struct { uintptr_t address; int stop,error; } UwpSwapReader;
extern int runtime_file_paged_selftest(void *buffer,uint64_t size);
static uint64_t uwp_swap_test_word(uint64_t index) { return index^UINT64_C(0x6d2a8c1e4790b3f5); }
static void *uwp_swap_test_reader(void *opaque) {
    UwpSwapReader *reader=opaque;
    while(!__atomic_load_n(&reader->stop,__ATOMIC_ACQUIRE)) {
        const volatile uint64_t *data=(void *)reader->address;
        for(unsigned i=0;i<PAGE/8;++i)
            if(data[i]!=uwp_swap_test_word(4*PAGE/8+i)) { __atomic_store_n(&reader->error,1,__ATOMIC_RELEASE); return NULL; }
    }
    return NULL;
}
/* Threads that count up their own word of every page while pages are written ahead and leave: no count
 * may be lost, whether made through the view or behind the page protections. */
typedef struct { uintptr_t base; unsigned slot,pages; int error; uint64_t rounds; } UwpSwapCounter;
static int uwp_swap_test_stop;
static void *uwp_swap_test_counter(void *opaque) {
    UwpSwapCounter *c=opaque;
    uint32_t *counts=calloc(c->pages,sizeof(*counts)); uint32_t seed=c->slot*7919+1;
    if(!counts) { c->error=1; return NULL; }
    while(!__atomic_load_n(&uwp_swap_test_stop,__ATOMIC_ACQUIRE) && !c->error) {
        seed=seed*1664525+1013904223;
        const unsigned n=(seed>>8)%c->pages;
        const uintptr_t at=c->base+(uint64_t)n*PAGE+4096*(c->slot==3 ? 3 : c->slot%3)+64+4*c->slot;
        uint32_t seen;
        if(seed>>28==0) { if(!runtime_memory_read_backing(at,&seen,4)) c->error=2; }
        else seen=*(volatile uint32_t *)at;
        if(seen!=counts[n]) { c->error=3; break; }
        ++counts[n];
        if(((seed>>24)&15)==1) { if(!runtime_memory_write_backing(at,&counts[n],4)) c->error=4; }
        else *(volatile uint32_t *)at=counts[n];
        if(((seed>>20)&63)==1 && c->slot==3) { // the only one in that quarter of the page
            const uintptr_t sub=at&~(uintptr_t)4095;
            read_lock(); const int bad=host_protect(sub,4096,PROT_READ)||host_protect(sub,4096,PROT_READ|PROT_WRITE); read_unlock();
            if(bad) c->error=5;
        }
        ++c->rounds;
    }
    for(unsigned n=0;n<c->pages && !c->error;++n)
        if(*(volatile uint32_t *)(c->base+(uint64_t)n*PAGE+4096*(c->slot==3 ? 3 : c->slot%3)+64+4*c->slot)!=counts[n]) c->error=6;
    free(counts);
    return NULL;
}
static int uwp_swap_test_counters(void) {
    const uint64_t size=UINT64_C(24)<<20;
    int64_t physical=0; void *mapping=NULL;
    const uint64_t mapped=UINT64_C(256)<<20;
    if(direct_allocate(INT64_C(3)<<30,(int64_t)POOL_SIZE,mapped,PAGE,3,&physical) ||
       direct_map(&mapping,mapped,0x33,0,physical,PAGE)) return 1;
    for(uint64_t n=0;n<size;n+=4096) *(volatile uint32_t *)((uintptr_t)mapping+n)=0;
    uwp_swap_reclaim(size,1);
    UwpSwapCounter counters[8]; pthread_t threads[8];
    __atomic_store_n(&uwp_swap_test_stop,0,__ATOMIC_RELEASE);
    for(unsigned i=0;i<8;++i) {
        counters[i]=(UwpSwapCounter){.base=(uintptr_t)mapping,.slot=i,.pages=(unsigned)(size/PAGE)};
        if(pthread_create(&threads[i],NULL,uwp_swap_test_counter,&counters[i])) return 2;
    }
    const uint64_t left=uwp_swap_left,kept=uwp_swap_kept,waits=uwp_swap_waits,until=GetTickCount64()+4000;
    // Pages become private again and go back to the disk meanwhile.
    const uint64_t private_again=uwp_swap_kept_pages;
    for(unsigned n=0;GetTickCount64()<until;++n) {
        unsigned looked; uwp_swap_view_write_out(&looked); if(!looked) Sleep(1);
        if(n%4==0) uwp_swap_keep_some(8,1);
        if(n%16==0) uwp_swap_reclaim(UINT64_C(1)<<20,0);
    }
    printf("UWP swap counters: %" PRIu64 " pages private again\n",uwp_swap_kept_pages-private_again);
    __atomic_store_n(&uwp_swap_test_stop,1,__ATOMIC_RELEASE);
    int error=0; uint64_t rounds=0;
    for(unsigned i=0;i<8;++i) { if(pthread_join(threads[i],NULL)) error=9; if(counters[i].error) error=10+counters[i].error; rounds+=counters[i].rounds; }
    printf("UWP swap counters: %" PRIu64 " rounds, %" PRIu64 " pages written ahead, %" PRIu64 " kept, %" PRIu64 " shared reads, result %d\n",
           rounds,uwp_swap_left-left,uwp_swap_kept-kept,uwp_swap_waits-waits,error);
    if(!error && (uwp_swap_left==left || !rounds || uwp_swap_kept_pages==private_again)) error=20;
    if(direct_release((uint64_t)physical,mapped)) return 3;
    return error;
}
/* Whole ranges written and read behind the protections, which change meanwhile, while the pages go to the
 * disk and come back: each thread finds its own bytes again. */
static void *uwp_swap_test_ranges(void *opaque) {
    UwpSwapCounter *c=opaque;
    const uint64_t span=(uint64_t)c->pages*PAGE;
    unsigned char *mine=calloc(1,span),*seen=malloc(span); uint32_t seed=c->slot*104729+7;
    if(!mine||!seen) { c->error=1; return NULL; }
    while(!__atomic_load_n(&uwp_swap_test_stop,__ATOMIC_ACQUIRE) && !c->error) {
        seed=seed*1664525+1013904223;
        const uint64_t at=(seed>>4)%(span-40000), size=65+(seed>>9)%39000;
        for(uint64_t i=0;i<size;i+=97) mine[at+i]=(unsigned char)(seed+i);
        const uintptr_t page=(c->base+at)&~(uintptr_t)4095;
        read_lock(); const int bad=host_protect(page,size,(seed>>28)&3 ? PROT_READ : 0); read_unlock();
        if(bad) c->error=2;
        else if(!runtime_memory_write_backing(c->base+at,mine+at,size)) c->error=3;
        else if(!runtime_memory_read_backing(c->base+at,seen,size) || memcmp(seen,mine+at,size)) c->error=4;
        read_lock(); const int worse=host_protect(page,size,PROT_READ|PROT_WRITE); read_unlock();
        if(worse) c->error=5;
        // A fence's store, behind the protections or not, and the same page once more by the game.
        const uint64_t word=(at+64)&~(uint64_t)7; const uint64_t value=((uint64_t)seed<<32)|c->slot;
        memcpy(mine+word,&value,8);
        if(!runtime_memory_write_backing(c->base+word,&value,8) || *(volatile uint64_t *)(c->base+word)!=value) c->error=8;
        mine[at]^=255; *(volatile unsigned char *)(c->base+at)=mine[at];
        if((c->rounds&15)==0 && !c->error &&
           (!runtime_memory_read_backing(c->base,seen,span) || memcmp(seen,mine,span))) c->error=6;
        ++c->rounds;
    }
    if(!c->error && memcmp((void *)c->base,mine,span)) c->error=7;
    free(mine); free(seen);
    return NULL;
}
/* Pages the game may not touch, read behind the protections by several threads at once while others change
 * the ones beside them: always the same bytes, and hidden still at the end. */
static uintptr_t uwp_swap_test_hidden;
#define UWP_HIDDEN_PAGES 24
static void *uwp_swap_test_hidden_reads(void *opaque) {
    UwpSwapCounter *c=opaque;
    unsigned char *seen=malloc(UWP_HIDDEN_PAGES*PAGE); uint32_t seed=c->slot*7919+3;
    if(!seen) { c->error=1; return NULL; }
    while(!__atomic_load_n(&uwp_swap_test_stop,__ATOMIC_ACQUIRE) && !c->error) {
        seed=seed*1664525+1013904223;
        const uint64_t at=(seed>>5)%(UWP_HIDDEN_PAGES*PAGE-20000),size=1+(seed>>11)%20000;
        if(!runtime_memory_read_backing(uwp_swap_test_hidden+at,seen,size)) c->error=2;
        for(uint64_t i=0;i<size && !c->error;++i) if(seen[i]!=(unsigned char)((at+i)*31+((at+i)>>12))) c->error=3;
        // Every fourth page is this test's to hide and show; its bytes stay.
        const uintptr_t mine=uwp_swap_test_hidden+((seed>>7)%(UWP_HIDDEN_PAGES/4)*4+3)*PAGE+((seed>>3)&3)*4096;
        read_lock(); const int bad=host_protect(mine,4096,(seed>>30)&1 ? PROT_READ : 0); read_unlock();
        if(bad) c->error=4;
        ++c->rounds;
    }
    free(seen);
    return NULL;
}
static int uwp_swap_test_hidden_threads(void) {
    const uint64_t mapped=UINT64_C(256)<<20; /* smaller ones never go to the disk */
    int64_t physical=0; void *mapping=NULL;
    if(direct_allocate(INT64_C(3)<<30,(int64_t)POOL_SIZE,mapped,PAGE,3,&physical) ||
       direct_map(&mapping,mapped,0x33,0,physical,PAGE)) return 1;
    uwp_swap_test_hidden=(uintptr_t)mapping;
    for(uint64_t n=0;n<UWP_HIDDEN_PAGES*PAGE;++n) ((volatile unsigned char *)mapping)[n]=(unsigned char)(n*31+(n>>12));
    // (Hidden, they no longer leave by themselves: half of them out first.)
    if(uwp_swap_reclaim(UWP_HIDDEN_PAGES/2*PAGE,1)<UWP_HIDDEN_PAGES/2*PAGE) return 5;
    read_lock(); const int bad=host_protect((uintptr_t)mapping,UWP_HIDDEN_PAGES*PAGE,0); read_unlock();
    if(bad) return 2;
    UwpSwapCounter workers[6]; pthread_t threads[6];
    const uint64_t shared=uwp_hidden_reads;
    __atomic_store_n(&uwp_swap_test_stop,0,__ATOMIC_RELEASE);
    for(unsigned i=0;i<6;++i) {
        workers[i]=(UwpSwapCounter){.slot=i};
        if(pthread_create(&threads[i],NULL,uwp_swap_test_hidden_reads,&workers[i])) return 3;
    }
    const uint64_t until=GetTickCount64()+2000;
    while(GetTickCount64()<until) { unsigned looked; uwp_swap_reclaim(UINT64_C(1)<<18,0); uwp_swap_view_write_out(&looked); }
    __atomic_store_n(&uwp_swap_test_stop,1,__ATOMIC_RELEASE);
    int error=0; uint64_t rounds=0;
    for(unsigned i=0;i<6;++i) { if(pthread_join(threads[i],NULL)) error=9; if(workers[i].error) error=10+workers[i].error; rounds+=workers[i].rounds; }
    for(uint64_t page=0;page<UWP_HIDDEN_PAGES && !error;++page) if(page%4!=3) for(uint64_t i=0;i<4;++i) {
        MEMORY_BASIC_INFORMATION info;
        const uintptr_t at=(uintptr_t)mapping+page*PAGE+i*4096;
        if(!VirtualQuery((void *)at,&info,sizeof(info)) || (info.State==MEM_COMMIT && info.Protect!=PAGE_NOACCESS)) error=20;
    }
    printf("UWP hidden pages: %" PRIu64 " rounds, %" PRIu64 " pages read with the lock shared, result %d\n",rounds,uwp_hidden_reads-shared,error);
    if(!error && uwp_hidden_reads==shared) error=21;
    if(direct_release((uint64_t)physical,mapped)) return 4;
    return error;
}
/* As the GPU's tracking does: pages made read-only, whose next write must be noticed, by its fault or by the
 * pager that made the page private at that moment. Eight threads, each with its own quarters of the pages. */
#define UWP_TRACKED_PAGES 192
static uintptr_t uwp_test_tracked;
static int uwp_test_noticed[UWP_TRACKED_PAGES*4];
static void uwp_test_notice(uint64_t address) {
    const uintptr_t at=(uintptr_t)address&~(uintptr_t)4095;
    if(at<uwp_test_tracked || at>=uwp_test_tracked+UWP_TRACKED_PAGES*PAGE) return;
    read_lock(); host_protect(at,4096,PROT_READ|PROT_WRITE); read_unlock();
    __atomic_store_n(&uwp_test_noticed[(at-uwp_test_tracked)/4096],1,__ATOMIC_RELEASE);
}
static LONG CALLBACK uwp_test_tracker(EXCEPTION_POINTERS *info) {
    const EXCEPTION_RECORD *record=info->ExceptionRecord;
    if(record->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION || record->NumberParameters<2) return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t at=(uintptr_t)record->ExceptionInformation[1];
    if(at<uwp_test_tracked || at>=uwp_test_tracked+UWP_TRACKED_PAGES*PAGE) return EXCEPTION_CONTINUE_SEARCH;
    if(runtime_memory_handle_commit_fault(at,(int)record->ExceptionInformation[0])) return EXCEPTION_CONTINUE_EXECUTION;
    if(record->ExceptionInformation[0]!=1) return EXCEPTION_CONTINUE_SEARCH;
    uwp_test_notice(at);
    return EXCEPTION_CONTINUE_EXECUTION;
}
static void *uwp_swap_test_tracked(void *opaque) {
    UwpSwapCounter *c=opaque; uint32_t seed=c->slot*7919+5,counts[UWP_TRACKED_PAGES*4]={0};
    while(!__atomic_load_n(&uwp_swap_test_stop,__ATOMIC_ACQUIRE) && !c->error) {
        seed=seed*1664525+1013904223;
        const unsigned n=((seed>>8)%(UWP_TRACKED_PAGES*4/8))*8+c->slot;
        const uintptr_t at=uwp_test_tracked+(uint64_t)n*4096;
        __atomic_store_n(&uwp_test_noticed[n],0,__ATOMIC_RELEASE);
        read_lock(); const int bad=host_protect(at,4096,PROT_READ); read_unlock();
        if(bad) { c->error=1; break; }
        for(volatile unsigned wait=(seed>>16)&2047;wait;--wait) {}
        if(*(volatile uint32_t *)(at+128)!=counts[n]) { c->error=2; break; }
        *(volatile uint32_t *)(at+128)=++counts[n];
        const uint64_t until=GetTickCount64()+5000;
        while(!__atomic_load_n(&uwp_test_noticed[n],__ATOMIC_ACQUIRE)) {
            if(GetTickCount64()>until) { c->error=3; break; } // a write the tracking never heard of
            Sleep(0);
        }
        ++c->rounds;
    }
    for(unsigned n=c->slot;n<UWP_TRACKED_PAGES*4 && !c->error;n+=8)
        if(*(volatile uint32_t *)(uwp_test_tracked+(uint64_t)n*4096+128)!=counts[n]) c->error=4;
    return NULL;
}
static int uwp_swap_test_tracked_threads(void) {
    const uint64_t mapped=UINT64_C(256)<<20; /* smaller ones never go to the disk */
    int64_t physical=0; void *mapping=NULL;
    if(direct_allocate(INT64_C(3)<<30,(int64_t)POOL_SIZE,mapped,PAGE,3,&physical) ||
       direct_map(&mapping,mapped,0x33,0,physical,PAGE)) return 1;
    for(uint64_t n=0;n<UWP_TRACKED_PAGES*PAGE;n+=4096) *(volatile uint32_t *)((uintptr_t)mapping+n)=0;
    uwp_test_tracked=(uintptr_t)mapping;
    void *handler=AddVectoredExceptionHandler(1,uwp_test_tracker);
    if(!handler) return 2;
    uwp_slip_told=uwp_test_notice;
    UwpSwapCounter workers[8]; pthread_t threads[8];
    uint64_t forced=0,turns=0;
    const uint64_t slips=uwp_swap_slips,kept=uwp_swap_kept_pages,clean=uwp_swap_clean;
    __atomic_store_n(&uwp_swap_test_stop,0,__ATOMIC_RELEASE);
    for(unsigned i=0;i<8;++i) {
        workers[i]=(UwpSwapCounter){.slot=i};
        if(pthread_create(&threads[i],NULL,uwp_swap_test_tracked,&workers[i])) return 3;
    }
    const uint64_t until=GetTickCount64()+4000;
    for(unsigned n=0;GetTickCount64()<until;++n) {
        // (Written all the time, few would leave the pager's way.)
        forced+=uwp_swap_reclaim(UINT64_C(1)<<18,1); ++turns;
        for(unsigned i=0;i<4;++i) { Sleep(1); uwp_swap_keep_some(16,1); }
        if(n%8==0) uwp_swap_reclaim(UINT64_C(1)<<18,0);
        if(n%16==0) { unsigned looked; uwp_swap_view_write_out(&looked); }
    }
    __atomic_store_n(&uwp_swap_test_stop,1,__ATOMIC_RELEASE);
    int error=0; uint64_t rounds=0;
    for(unsigned i=0;i<8;++i) { if(pthread_join(threads[i],NULL)) error=9; if(workers[i].error) error=10+workers[i].error; rounds+=workers[i].rounds; }
    uwp_slip_told=gow3gpu_guest_wrote;
    RemoveVectoredExceptionHandler(handler);
    uwp_test_tracked=0;
    printf("UWP tracked pages: %" PRIu64 " writes, %" PRIu64 " pages private again, %" PRIu64 " writes in between, %" PRIu64 " left as they came, result %d\n",
           rounds,uwp_swap_kept_pages-kept,uwp_swap_slips-slips,uwp_swap_clean-clean,error);
    printf("UWP tracked pages: %" PRIu64 " turns, %" PRIu64 " KiB out by force, %u frames in use; stayed: %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
           turns,forced>>10,(unsigned)uwp_swap_frame_count,uwp_keep_not[0],uwp_keep_not[1],uwp_keep_not[2],uwp_keep_not[3],uwp_keep_not[4],uwp_keep_not[5]);
    if(!error && (!rounds || uwp_swap_kept_pages==kept)) error=20;
    if(direct_release((uint64_t)physical,mapped)) return 4;
    return error;
}
static int uwp_swap_test_range_threads(void) {
    const uint64_t mapped=UINT64_C(256)<<20; const unsigned pages=192;
    int64_t physical=0; void *mapping=NULL;
    if(direct_allocate(INT64_C(3)<<30,(int64_t)POOL_SIZE,mapped,PAGE,3,&physical) ||
       direct_map(&mapping,mapped,0x33,0,physical,PAGE)) return 1;
    for(uint64_t n=0;n<8*pages*PAGE;n+=4096) *(volatile uint32_t *)((uintptr_t)mapping+n)=0;
    UwpSwapCounter workers[8]; pthread_t threads[8];
    const uint64_t out=uwp_swap_out,until=GetTickCount64()+4000;
    __atomic_store_n(&uwp_swap_test_stop,0,__ATOMIC_RELEASE);
    for(unsigned i=0;i<8;++i) {
        workers[i]=(UwpSwapCounter){.base=(uintptr_t)mapping+i*pages*PAGE,.slot=i,.pages=pages};
        if(pthread_create(&threads[i],NULL,uwp_swap_test_ranges,&workers[i])) return 2;
    }
    for(unsigned n=0;GetTickCount64()<until;++n) {
        unsigned looked; uwp_swap_view_write_out(&looked);
        if(n%2==0) uwp_swap_keep_some(32,1);
        uwp_swap_reclaim(UINT64_C(1)<<20,0);
    }
    __atomic_store_n(&uwp_swap_test_stop,1,__ATOMIC_RELEASE);
    int error=0; uint64_t rounds=0;
    for(unsigned i=0;i<8;++i) { if(pthread_join(threads[i],NULL)) error=9; if(workers[i].error) error=10+workers[i].error; rounds+=workers[i].rounds; }
    printf("UWP swap ranges: %" PRIu64 " rounds, %" PRIu64 " MiB went out, result %d\n",rounds,(uwp_swap_out-out)>>20,error);
    if(!error && (!rounds || uwp_swap_out==out)) error=20;
    if(direct_release((uint64_t)physical,mapped)) return 3;
    return error;
}
static int uwp_swap_selftest(void) {
    const uint64_t mapped_size=UINT64_C(256)<<20,touched_size=UINT64_C(64)<<20;
    int64_t physical=0; void *mapping=NULL,*alias=NULL;
    if(direct_allocate(INT64_C(3)<<30,(int64_t)POOL_SIZE,mapped_size,PAGE,3,&physical) ||
       direct_map(&mapping,mapped_size,0x33,0,physical,PAGE)) return 60;
    volatile uint64_t *data=mapping;
    for(uint64_t i=0;i<touched_size/8;++i) data[i]=uwp_swap_test_word(i);
    runtime_memory_handle_commit_fault_at((uintptr_t)mapping,0,1);
    if(host_protect((uintptr_t)mapping+PAGE+4096,4096,PROT_READ) ||
       host_protect((uintptr_t)mapping+2*PAGE+8192,4096,0)) return 61;
    uint64_t old_limit=uwp_swap_view_limit;
    uwp_swap_view_limit=(UINT64_C(8)<<20)/PAGE;
    Sleep(100);
    uint64_t before=gow3_uwp_app_memory_usage();
    uint64_t out=uwp_swap_reclaim(UINT64_C(48)<<20,1);
    Sleep(100);
    uint64_t after=gow3_uwp_app_memory_usage();
    MEMORY_BASIC_INFORMATION info;
    if(out<(UINT64_C(32)<<20) || !VirtualQuery((unsigned char *)mapping+PAGE,&info,sizeof(info)) || info.State!=MEM_RESERVE) return 62;
    if(uwp_page((uintptr_t)mapping)->kind!=1 || uwp_page((uintptr_t)mapping+2*PAGE)->kind!=1) return 63;
    printf("UWP swap release probe: out=%" PRIu64 " MiB, app before=%" PRIu64 " after=%" PRIu64 " MiB\n",out>>20,before>>20,after>>20);
    if(host_protect((uintptr_t)mapping+2*PAGE+8192,4096,PROT_READ|PROT_WRITE)) return 64;
    for(uint64_t i=0;i<touched_size/8;++i) if(data[i]!=uwp_swap_test_word(i)) return 65;
    if(runtime_file_paged_selftest((unsigned char *)mapping+(UINT64_C(16)<<20),UINT64_C(16)<<20)) return 83;
    for(uint64_t i=(UINT64_C(16)<<20)/8;i<(UINT64_C(32)<<20)/8;++i)
        if(data[i]!=uwp_swap_test_word(i)) return 84;
    /* Late guest-code pins must leave the shared cache, even when their total
     * exceeds its capacity. Otherwise a later scene could exhaust every slot. */
    for(uint64_t n=UINT64_C(16)<<20;n<(UINT64_C(32)<<20);n+=PAGE) {
        uintptr_t address=(uintptr_t)mapping+n;
        if(!runtime_memory_handle_commit_fault_at(address,0,1) || uwp_page(address)->kind!=2 ||
           uwp_physical[(physical+n)/PAGE].frame || *(volatile uint64_t *)address!=uwp_swap_test_word(n/8)) return 85;
    }
    if(uwp_swap_views>uwp_swap_view_limit || !uwp_swap_hash_checks || uwp_swap_hash_errors) return 66;
    UwpSwapReader reader={.address=(uintptr_t)mapping+4*PAGE};
    pthread_t thread;
    if(pthread_create(&thread,NULL,uwp_swap_test_reader,&reader)) return 67;
    for(unsigned n=0;n<48;++n) {
        uwp_swap_reclaim(touched_size,1);
        Sleep(1);
    }
    __atomic_store_n(&reader.stop,1,__ATOMIC_RELEASE);
    if(pthread_join(thread,NULL)||reader.error) return 68;
    uwp_swap_reclaim(touched_size,1);
    /* A big read (an upload) of pages on the disk takes nothing of the window. */
    {
        const uint64_t at=(UINT64_C(40)<<20)+4096,bytes=(UINT64_C(1)<<20)+12;
        uint64_t *copy=malloc(bytes+8);
        if(!copy || !runtime_memory_read_backing((uintptr_t)mapping+at,copy,bytes)) return 86;
        for(uint64_t i=0;i<bytes/8;++i) if(copy[i]!=uwp_swap_test_word(at/8+i)) return 87;
        free(copy);
        if(uwp_physical[(physical+at)/PAGE].frame || !uwp_swap_direct) return 88;
    }
    uintptr_t target=(uintptr_t)mapping+PAGE+8192;
    if(host_protect(target,4096,0)) return 69;
    if(runtime_memory_handle_commit_fault(target,0)) return 70;
    uint64_t replacement=UINT64_C(0x1234abcdef987650);
    if(!runtime_memory_write_backing(target,&replacement,sizeof(replacement))) return 71;
    if(!VirtualQuery((void *)target,&info,sizeof(info))||
       (info.State==MEM_COMMIT && info.Protect!=PAGE_NOACCESS)||uwp_page(target)->protection[2]) return 72;
    if(host_protect(target,4096,PROT_READ|PROT_WRITE)||*(volatile uint64_t *)target!=replacement) return 74;
    if(!VirtualQuery((void *)(target-4096),&info,sizeof(info))||info.Protect!=PAGE_READONLY) return 73;
    if(direct_map(&alias,PAGE,3,0,physical+4*PAGE,PAGE)) return 75;
    if(*(volatile uint64_t *)alias!=uwp_swap_test_word(4*PAGE/8)) return 76;
    *(volatile uint64_t *)alias=replacement;
    if(data[4*PAGE/8]!=replacement) return 77;
    if(direct_unmap(mapping,mapped_size)) return 78;
    mapping=NULL;
    if(direct_map(&mapping,mapped_size,0x33,0,physical,PAGE)) return 79;
    if(*(volatile uint64_t *)((uintptr_t)mapping+PAGE+8192)!=replacement ||
       *(volatile uint64_t *)((uintptr_t)mapping+4*PAGE)!=replacement) return 80;
    if(direct_release((uint64_t)physical,mapped_size)) return 81;
    const int counted=uwp_swap_test_counters();
    if(counted) { printf("STOP: swap counters %d\n",counted); return 89; }
    const int hidden=uwp_swap_test_hidden_threads();
    if(hidden) return 100+hidden;
    const int tracked=uwp_swap_test_tracked_threads();
    if(tracked) { printf("STOP: swap tracked %d\n",tracked); return 91; }
    const int ranged=uwp_swap_test_range_threads();
    if(ranged) { printf("STOP: swap ranges %d\n",ranged); return 90; }
    if(uwp_swap_views || uwp_swap_disk_pages || uwp_swap_frame_count) return 82;
    uwp_swap_view_limit=old_limit;
    // The reserve of pages that just left: used all along, never wrong, and gone when memory is asked for.
    uwp_pool_report();
    const uint64_t pooled=uwp_pool_bytes,really=uwp_app_really_free();
    if(!uwp_pool_hits || uwp_pool_bad || !pooled) { printf("STOP: page reserve\n"); return 92; }
    runtime_memory_need(really+pooled);
    if(uwp_pool_bytes || uwp_app_really_free()+(UINT64_C(16)<<20)<really+pooled) { printf("STOP: page reserve kept %" PRIu64 " MiB\n",uwp_pool_bytes>>20); return 93; }
    puts("PASS: pages that just left come back from memory, which is given back when it is needed");
    puts("PASS: disk eviction releases private commit and restores all 64 MiB byte patterns");
    puts("PASS: bounded mapped window, checksummed page-in, concurrent readers during eviction");
    puts("PASS: guest file I/O spans a paged range larger than the resident window");
    puts("PASS: late guest-code pins exceed the shared cache without occupying its slots");
    puts("PASS: pages written ahead lose no write of eight threads");
    puts("PASS: read-only pages become private again and no write to them goes unnoticed");
    puts("PASS: ranges written and read while protections change and pages come and go");
    puts("PASS: guest-code pins, GPU no-access protections, protected writes, remaps and aliases survive swap");
    return 0;
}
