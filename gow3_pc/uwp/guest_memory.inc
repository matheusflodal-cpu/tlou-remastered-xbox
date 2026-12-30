/* From Cosmo/gow3_xbox, xbox/platform/guest_memory.inc (Devran Cosmo Uenal, GPL-2.0), adapted: the guest
 * range stays one placeholder that pages are split out of, a touch commits its surroundings (thread
 * stacks), reads that bypass page protections, no pinning (this port protects the guest's red zones).
 *
 * Why private pages: an Xbox gives an app about 700 MiB of section (shared) memory, whatever backs it,
 * and over 4 GiB of private memory (measured on a Series S, 27 Dec 2026).
 *
 * UWP host mappings. Physical pages are backed only when touched. Single mappings
 * use private memory; a live physical alias promotes that page to a small section.
 * Unmapped direct-page contents survive in a bounded-to-touched-pages snapshot. */
typedef struct { uintptr_t owner; unsigned char *saved; HANDLE section; unsigned references,frame,evicted,version; uint64_t hash,stored; unsigned char pinned,disk,hash_valid,returns,busy,direct,waiters,ahead,home; unsigned short used,gone; } UwpPhysical;
typedef struct { uintptr_t address; uint64_t physical; int mapped, kind, pageable, split, committed, isolated, placed, copied; unsigned view_mask; int protection[4]; } UwpPage;
static UwpPhysical *uwp_physical;
static uint64_t uwp_hidden_reads,uwp_alone_reads[3],uwp_alone_writes[3]; /* alone: window or disk, private, section */
/* The second (the pager's clock) a private page was last seen in use: what leaves for the disk first. The
 * game's own reads and writes of a page that is there go unseen. */
static unsigned short uwp_now;
static void uwp_used(const UwpPhysical *physical) {
    const unsigned short now=__atomic_load_n(&uwp_now,__ATOMIC_RELAXED);
    unsigned short *used=(unsigned short *)&physical->used;
    if(__atomic_load_n(used,__ATOMIC_RELAXED)!=now) __atomic_store_n(used,now,__ATOMIC_RELAXED);
}
static UwpPage *uwp_pages;
static size_t uwp_count,uwp_capacity;
static SRWLOCK uwp_commit_lock=SRWLOCK_INIT;
/* One lock for all of the game's memory: how long threads wait for it and how long it is held alone
 * (uwp_swap_report). Taken at once, it costs a try and the clock. */
enum { UWP_FOR_OTHER, UWP_FOR_FAULT, UWP_FOR_PROTECT, UWP_FOR_READ, UWP_FOR_WRITE, UWP_FOR_PAGER, UWP_REASONS };
static uint64_t uwp_lock_waits[2],uwp_lock_wait_ticks[2],uwp_lock_wait_max[2],uwp_lock_from;
static uint64_t uwp_lock_takes[UWP_REASONS],uwp_lock_held[UWP_REASONS],uwp_lock_held_max[UWP_REASONS];
static int uwp_lock_why;
static uint64_t uwp_ticks(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (uint64_t)t.QuadPart; }
static void uwp_lock_held_for(void) {
    const uint64_t held=uwp_ticks()-uwp_lock_from;
    uwp_lock_held[uwp_lock_why]+=held;
    if(held>uwp_lock_held_max[uwp_lock_why]) uwp_lock_held_max[uwp_lock_why]=held;
}
static __thread uint64_t uwp_thread_lock_ticks,uwp_thread_disk_ticks; /* this thread's (runtime_memory_thread_waits) */
static __thread int uwp_thread_draws; /* the draw recording thread: what it waits for stays longer */
static void uwp_lock_waited(int shared,uint64_t start) {
    const uint64_t ticks=uwp_ticks()-start;
    uwp_thread_lock_ticks+=ticks;
    __atomic_fetch_add(&uwp_lock_wait_ticks[shared],ticks,__ATOMIC_RELAXED);
    __atomic_fetch_add(&uwp_lock_waits[shared],1,__ATOMIC_RELAXED);
    uint64_t max=__atomic_load_n(&uwp_lock_wait_max[shared],__ATOMIC_RELAXED);
    while(ticks>max && !__atomic_compare_exchange_n(&uwp_lock_wait_max[shared],&max,ticks,1,__ATOMIC_RELAXED,__ATOMIC_RELAXED)) {}
}
static void uwp_lock_for(int why) {
    if(!TryAcquireSRWLockExclusive(&uwp_commit_lock)) {
        const uint64_t start=uwp_ticks();
        AcquireSRWLockExclusive(&uwp_commit_lock);
        uwp_lock_waited(0,start);
    }
    uwp_lock_why=why;
    ++uwp_lock_takes[why];
    uwp_lock_from=uwp_ticks();
}
static void uwp_lock(void) { uwp_lock_for(UWP_FOR_OTHER); }
static void uwp_unlock(void) { uwp_lock_held_for(); ReleaseSRWLockExclusive(&uwp_commit_lock); }
static void uwp_lock_shared(void) {
    if(TryAcquireSRWLockShared(&uwp_commit_lock)) return;
    const uint64_t start=uwp_ticks();
    AcquireSRWLockShared(&uwp_commit_lock);
    uwp_lock_waited(1,start);
}
static void uwp_unlock_shared(void) { ReleaseSRWLockShared(&uwp_commit_lock); }
/* The common changes with the lock shared and one of these per page, and the disk without it: a frame of the
 * game changes the protection of thousands of pages, and every thread waited for each other's system calls
 * (45 ms of a slow frame, seven times those of a quick one for the same number of changes).
 * GOW3_MEMORY_LOCK=0: all of it alone, as before. */
static SRWLOCK uwp_write_windows[256];
static SRWLOCK *uwp_window(uintptr_t address) { const uintptr_t n=address/PAGE; return &uwp_write_windows[(n^(n>>8))%256]; }
static int uwp_lock_parts(void) {
    static int on=-1;
    if(on<0) { const char *env=getenv("GOW3_MEMORY_LOCK"); on=!(env && *env=='0'); }
    return on;
}
static uint64_t uwp_faults,uwp_aliases,uwp_snapshots,uwp_moves;
static void uwp_fail(const char *what,uintptr_t address);
static UwpPage *uwp_page(uintptr_t address);
static int uwp_promote(UwpPhysical *physical,uint64_t offset);
static DWORD win_prot(int prot) {
    if(prot&PROT_EXEC) return PAGE_EXECUTE_READ;
    if(prot&PROT_WRITE) return PAGE_READWRITE;
    return (prot&PROT_READ) ? PAGE_READONLY : PAGE_NOACCESS;
}
/* A page back from the window for good (uwp_swap_keep) is the private copy of a copy-on-write view: it is
 * made writable and given back in that view's terms. Otherwise it is like any other private page. */
static DWORD uwp_page_prot(const UwpPage *page,int prot) {
    const DWORD p=win_prot(prot);
    return page->copied && p==PAGE_READWRITE ? PAGE_WRITECOPY : p;
}
static int uwp_same_prot(DWORD is,DWORD wanted) {
    return is==wanted || (is==PAGE_WRITECOPY && wanted==PAGE_READWRITE) || (is==PAGE_READWRITE && wanted==PAGE_WRITECOPY);
}
static BOOL uwp_private_release(UwpPage *page) {
    if(!page->copied) return VirtualFree((void *)page->address,PAGE,MEM_RELEASE|MEM_PRESERVE_PLACEHOLDER);
    page->copied=0;
    return UnmapViewOfFile2(GetCurrentProcess(),(void *)page->address,MEM_PRESERVE_PLACEHOLDER);
}
/* The end of the free addresses that start at USER_MIN (USER_MAX when nothing is in the way). */
uintptr_t runtime_memory_free_end(void) {
    for (uintptr_t at=USER_MIN; at<USER_MAX;) {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery((void *)at,&m,sizeof(m))) return at;
        if (m.State!=MEM_FREE) return at & ~(uintptr_t)0xffff;
        uintptr_t next=(uintptr_t)m.BaseAddress+m.RegionSize;
        if (next<=at) return at;
        at=next;
    }
    return USER_MAX;
}
static void uwp_apply_protection(UwpPage *page) {
    for(unsigned i=0;i<4;++i) {
        DWORD old;
        if(!VirtualProtect((void *)(page->address+i*4096),4096,uwp_page_prot(page,page->protection[i]),&old)) uwp_fail("page protection",page->address+i*4096);
    }
}
void uwp_log_flush(void); /* uwp_entry.c */
static void uwp_fail(const char *what,uintptr_t address) {
    fprintf(stderr,"STOP: UWP %s at %p, error %lu\n",what,(void *)address,GetLastError());
    fflush(stderr); uwp_log_flush(); TerminateProcess(GetCurrentProcess(),21); abort();
}
#define UWP_READ_RUN 16 /* pages */
#include "guest_swap.inc"
static size_t uwp_index(uintptr_t address) {
    size_t lo=0,hi=uwp_count;
    while(lo<hi) { size_t mid=(lo+hi)/2; if(uwp_pages[mid].address<address) lo=mid+1; else hi=mid; }
    return lo;
}
static UwpPage *uwp_page(uintptr_t address) {
    size_t i=uwp_index(address&~(uintptr_t)(PAGE-1));
    return i<uwp_count && uwp_pages[i].address==(address&~(uintptr_t)(PAGE-1)) ? &uwp_pages[i] : NULL;
}
void runtime_memory_reserve(void) {
    if(uwp_physical) return;
    uwp_physical=calloc((POOL_SIZE+FLEX_SPAN)/PAGE,sizeof(*uwp_physical));
    if(!uwp_physical) uwp_fail("physical page bookkeeping",0);
    user_max=runtime_memory_free_end();
    if (user_max-USER_MIN<UINT64_C(64)<<30) {
        fprintf(stderr,"STOP: the PS4 address range is only free up to %p; start the app again\n",(void *)user_max);
        exit(21);
    }
    if(!VirtualAlloc2(NULL,(void *)USER_MIN,user_max-USER_MIN,MEM_RESERVE|MEM_RESERVE_PLACEHOLDER,PAGE_NOACCESS,NULL,0))
        uwp_fail("reserving the PS4 address range",USER_MIN);
    printf("Memory: guest addresses %p to %p, private pages committed when touched\n",(void *)USER_MIN,(void *)user_max);
}
static int pool(void) { runtime_memory_reserve(); return 0; }
// Unused guest windows stay one placeholder per reserved run; a 16 KiB page gets its own region
// only when it is first used. Every host region costs time when the process is torn down: with a
// region per reserved page, closing the game kept its window or last frame on screen for minutes.
static int uwp_reserve(uintptr_t address,uint64_t size) {
    if(address<USER_MIN || size>user_max-address) return -1;
    uintptr_t end=align_up(address+size,65536);
    for(uintptr_t at=address&~(uintptr_t)65535;at<end;) {
        if(uwp_page(at)) { at+=65536; continue; }
        uintptr_t run=at;
        while(run<end && !uwp_page(run)) run+=65536;
        size_t count=(run-at)/PAGE;
        if(uwp_count+count>uwp_capacity) {
            size_t capacity=uwp_capacity ? uwp_capacity : 256;
            while(capacity<uwp_count+count) capacity*=2;
            UwpPage *next=realloc(uwp_pages,capacity*sizeof(*next));
            if(!next) uwp_fail("virtual page bookkeeping",at);
            uwp_pages=next; uwp_capacity=capacity;
        }
        size_t i=uwp_index(at);
        memmove(uwp_pages+i+count,uwp_pages+i,(uwp_count-i)*sizeof(*uwp_pages));
        for(size_t n=0;n<count;++n) uwp_pages[i+n]=(UwpPage){.address=at+n*PAGE};
        uwp_count+=count;
        at=run;
    }
    return 0;
}
// Splits this page out of a larger unused placeholder, so it can be replaced on its own.
static void uwp_isolate(UwpPage *page) {
    if(page->isolated) return;
    MEMORY_BASIC_INFORMATION info;
    if(!VirtualQuery((void *)page->address,&info,sizeof(info)) || info.State!=MEM_RESERVE) uwp_fail("placeholder query",page->address);
    uintptr_t base=(uintptr_t)info.AllocationBase,end=page->address+info.RegionSize;
    if(base<page->address && !VirtualFree((void *)base,page->address-base,MEM_RELEASE|MEM_PRESERVE_PLACEHOLDER))
        uwp_fail("splitting placeholder",page->address);
    if(end>page->address+PAGE && !VirtualFree((void *)page->address,PAGE,MEM_RELEASE|MEM_PRESERVE_PLACEHOLDER))
        uwp_fail("splitting placeholder",page->address);
    page->isolated=1;
}
static int uwp_commit(UwpPage *page) {
    if(page->kind==4||page->kind==3) return uwp_swap_page_in(page);
    if(page->kind!=1) return 0;
    if(page->committed) return 0;
    if(!page->placed) {
        uwp_isolate(page);
        if(!VirtualAlloc2(NULL,(void *)page->address,PAGE,MEM_RESERVE|MEM_REPLACE_PLACEHOLDER,PAGE_NOACCESS,NULL,0)) uwp_fail("private page reservation",page->address);
        page->placed=1;
    }
    for(unsigned attempt=0;!VirtualAlloc((void *)page->address,PAGE,MEM_COMMIT,PAGE_READWRITE);++attempt)
        if(attempt==7 || !uwp_swap_page_out_locked(UINT64_C(16)<<20,page,1)) uwp_fail("commit-on-touch",page->address);
    page->committed=1;
    UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
    uwp_used(physical);
    if(physical->saved) { memcpy((void *)page->address,physical->saved,PAGE); free(physical->saved); physical->saved=NULL; ++uwp_moves; }
    uwp_apply_protection(page);
    ++uwp_faults;
    return 1;
}
/* The kernel writes an exception's record on the stack of the thread that faulted, so a stack must never
 * grow into an untouched page: the process would end without a word. The game keeps the stacks of its
 * fibers in its heaps. A touch therefore commits the 64 KiB around it and the 512 KiB below. */
static void uwp_commit_around(uintptr_t address) {
    const uint64_t below=UINT64_C(512)<<10;
    uintptr_t start=(address&~(uintptr_t)65535), end=start+65536;
    start=start-USER_MIN>below ? start-below : USER_MIN;
    for(size_t i=uwp_index(start);i<uwp_count && uwp_pages[i].address<end;++i) {
        UwpPage *page=&uwp_pages[i];
        if(page->mapped && page->kind==1 && !page->committed) uwp_commit(page);
    }
}
/* Most faults are writes the GPU's tracking waits for: nothing to do here, and no need for the lock alone.
 * The page's window lock: a change of protection under way is over, both on the page and in the books. */
static int uwp_fault_is_not_ours(uintptr_t address,int access,int guest_code) {
    int not_ours=0;
    uwp_lock_shared();
    const UwpPage *page=uwp_page(address);
    if(!page || !page->mapped || (page->kind!=1&&page->kind!=3&&page->kind!=4)) not_ours=1;
    else {
        const UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        if(!physical->busy && (!guest_code || physical->pinned)) {
            SRWLOCK *window=uwp_window(address);
            AcquireSRWLockShared(window);
            const int wanted=page->protection[(address-page->address)/4096];
            ReleaseSRWLockShared(window);
            not_ours=!(access==1 ? (wanted&PROT_WRITE) : access==8 ? (wanted&PROT_EXEC) : (wanted&(PROT_READ|PROT_WRITE|PROT_EXEC)));
        }
    }
    uwp_unlock_shared();
    return not_ours;
}
int runtime_memory_handle_commit_fault_at(uintptr_t address,int access,int guest_code) {
    read_lock();
    if(uwp_lock_parts() && uwp_fault_is_not_ours(address,access,guest_code)) { read_unlock(); return 0; }
    uwp_lock_for(UWP_FOR_FAULT);
    UwpPage *page=uwp_page(address);
    int handled=0;
    if(page && page->mapped && (page->kind==1||page->kind==3||page->kind==4)) {
        if(page->kind!=1) uwp_swap_wait(&uwp_physical[page->physical/PAGE],guest_code);
        if(guest_code) uwp_physical[page->physical/PAGE].pinned=1;
        uwp_used(&uwp_physical[page->physical/PAGE]);
        if(page->kind!=1 || access==1) uwp_swap_touched(&uwp_physical[page->physical/PAGE]);
        unsigned index=(unsigned)((address-page->address)/4096);
        int wanted=page->protection[index];
        int permitted=access==1 ? (wanted&PROT_WRITE) : access==8 ? (wanted&PROT_EXEC) : (wanted&(PROT_READ|PROT_WRITE|PROT_EXEC));
        if(permitted) {
            if(guest_code && (page->kind==3||page->kind==4)) {
                if(uwp_promote(&uwp_physical[page->physical/PAGE],page->physical))
                    uwp_fail("pinned page promotion",page->address);
                handled=1;
            } else if((handled=uwp_commit(page))) uwp_commit_around(address);
            // The lock was free while the page came in: its protection may be another by now.
            wanted=page->protection[index];
            if(!handled && (wanted&(PROT_EXEC|PROT_WRITE))==(PROT_EXEC|PROT_WRITE)) {
                MEMORY_BASIC_INFORMATION info; DWORD old;
                uintptr_t subpage=address&~(uintptr_t)4095;
                if(VirtualQuery((void *)subpage,&info,sizeof(info)) &&
                   ((access==1 && info.Protect==PAGE_EXECUTE_READ)||(access==8 && info.Protect==PAGE_READWRITE))) {
                    handled=VirtualProtect((void *)subpage,4096,access==8 ? PAGE_EXECUTE_READ : PAGE_READWRITE,&old);
                    if(handled && access==8) FlushInstructionCache(GetCurrentProcess(),(void *)subpage,4096);
                }
            } else if(!handled) {
                MEMORY_BASIC_INFORMATION info; DWORD old;
                uintptr_t subpage=address&~(uintptr_t)4095;
                if(VirtualQuery((void *)subpage,&info,sizeof(info))&&info.State==MEM_COMMIT) {
                    if(!uwp_same_prot(info.Protect,win_prot(wanted))) handled=VirtualProtect((void *)subpage,4096,uwp_page_prot(page,wanted),&old);
                    // Another thread's fault brought it in between this one and the lock: try the access again.
                    else handled=access==1 ? (wanted&PROT_WRITE)!=0 : access==0 && (wanted&(PROT_READ|PROT_WRITE));
                }
            }
        }
    }
    uwp_unlock();
    read_unlock();
    return handled;
}
int runtime_memory_handle_commit_fault(uintptr_t address,int access) {
    return runtime_memory_handle_commit_fault_at(address,access,0);
}
static int uwp_detach(UwpPage *page,int preserve) {
    if(!page->mapped) return 0;
    UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
    if(page->kind==1) {
        MEMORY_BASIC_INFORMATION info; DWORD old;
        if(preserve && page->physical<POOL_SIZE && VirtualQuery((void *)page->address,&info,sizeof(info)) && info.State==MEM_COMMIT) {
            unsigned char *saved=malloc(PAGE);
            if(!saved) uwp_fail("direct-page snapshot",page->address);
            if(!VirtualProtect((void *)page->address,PAGE,PAGE_READONLY,&old)) uwp_fail("snapshot protection",page->address);
            memcpy(saved,(void *)page->address,PAGE);
            free(physical->saved); physical->saved=saved; ++uwp_snapshots;
        }
        if(page->placed && !uwp_private_release(page)) uwp_fail("private page release",page->address);
        page->placed=0;
    } else if(page->kind==3||page->kind==4) {
        physical->hash_valid=0;
        uwp_swap_unmap_view(page);
    } else if(page->kind==2) {
        if(!UnmapViewOfFile2(GetCurrentProcess(),(void *)page->address,MEM_PRESERVE_PLACEHOLDER)) uwp_fail("alias page unmap",page->address);
    }
    if(physical->owner==page->address) {
        physical->owner=0;
        // With only this mapping left there cannot be a replacement owner.
        // Searching every virtual page for every released page makes large
        // unmaps quadratic and blocks file reads behind the region-table lock.
        if(physical->references>1)
            for(size_t i=0;i<uwp_count;++i) if(uwp_pages[i].mapped && &uwp_pages[i]!=page && uwp_pages[i].physical==page->physical) { physical->owner=uwp_pages[i].address; break; }
    }
    if(physical->references) --physical->references;
    page->mapped=page->kind=page->committed=0;
    memset(page->protection,0,sizeof(page->protection));
    return 0;
}
static int uwp_promote(UwpPhysical *physical,uint64_t offset) {
    if(physical->section) return 0;
    HANDLE section=CreateFileMapping2(INVALID_HANDLE_VALUE,NULL,0,PAGE_READWRITE,SEC_COMMIT,PAGE,NULL,NULL,0);
    if(!section) { fprintf(stderr,"UWP memory: physical alias section failed, error %lu\n",GetLastError()); return -1; }
    void *alias=MapViewOfFile3(section,GetCurrentProcess(),NULL,0,PAGE,0,PAGE_READWRITE,NULL,0);
    if(!alias) { CloseHandle(section); return -1; }
    UwpPage *owner=uwp_page(physical->owner);
    DWORD old;
    if(owner) {
        if(owner->kind==3||owner->kind==4) {
            uwp_swap_unmap_view(owner);
            if(!uwp_swap_transfer(owner->physical,alias,0)) uwp_fail("promoted page read",owner->address);
            if(physical->hash_valid) {
                ++uwp_swap_hash_checks;
                if(uwp_swap_hash(alias)!=physical->hash) {
                    ++uwp_swap_hash_errors;
                    uwp_fail("promoted page integrity",owner->address);
                }
            }
        } else {
            uwp_commit(owner);
            if(!VirtualProtect((void *)owner->address,PAGE,PAGE_READONLY,&old)) uwp_fail("alias promotion read",owner->address);
            memcpy(alias,(void *)owner->address,PAGE);
            if(!uwp_private_release(owner)) uwp_fail("alias promotion release",owner->address);
            owner->placed=0;
        }
        uwp_swap_coalesce(owner);
        if(!MapViewOfFile3(section,GetCurrentProcess(),(void *)owner->address,0,PAGE,MEM_REPLACE_PLACEHOLDER,PAGE_READWRITE,NULL,0)) uwp_fail("canonical alias map",owner->address);
        uwp_apply_protection(owner);
        owner->kind=2;
        owner->committed=0;
    }
    UnmapViewOfFile(alias);
    physical->section=section;
    if(physical->disk) { physical->disk=0; --uwp_swap_disk_pages; }
    physical->hash_valid=0;
    (void)offset; ++uwp_aliases;
    return 0;
}
static int host_map(uintptr_t address,uint64_t size,int prot,int reserved,uint64_t offset) {
    if(uwp_reserve(address,size)) return -1;
    int pageable=0;
    if(size>=(UINT64_C(256)<<20) && offset<POOL_SIZE && !(prot&PROT_EXEC))
        for(unsigned i=0;i<LIMIT;++i)
            /* 1: the block the CPU rarely reads (type 3) goes to the disk first; 2: the game's own
             * heap, only when nothing of the first is left. */
            if(blocks[i].used && blocks[i].start<=offset && offset-blocks[i].start<blocks[i].size) { pageable=blocks[i].type==3 ? 1 : 2; break; }
    for(uint64_t n=0;n<size;n+=PAGE) {
        UwpPage *page=uwp_page(address+n);
        if(page->mapped) uwp_detach(page,1);
        if(reserved) continue;
        UwpPhysical *physical=&uwp_physical[(offset+n)/PAGE];
        if(physical->references && uwp_promote(physical,offset+n)) uwp_fail("alias section resource limit",page->address);
        if(physical->section || !physical->disk) uwp_swap_coalesce(page);
        if(physical->section || physical->disk) uwp_isolate(page);
        if(physical->section) {
            if(!MapViewOfFile3(physical->section,GetCurrentProcess(),(void *)page->address,0,PAGE,MEM_REPLACE_PLACEHOLDER,PAGE_READWRITE,NULL,0)) uwp_fail("physical alias map",page->address);
            page->kind=2;
        } else if(physical->disk) {
            page->kind=4;
            uwp_swap_split(page);
        } else {
            page->kind=1;
        }
        page->mapped=1; page->physical=offset+n; page->pageable=pageable; page->committed=0;
        for(unsigned i=0;i<4;++i) page->protection[i]=prot;
        if(page->kind==2) uwp_apply_protection(page);
        if(!physical->owner) physical->owner=page->address;
        ++physical->references;
    }
    return 0;
}
static int host_unmap(uintptr_t address,uint64_t size) {
    for(uintptr_t at=address;at<address+size;at+=PAGE) { UwpPage *page=uwp_page(at); if(page) uwp_detach(page,1); }
    return 0;
}
// The 4 KiB pages of one 16 KiB page are one host region (committed or mapped as a whole), so they
// take one query and one protection change: the GPU's page tracking unprotects 256 KiB windows here
// under the commit lock, and page by page the Series X kept guest threads waiting on that lock for
// hundreds of milliseconds per stall (toggle bit 62: page by page, as before).
/* A private or section page must stay readable, since others may be reading it with the lock shared too; one
 * of the window is read through the alias. */
static int uwp_protect_fits(const UwpPage *page,int prot) {
    if(uwp_physical[page->physical/PAGE].busy) return 0;
    return page->kind==3 || page->kind==4 || ((page->kind==1||page->kind==2) && (prot&PROT_READ));
}
/* With the lock shared, up to the first page that needs it alone: its address. The tracked value is written
 * after the page allows it. */
static uintptr_t uwp_protect_shared(uintptr_t at,uintptr_t last,int prot,int *result) {
    uwp_lock_shared();
    size_t i=uwp_index(at&~(uintptr_t)(PAGE-1));
    while(at<last) {
        const uintptr_t base=at&~(uintptr_t)(PAGE-1), end=base+PAGE<last ? base+PAGE : last;
        while(i<uwp_count && uwp_pages[i].address<base) ++i;
        if(i==uwp_count) { at=last; break; }
        UwpPage *page=&uwp_pages[i];
        if(page->address!=base || !page->mapped) { at=end; continue; }
        if(!uwp_protect_fits(page,prot)) break;
        uwp_used(&uwp_physical[page->physical/PAGE]);
        SRWLOCK *window=uwp_window(base);
        DWORD old;
        AcquireSRWLockExclusive(window);
        if(page->kind==3 || page->kind==4) {
            // Each 4 KiB is a view of its own. One mapped read-only must be mapped again to be writable: alone.
            for(;at<end;at+=4096) {
                const unsigned index=(unsigned)((at-base)/4096);
                if((page->view_mask&(1u<<index)) && !VirtualProtect((void *)at,4096,win_prot(prot),&old)) break;
                __atomic_store_n(&page->protection[index],prot,__ATOMIC_RELEASE);
            }
            ReleaseSRWLockExclusive(window);
            if(at<end) break;
            continue;
        }
        if((page->kind==2 || page->committed) && !VirtualProtect((void *)at,end-at,uwp_page_prot(page,prot),&old)) *result=-1;
        else for(uintptr_t sub=at;sub<end;sub+=4096) __atomic_store_n(&page->protection[(sub-base)/4096],prot,__ATOMIC_RELEASE);
        ReleaseSRWLockExclusive(window);
        if(*result) break;
        at=end;
    }
    uwp_unlock_shared();
    return at;
}
/* With the lock alone; back at the first page that does not need that, if `share` (after a view that was
 * mapped again, the next page's probably has to be too). */
static uintptr_t uwp_protect_alone(uintptr_t at,uintptr_t last,int prot,int share,int *result) {
    uwp_lock_for(UWP_FOR_PROTECT);
    for(int stay=1;at<last;) {
        UwpPage *page=uwp_page(at); if(!page||!page->mapped) { at+=4096; continue; }
        if(share && !stay && at==page->address && uwp_protect_fits(page,prot)) break;
        if(page->kind==3||page->kind==4) {
            int remapped=0;
            if(!uwp_swap_protect(page,(unsigned)((at-page->address)/4096),prot,&remapped)) { *result=-1; break; }
            stay=(at==page->address ? 0 : stay)|remapped;
            at+=4096; continue;
        }
        stay=0;
        if(prot&PROT_WRITE) uwp_swap_touched(&uwp_physical[page->physical/PAGE]);
        uintptr_t end=page->address+PAGE<last ? page->address+PAGE : last;
        MEMORY_BASIC_INFORMATION info; DWORD old;
        if(!VirtualQuery((void *)at,&info,sizeof(info))) { *result=-1;break; }
        if(info.State==MEM_COMMIT && !VirtualProtect((void *)at,end-at,uwp_page_prot(page,prot),&old)) { *result=-1;break; }
        for(uintptr_t sub=at;sub<end;sub+=4096) page->protection[(sub-page->address)/4096]=prot;
        at=end;
    }
    uwp_unlock();
    return at;
}
static int host_protect(uintptr_t address,uint64_t size,int prot) {
    int result=0;
    const int share=uwp_lock_parts() && !(prot&PROT_EXEC);
    const uintptr_t last=(address+size+4095)&~(uintptr_t)4095;
    for(uintptr_t at=address&~(uintptr_t)4095;at<last && !result;) {
        if(share) at=uwp_protect_shared(at,last,prot,&result);
        if(at<last && !result) at=uwp_protect_alone(at,last,prot,share,&result);
    }
    return result;
}
static void host_discard(uint64_t offset,uint64_t size) {
    if(!uwp_physical) return;
    for(uint64_t at=offset;at<offset+size;at+=PAGE) {
        UwpPhysical *physical=&uwp_physical[at/PAGE];
        free(physical->saved); physical->saved=NULL;
        if(physical->section) { CloseHandle(physical->section); physical->section=NULL; }
        physical->owner=0; physical->references=0;
        if(physical->disk) { physical->disk=0; --uwp_swap_disk_pages; }
        physical->pinned=physical->hash_valid=physical->returns=physical->direct=0; physical->evicted=0;
    }
}
/* Reads guest memory whatever its page protections (a page a GPU readback holds); untouched pages are zero. */
/* The common case, many threads at once: committed pages the host may read, or paged ones whose frame is
 * in memory. Bigger reads (the GPU's uploads) of pages only on the disk come straight from it: they left
 * the window to pages the game itself uses. Returns the bytes copied, one read of the file at a time; the
 * rest needs changes and the lock alone. */
static unsigned char *uwp_read_bounce(void) {
    static __thread unsigned char *buffer;
    if(!buffer && (buffer=malloc(UWP_READ_RUN*PAGE))) memset(buffer,1,UWP_READ_RUN*PAGE); // the kernel wants it touched
    return buffer;
}
static uint64_t uwp_backing_read_shared(uintptr_t address,unsigned char *dest,uint64_t size) {
    uint64_t done=0;
    uwp_lock_shared();
    while(done<size) {
        const uintptr_t at=address+done;
        const UwpPage *page=uwp_page(at);
        if(!page||!page->mapped) break;
        const uint64_t offset=at-page->address;
        uint64_t n=PAGE-offset; if(n>size-done) n=size-done;
        const UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        if(physical->disk && !physical->section) {
            if(!physical->frame) {
                // A page whose small ranges are read again and again (streamed every frame) belongs in the window.
                if(size<4096 || done || physical->busy==UWP_LOADING || (size<=PAGE && __atomic_load_n(&physical->direct,__ATOMIC_RELAXED)>=(uwp_thread_draws ? 1 : 2))) break;
                unsigned char *bounce=uwp_read_bounce();
                if(!bounce) break;
                uint64_t pages=1;
                while(pages<UWP_READ_RUN && pages*PAGE-offset<size) {
                    const UwpPage *next=uwp_page(page->address+pages*PAGE);
                    if(!next||!next->mapped||next->physical!=page->physical+pages*PAGE) break;
                    const UwpPhysical *q=&uwp_physical[next->physical/PAGE];
                    if(!q->disk||q->section||q->frame||q->busy) break;
                    ++pages;
                }
                const uint64_t first=page->physical;
                if(uwp_lock_parts()) {
                    // Not with the lock: who wants it alone waits for its readers, and all others behind him.
                    // The caller's hold on the region table keeps the pages; one used meanwhile is read again.
                    unsigned seen[UWP_READ_RUN]; uint64_t bytes[UWP_READ_RUN];
                    for(uint64_t i=0;i<pages;++i) { seen[i]=uwp_physical[first/PAGE+i].version; bytes[i]=uwp_physical[first/PAGE+i].stored; }
                    uwp_unlock_shared();
                    // Pages that left a moment ago are still in memory (guest_pool.inc): all of them, or the file.
                    uint64_t here=0;
                    while(here<pages && uwp_pool_has(first/PAGE+here,bytes[here])) ++here;
                    int good=here==pages;
                    for(uint64_t i=0;good && i<pages;++i) good=uwp_pool_load(first/PAGE+i,bytes[i],bounce+i*PAGE);
                    if(!good) good=uwp_swap_read(first,bounce,pages*PAGE);
                    uwp_lock_shared();
                    for(uint64_t i=0;i<pages;++i) {
                        const UwpPhysical *q=&uwp_physical[first/PAGE+i];
                        if(!q->disk||q->section||q->frame||q->busy||q->version!=seen[i]) good=0;
                    }
                    if(!good) break;
                } else if(!uwp_swap_read(first,bounce,pages*PAGE)) break;
                n=pages*PAGE-offset; if(n>size) n=size;
                memcpy(dest,bounce+offset,n);
                done=n;
                __atomic_fetch_add(&uwp_swap_direct,n,__ATOMIC_RELAXED);
                if(size<=PAGE) __atomic_fetch_add((unsigned char *)&physical->direct,1,__ATOMIC_RELAXED);
                break;
            }
            uwp_swap_ahead_hit(&uwp_physical[page->physical/PAGE]);
            memcpy(dest+done,uwp_swap_alias+(physical->frame-1)*PAGE+offset,n);
        } else if(page->kind==1 && !page->committed) {
            if(physical->saved) memcpy(dest+done,physical->saved+offset,n); else memset(dest+done,0,n);
        } else {
            int hidden=0;
            for(uint64_t i=offset/4096;i<=(offset+n-1)/4096;++i) hidden|=!page->protection[i];
            uwp_used(physical);
            if(!hidden) memcpy(dest+done,(const void *)at,n);
            else {
                // Behind the protections, which the GPU's tracking took away: page by page under its window
                // lock, as all who change protections with the lock shared. It was held alone for each one
                // (266,000 times in nine minutes), and all others waited.
                if(!uwp_lock_parts()) break;
                SRWLOCK *window=uwp_window(page->address);
                AcquireSRWLockExclusive(window);
                for(uint64_t copied=0;copied<n;) {
                    const uintptr_t from=at+copied,subpage=from&~(uintptr_t)4095;
                    uint64_t bytes=4096-(from-subpage); if(bytes>n-copied) bytes=n-copied;
                    const int covered=!page->protection[(subpage-page->address)/4096]; DWORD old,ignored;
                    if(covered && !VirtualProtect((void *)subpage,4096,PAGE_READONLY,&old)) uwp_fail("host read protection",subpage);
                    memcpy(dest+done+copied,(const void *)from,bytes);
                    if(covered && !VirtualProtect((void *)subpage,4096,old,&ignored)) uwp_fail("host read protection restore",subpage);
                    copied+=bytes;
                }
                ReleaseSRWLockExclusive(window);
                __atomic_fetch_add(&uwp_hidden_reads,1,__ATOMIC_RELAXED);
            }
        }
        done+=n;
    }
    uwp_unlock_shared();
    return done;
}
#define UWP_ALONE_RUN 4 /* pages read or written with the lock alone before the others get a turn */
static int uwp_backing_read(uintptr_t address,void *dest,uint64_t size) {
again:
    for(uint64_t done;(done=uwp_backing_read_shared(address,dest,size));) {
        if(done==size) return 1;
        address+=done; dest=(unsigned char *)dest+done; size-=done;
    }
    uwp_lock_for(UWP_FOR_READ);
    int result=1;
    for(unsigned pages=0;size;++pages) {
        UwpPage *page=uwp_page(address);
        if(!page||!page->mapped) { result=0; break; }
        uint64_t offset=address-page->address,n=PAGE-offset; if(n>size) n=size;
        UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        if(pages && uwp_lock_parts() && (pages==UWP_ALONE_RUN || (physical->disk && !physical->section && !physical->frame))) {
            uwp_unlock();
            goto again;
        }
        if(!pages) ++uwp_alone_reads[physical->section ? 2 : physical->disk ? 0 : 1];
        if(physical->disk && !physical->section) memcpy(dest,uwp_swap_bytes(page->physical)+offset,n);
        else if(page->kind==1 && !page->committed) {
            if(physical->saved) memcpy(dest,physical->saved+offset,n); else memset(dest,0,n);
        } else for(uint64_t copied=0;copied<n;) {
            uintptr_t at=address+copied,subpage=at&~(uintptr_t)4095;
            uint64_t bytes=4096-(at-subpage); if(bytes>n-copied) bytes=n-copied;
            const int hidden=!page->protection[(subpage-page->address)/4096]; DWORD old,ignored;
            if(hidden && !VirtualProtect((void *)subpage,4096,PAGE_READONLY,&old)) uwp_fail("host read protection",subpage);
            memcpy((unsigned char *)dest+copied,(const void *)at,bytes);
            if(hidden && !VirtualProtect((void *)subpage,4096,old,&ignored)) uwp_fail("host read protection restore",subpage);
            copied+=bytes;
        }
        address+=n; dest=(unsigned char *)dest+n; size-=n;
    }
    uwp_unlock();
    return result;
}
/* A fence's few bytes on a page that is committed private memory: with the lock shared, so that the
 * threads reading the game's memory do not wait out its system calls. One writer per window: they
 * change the same protections. Nothing else changes them with the lock shared. */
static int uwp_backing_write_small(uintptr_t address,const void *source,uint64_t size) {
    const uintptr_t subpage=address&~(uintptr_t)4095;
    if(!size || size>64 || address+size>subpage+4096) return 0;
    int done=0;
    uwp_lock_shared();
    const UwpPage *page=uwp_page(address);
    if(page && page->mapped && (page->kind==3||page->kind==4) && uwp_lock_parts()) {
        // A page of the window, whatever its views allow: one store that no reader sees half done.
        const UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        if(physical->disk && !physical->section && !physical->busy && physical->frame && !physical->hash_valid) {
            unsigned char *at=uwp_swap_alias+(physical->frame-1)*PAGE+(address-page->address);
            if(size==8 && !(address&7)) { uint64_t value; memcpy(&value,source,8); __atomic_store_n((uint64_t *)at,value,__ATOMIC_RELEASE); }
            else if(size==4 && !(address&3)) { uint32_t value; memcpy(&value,source,4); __atomic_store_n((uint32_t *)at,value,__ATOMIC_RELEASE); }
            else {
                SRWLOCK *window=uwp_window(page->address);
                AcquireSRWLockExclusive(window);
                memcpy(at,source,size);
                ReleaseSRWLockExclusive(window);
            }
            done=1;
        }
    } else if(page && page->mapped && page->kind==1 && page->committed) {
        const UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        if(!physical->disk && !physical->section && !physical->busy) {
            uwp_used(physical);
            SRWLOCK *window=uwp_window(address);
            AcquireSRWLockExclusive(window);
            MEMORY_BASIC_INFORMATION info; DWORD old;
            if(VirtualQuery((void *)subpage,&info,sizeof(info)) && info.State==MEM_COMMIT) {
                const int change=!uwp_same_prot(info.Protect,PAGE_READWRITE) && info.Protect!=PAGE_EXECUTE_READWRITE;
                if(!change || VirtualProtect((void *)subpage,4096,uwp_page_prot(page,PROT_READ|PROT_WRITE),&old)) {
                    if(size==8 && !(address&7)) { uint64_t value; memcpy(&value,source,8); __atomic_store_n((uint64_t *)address,value,__ATOMIC_RELEASE); }
                    else if(size==4 && !(address&3)) { uint32_t value; memcpy(&value,source,4); __atomic_store_n((uint32_t *)address,value,__ATOMIC_RELEASE); }
                    else memcpy((void *)address,source,size);
                    if(change && !VirtualProtect((void *)subpage,4096,info.Protect,&old)) uwp_fail("host copy protection restore",subpage);
                    done=1;
                }
            }
            ReleaseSRWLockExclusive(window);
        }
    }
    uwp_unlock_shared();
    return done;
}
/* The same for more bytes, as far as the pages are committed private memory: how many were written. */
static uint64_t uwp_backing_write_shared(uintptr_t address,const unsigned char *source,uint64_t size) {
    uint64_t done=0;
    uwp_lock_shared();
    for(int failed=0;done<size && !failed;) {
        const uintptr_t at=address+done,subpage=at&~(uintptr_t)4095;
        uint64_t n=4096-(at-subpage); if(n>size-done) n=size-done;
        const UwpPage *page=uwp_page(at);
        if(!page || !page->mapped || page->kind!=1 || !page->committed) break;
        const UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        if(physical->disk || physical->section || physical->busy) break;
        uwp_used(physical);
        SRWLOCK *window=uwp_window(at);
        MEMORY_BASIC_INFORMATION info; DWORD old;
        AcquireSRWLockExclusive(window);
        if(!VirtualQuery((void *)subpage,&info,sizeof(info)) || info.State!=MEM_COMMIT) failed=1;
        else {
            const int change=!uwp_same_prot(info.Protect,PAGE_READWRITE) && info.Protect!=PAGE_EXECUTE_READWRITE;
            if(change && !VirtualProtect((void *)subpage,4096,uwp_page_prot(page,PROT_READ|PROT_WRITE),&old)) failed=1;
            else {
                memcpy((void *)at,source+done,n);
                if(change && !VirtualProtect((void *)subpage,4096,info.Protect,&old)) uwp_fail("host copy protection restore",subpage);
                done+=n;
            }
        }
        ReleaseSRWLockExclusive(window);
    }
    uwp_unlock_shared();
    return done;
}
static int uwp_backing_write(uintptr_t address,const void *source,uint64_t size) {
    if(uwp_backing_write_small(address,source,size)) return 1;
again:
    if(size>64 && uwp_lock_parts()) {
        const uint64_t done=uwp_backing_write_shared(address,source,size);
        if(done==size) return 1;
        address+=done; source=(const unsigned char *)source+done; size-=done;
    }
    uwp_lock_for(UWP_FOR_WRITE);
    int result=1;
    for(unsigned pages=0;size;++pages) {
        if(pages==UWP_ALONE_RUN && uwp_lock_parts()) { uwp_unlock(); goto again; }
        UwpPage *page=uwp_page(address);
        if(!page||!page->mapped) { result=0; break; }
        uint64_t offset=address-page->address,n=PAGE-offset; if(n>size) n=size;
        UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        if(!pages) ++uwp_alone_writes[physical->section ? 2 : physical->disk ? 0 : 1];
        if(physical->disk && !physical->section) {
            if(!uwp_swap_write_backing(page->physical,offset,source,n)) { result=0; break; }
        } else if(physical->section) {
            void *view=MapViewOfFile3(physical->section,GetCurrentProcess(),NULL,0,PAGE,0,PAGE_READWRITE,NULL,0);
            if(!view) { result=0; break; }
            memcpy((unsigned char *)view+offset,source,n); UnmapViewOfFile(view);
        } else {
            uwp_commit(page);
            uwp_swap_touched(physical);
            uwp_used(physical);
            // Fence writes are usually eight bytes. Touch only their 4 KiB host
            // pages; changing all 16 KiB also stalls unrelated guest writers.
            for(uint64_t copied=0;copied<n;) {
                uintptr_t at=address+copied,subpage=at&~(uintptr_t)4095;
                uint64_t bytes=4096-(at-subpage); if(bytes>n-copied) bytes=n-copied;
                MEMORY_BASIC_INFORMATION info; DWORD old;
                if(!VirtualQuery((void *)subpage,&info,sizeof(info))) uwp_fail("host copy protection query",subpage);
                int change=!uwp_same_prot(info.Protect,PAGE_READWRITE) && info.Protect!=PAGE_EXECUTE_READWRITE;
                if(change && !VirtualProtect((void *)subpage,4096,uwp_page_prot(page,PROT_READ|PROT_WRITE),&old)) { result=0; break; }
                memcpy((void *)at,(const unsigned char *)source+copied,bytes);
                if(change && !VirtualProtect((void *)subpage,4096,info.Protect,&old)) uwp_fail("host copy protection restore",subpage);
                copied+=bytes;
            }
            if(!result) break;
        }
        address+=n; source=(const unsigned char *)source+n; size-=n;
    }
    uwp_unlock();
    return result;
}
/* The memory report (LocalState\memory.txt, main.cpp): game pages in bytes, out[0] committed private
 * (out[1] of those pinned by game code), out[2] shared through a section, out[3] swap views, out[4]
 * swapped out, out[5] reserved. */
void runtime_memory_breakdown(uint64_t out[6]) {
    read_lock(); uwp_lock();
    memset(out,0,6*sizeof(*out));
    for(size_t i=0;i<uwp_count;++i) {
        const UwpPage *page=&uwp_pages[i];
        out[5]+=PAGE;
        if(!page->mapped) continue;
        const UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        if(page->kind==1 && page->committed) { out[0]+=PAGE; if(physical->pinned) out[1]+=PAGE; }
        else if(page->kind==2) out[2]+=PAGE;
        else if(page->kind==3) out[3]+=PAGE;
        else if(page->kind==4) out[4]+=PAGE;
    }
    uwp_unlock(); read_unlock();
}
static void uwp_memory_report(void) {
    uwp_swap_report();
    printf("UWP memory: commit faults=%" PRIu64 ", promoted alias pages=%" PRIu64 ", snapshots=%" PRIu64 ", restored=%" PRIu64 ", virtual pages=%zu\n",uwp_faults,uwp_aliases,uwp_snapshots,uwp_moves,uwp_count);
}
